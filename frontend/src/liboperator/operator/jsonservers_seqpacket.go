// Copyright 2026 Google Inc. All Rights Reserved.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//      http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

//go:build !darwin

package operator

import (
	"syscall"
)

// unixSocketNetwork is the network name passed to net.ListenUnix. "unixpacket"
// is SOCK_SEQPACKET, which preserves message boundaries for free.
const unixSocketNetwork = "unixpacket"

// writeMsg relies on SOCK_SEQPACKET: one Write is one message.
func (c *JSONUnix) writeMsg(msg []byte) error {
	_, err := c.conn.Write(msg)
	return err
}

// readMsg peeks to discover the datagram length, then reads it whole.
func (c *JSONUnix) readMsg() ([]byte, error) {
	l, err := c.getNextMsgLen()
	if err != nil {
		return nil, err
	}
	if l > len(c.buff) {
		// The smallest multiple of 4096 that'll fit the message
		l = (l + 4095) & ^4095
		c.buff = make([]byte, l)
	}
	n, err := c.conn.Read(c.buff)
	if err != nil {
		return nil, err
	}
	return c.buff[:n], nil
}

func (c *JSONUnix) getNextMsgLen() (int, error) {
	var n int
	var errInner error
	err := c.raw.Read(func(fd uintptr) bool {
		buff := make([]byte, 0)
		n, _, errInner = syscall.Recvfrom(int(fd), buff, syscall.MSG_TRUNC|syscall.MSG_PEEK)
		return errInner != syscall.EAGAIN
	})
	if err != nil {
		return -1, err
	}
	return n, errInner
}
