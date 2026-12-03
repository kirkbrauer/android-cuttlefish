/*
 * In-process replacement for System V message queues, for wmediumd on macOS.
 *
 * wmediumd's gRPC server thread and its event loop hand requests and
 * responses to each other through a private SysV message queue
 * (msgget(IPC_PRIVATE)). Both ends are threads of the same process, but on
 * macOS a SysV queue is a poor fit:
 *  - the kernel limits are fixed and tiny (msgmnb 2048 bytes per queue, 40
 *    queues system-wide). One request (1044 bytes) plus one response
 *    (1036 bytes) already exceed a queue, so two concurrent gRPC calls can
 *    leave the event loop blocked in msgsnd() while the queue is full of
 *    requests only it would drain;
 *  - wmediumd never reaches its msgctl(IPC_RMID) (it is stopped by a
 *    signal), so every run leaks a queue, and after 40 runs msgget() fails.
 *
 * This header maps msgget/msgsnd/msgrcv/msgctl onto an unbounded queue in
 * process memory with the same calling convention and the subset of semantics
 * wmediumd uses (IPC_PRIVATE, IPC_NOWAIT, MSG_NOERROR, selection by type,
 * IPC_RMID). Include it after <sys/msg.h>.
 *
 * Only used on macOS; on Linux wmediumd uses the kernel's message queues.
 */
#ifndef WMEDIUMD_DARWIN_MSGQ_H
#define WMEDIUMD_DARWIN_MSGQ_H

#include <sys/types.h>
#include <sys/ipc.h>
#include <sys/msg.h>

#ifdef __cplusplus
extern "C" {
#endif

int wmd_msgget(key_t key, int msgflg);
int wmd_msgsnd(int msqid, const void *msgp, size_t msgsz, int msgflg);
ssize_t wmd_msgrcv(int msqid, void *msgp, size_t msgsz, long msgtyp,
		   int msgflg);
int wmd_msgctl(int msqid, int cmd, struct msqid_ds *buf);

#ifdef __cplusplus
}
#endif

#define msgget wmd_msgget
#define msgsnd wmd_msgsnd
#define msgrcv wmd_msgrcv
#define msgctl wmd_msgctl

#endif /* WMEDIUMD_DARWIN_MSGQ_H */
