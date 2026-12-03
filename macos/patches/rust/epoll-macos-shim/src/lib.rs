// Copyright 2026 - macOS kqueue-backed replacement for the `epoll` crate.
// SPDX-License-Identifier: MIT

//! Drop-in replacement for the subset of the [`epoll`] crate that
//! `vhost-device-vsock` uses, implemented over kqueue.
//!
//! `vhost-device-vsock` depends on two separate epoll providers:
//! `vmm_sys_util::epoll` (via `vhost-user-backend`) and this crate directly.
//! The former is ported inside our patched `vmm-sys-util`; this crate covers
//! the latter, keeping the same free-function shape (`create`/`ctl`/`wait`)
//! rather than the struct-based API, so the call sites need no edits.
//!
//! The epoll → kqueue mapping matches `vmm_sys_util::macos::epoll`:
//!
//! | epoll                | kqueue                               |
//! |----------------------|--------------------------------------|
//! | `epoll_create1`      | `kqueue()`                           |
//! | `EPOLLIN`            | `EVFILT_READ`                         |
//! | `EPOLLOUT`           | `EVFILT_WRITE`                        |
//! | `EPOLL_CTL_ADD/MOD`  | `EV_ADD` (idempotent, so MOD == ADD)  |
//! | `EPOLL_CTL_DEL`      | `EV_DELETE` on both filters           |
//! | `epoll_wait`         | `kevent()` with a timespec            |
//! | `Event::data`        | `udata`, carried through unchanged    |
//!
//! Two behaviours are worth stating because callers rely on them:
//!
//! * `EPOLL_CTL_MOD` must be able to *remove* interest, not only add it —
//!   `vhu_vsock_thread` uses MOD to flip a connection between read and write
//!   interest. So MOD deletes the filters that are no longer requested.
//! * kqueue yields one event per filter, so a fd that is simultaneously
//!   readable and writable produces two entries where epoll produces one.
//!   Entries sharing a `udata` are coalesced so the returned count keeps
//!   epoll's meaning.
//!
//! `EV_EOF` on `EVFILT_READ` is surfaced as `EPOLLHUP | EPOLLRDHUP` so that
//! peer shutdown ends a connection as it would under epoll.

use std::fmt::{Debug, Formatter, Result};
use std::io;
use std::os::unix::io::RawFd;

use bitflags::bitflags;

/// Equivalent of the `EPOLL_CTL_*` operations.
#[derive(Debug, Clone, Copy)]
pub enum ControlOptions {
    /// Add a file descriptor to the interest list.
    EPOLL_CTL_ADD,
    /// Change the settings of a file descriptor already in the interest list.
    EPOLL_CTL_MOD,
    /// Remove a file descriptor from the interest list.
    EPOLL_CTL_DEL,
}

bitflags! {
    /// Event types, with the same bit values as Linux so any masks that leak
    /// through `from_bits` keep working.
    pub struct Events: u32 {
        /// The file is available for read operations.
        const EPOLLIN = 0x001;
        /// There is urgent data available for read operations.
        const EPOLLPRI = 0x002;
        /// The file is available for write operations.
        const EPOLLOUT = 0x004;
        /// Error condition on the file descriptor.
        const EPOLLERR = 0x008;
        /// Hang up on the file descriptor.
        const EPOLLHUP = 0x010;
        /// Peer closed its end of a stream socket.
        const EPOLLRDHUP = 0x2000;
        /// Edge-triggered notification.
        const EPOLLET = 1 << 31;
        /// One-shot notification.
        const EPOLLONESHOT = 1 << 30;
        /// Prevent system suspend while the event is pending.
        const EPOLLWAKEUP = 1 << 29;
        /// Exclusive wakeup mode.
        const EPOLLEXCLUSIVE = 1 << 28;
    }
}

/// `libc::epoll_event` equivalent. Layout is ours, since macOS has no
/// `epoll_event`; only the two public fields are relied upon.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq)]
pub struct Event {
    /// Event mask.
    pub events: u32,
    /// User data, typically the fd.
    pub data: u64,
}

impl Event {
    /// Create a new event.
    pub fn new(events: Events, data: u64) -> Event {
        Event {
            events: events.bits(),
            data,
        }
    }
}

impl Debug for Event {
    fn fmt(&self, f: &mut Formatter<'_>) -> Result {
        write!(f, "Event {{ events: {}, data: {} }}", self.events, self.data)
    }
}

/// Create a kqueue, presented as an epoll fd.
pub fn create(cloexec: bool) -> io::Result<RawFd> {
    // SAFETY: kqueue() takes no arguments and we check the result.
    let kq = unsafe { libc::kqueue() };
    if kq < 0 {
        return Err(io::Error::last_os_error());
    }
    if cloexec {
        // SAFETY: kq is a valid fd we own.
        unsafe { libc::fcntl(kq, libc::F_SETFD, libc::FD_CLOEXEC) };
    }
    Ok(kq)
}

/// Register, modify, or remove interest in a file descriptor.
pub fn ctl(epfd: RawFd, op: ControlOptions, fd: RawFd, event: Event) -> io::Result<()> {
    let set = Events::from_bits_truncate(event.events);
    let extra = if set.contains(Events::EPOLLET) {
        libc::EV_CLEAR
    } else {
        0
    };

    match op {
        ControlOptions::EPOLL_CTL_DEL => {
            // Remove both filters; whichever was not registered gives ENOENT,
            // which is not an error for a delete.
            let changes = [
                new_kevent(fd, libc::EVFILT_READ, libc::EV_DELETE, 0),
                new_kevent(fd, libc::EVFILT_WRITE, libc::EV_DELETE, 0),
            ];
            for change in changes.iter() {
                apply(epfd, std::slice::from_ref(change), true)?;
            }
            Ok(())
        }
        ControlOptions::EPOLL_CTL_ADD | ControlOptions::EPOLL_CTL_MOD => {
            let flags = libc::EV_ADD | libc::EV_ENABLE | extra;

            if set.contains(Events::EPOLLIN) {
                apply(
                    epfd,
                    &[new_kevent(fd, libc::EVFILT_READ, flags, event.data)],
                    false,
                )?;
            } else if matches!(op, ControlOptions::EPOLL_CTL_MOD) {
                // MOD must be able to drop interest, not only add it.
                apply(
                    epfd,
                    &[new_kevent(fd, libc::EVFILT_READ, libc::EV_DELETE, 0)],
                    true,
                )?;
            }

            if set.contains(Events::EPOLLOUT) {
                apply(
                    epfd,
                    &[new_kevent(fd, libc::EVFILT_WRITE, flags, event.data)],
                    false,
                )?;
            } else if matches!(op, ControlOptions::EPOLL_CTL_MOD) {
                apply(
                    epfd,
                    &[new_kevent(fd, libc::EVFILT_WRITE, libc::EV_DELETE, 0)],
                    true,
                )?;
            }
            Ok(())
        }
    }
}

/// Wait for events. A negative `timeout` blocks indefinitely.
pub fn wait(epfd: RawFd, timeout: i32, buf: &mut [Event]) -> io::Result<usize> {
    let mut kevents: Vec<libc::kevent> = (0..buf.len()).map(|_| new_kevent(0, 0, 0, 0)).collect();

    let ts = libc::timespec {
        tv_sec: (timeout / 1000) as libc::time_t,
        tv_nsec: ((timeout % 1000) * 1_000_000) as libc::c_long,
    };
    let ts_ptr: *const libc::timespec = if timeout < 0 { std::ptr::null() } else { &ts };

    // SAFETY: epfd is a kqueue fd; the output buffer is sized by len().
    let ret = unsafe {
        libc::kevent(
            epfd,
            std::ptr::null(),
            0,
            kevents.as_mut_ptr(),
            kevents.len() as libc::c_int,
            ts_ptr,
        )
    };
    if ret < 0 {
        return Err(io::Error::last_os_error());
    }

    let mut out = 0usize;
    for kev in kevents.iter().take(ret as usize) {
        let mut events = Events::empty();
        match kev.filter {
            libc::EVFILT_READ => events |= Events::EPOLLIN,
            libc::EVFILT_WRITE => events |= Events::EPOLLOUT,
            _ => {}
        }
        if kev.flags & libc::EV_EOF != 0 {
            events |= Events::EPOLLHUP | Events::EPOLLRDHUP;
        }
        if kev.flags & libc::EV_ERROR != 0 {
            events |= Events::EPOLLERR;
        }

        let data = kev.udata as u64;
        if let Some(existing) = buf[..out].iter_mut().find(|e| e.data == data) {
            existing.events |= events.bits();
        } else {
            buf[out] = Event::new(events, data);
            out += 1;
        }
    }
    Ok(out)
}

/// Close the kqueue fd.
pub fn close(epfd: RawFd) -> io::Result<()> {
    // SAFETY: epfd is owned by the caller, who is giving it up here.
    if unsafe { libc::close(epfd) } < 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}

fn apply(epfd: RawFd, changes: &[libc::kevent], tolerate_enoent: bool) -> io::Result<()> {
    // SAFETY: epfd is a kqueue fd and changes is a valid slice.
    let ret = unsafe {
        libc::kevent(
            epfd,
            changes.as_ptr(),
            changes.len() as libc::c_int,
            std::ptr::null_mut(),
            0,
            std::ptr::null(),
        )
    };
    if ret < 0 {
        let err = io::Error::last_os_error();
        if tolerate_enoent && err.raw_os_error() == Some(libc::ENOENT) {
            return Ok(());
        }
        return Err(err);
    }
    Ok(())
}

fn new_kevent(fd: RawFd, filter: i16, flags: u16, udata: u64) -> libc::kevent {
    libc::kevent {
        ident: fd as libc::uintptr_t,
        filter,
        flags,
        fflags: 0,
        data: 0,
        udata: udata as *mut libc::c_void,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn pipe() -> (RawFd, RawFd) {
        let mut fds = [0i32; 2];
        assert_eq!(unsafe { libc::pipe(fds.as_mut_ptr()) }, 0);
        (fds[0], fds[1])
    }

    #[test]
    fn test_read_event() {
        let ep = create(true).unwrap();
        let (r, w) = pipe();
        ctl(
            ep,
            ControlOptions::EPOLL_CTL_ADD,
            r,
            Event::new(Events::EPOLLIN, r as u64),
        )
        .unwrap();

        let mut buf = vec![Event::new(Events::empty(), 0); 4];
        assert_eq!(wait(ep, 0, &mut buf).unwrap(), 0);

        assert_eq!(unsafe { libc::write(w, b"x".as_ptr() as *const _, 1) }, 1);
        assert_eq!(wait(ep, 100, &mut buf).unwrap(), 1);
        assert_eq!(buf[0].data, r as u64);
        assert!(Events::from_bits_truncate(buf[0].events).contains(Events::EPOLLIN));

        unsafe {
            libc::close(r);
            libc::close(w);
        }
        close(ep).unwrap();
    }

    #[test]
    fn test_mod_drops_interest() {
        let ep = create(true).unwrap();
        let (r, w) = pipe();
        ctl(
            ep,
            ControlOptions::EPOLL_CTL_ADD,
            r,
            Event::new(Events::EPOLLIN, r as u64),
        )
        .unwrap();

        // Switch to write-only interest; the read filter must go away, which is
        // the behaviour vhu_vsock_thread depends on.
        ctl(
            ep,
            ControlOptions::EPOLL_CTL_MOD,
            r,
            Event::new(Events::EPOLLOUT, r as u64),
        )
        .unwrap();

        assert_eq!(unsafe { libc::write(w, b"x".as_ptr() as *const _, 1) }, 1);
        let mut buf = vec![Event::new(Events::empty(), 0); 4];
        // A read-end pipe is never writable, so nothing should fire.
        assert_eq!(wait(ep, 50, &mut buf).unwrap(), 0);

        unsafe {
            libc::close(r);
            libc::close(w);
        }
        close(ep).unwrap();
    }

    #[test]
    fn test_del_then_no_events() {
        let ep = create(true).unwrap();
        let (r, w) = pipe();
        ctl(
            ep,
            ControlOptions::EPOLL_CTL_ADD,
            r,
            Event::new(Events::EPOLLIN, r as u64),
        )
        .unwrap();
        ctl(
            ep,
            ControlOptions::EPOLL_CTL_DEL,
            r,
            Event::new(Events::empty(), 0),
        )
        .unwrap();

        assert_eq!(unsafe { libc::write(w, b"x".as_ptr() as *const _, 1) }, 1);
        let mut buf = vec![Event::new(Events::empty(), 0); 4];
        assert_eq!(wait(ep, 50, &mut buf).unwrap(), 0);

        unsafe {
            libc::close(r);
            libc::close(w);
        }
        close(ep).unwrap();
    }

    #[test]
    fn test_del_unregistered_is_ok() {
        let ep = create(true).unwrap();
        let fd = unsafe { libc::dup(0) };
        assert!(ctl(
            ep,
            ControlOptions::EPOLL_CTL_DEL,
            fd,
            Event::new(Events::empty(), 0)
        )
        .is_ok());
        unsafe { libc::close(fd) };
        close(ep).unwrap();
    }

    #[test]
    fn test_eof_reported_as_hup() {
        let ep = create(true).unwrap();
        let (r, w) = pipe();
        ctl(
            ep,
            ControlOptions::EPOLL_CTL_ADD,
            r,
            Event::new(Events::EPOLLIN, r as u64),
        )
        .unwrap();

        // Closing the write end must surface as a hangup, not silence.
        unsafe { libc::close(w) };
        let mut buf = vec![Event::new(Events::empty(), 0); 4];
        assert_eq!(wait(ep, 100, &mut buf).unwrap(), 1);
        assert!(Events::from_bits_truncate(buf[0].events).contains(Events::EPOLLHUP));

        unsafe { libc::close(r) };
        close(ep).unwrap();
    }

    #[test]
    fn test_from_bits_roundtrip() {
        let e = Event::new(Events::EPOLLIN | Events::EPOLLOUT, 42);
        let set = Events::from_bits(e.events).unwrap();
        assert!(set.contains(Events::EPOLLIN));
        assert!(set.contains(Events::EPOLLOUT));
        assert_eq!(e.data, 42);
    }
}
