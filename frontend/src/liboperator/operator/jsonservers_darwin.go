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

//go:build darwin

// macOS does not implement SOCK_SEQPACKET for AF_UNIX: net.ListenUnix with
// "unixpacket" fails with "protocol not supported", and MSG_TRUNC is a Linux
// extension. Use a stream socket and restore message boundaries with a 4-byte
// little-endian length prefix.
//
// The device side does the same; see
// host/frontend/webrtc/libdevice/server_connection.cpp in the cvd tree. The two
// must stay in agreement, since neither end can resynchronise a stream socket
// once framing is lost.

package operator

import (
	"encoding/binary"
	"fmt"
	"io"
)

// unixSocketNetwork is the network name passed to net.ListenUnix.
const unixSocketNetwork = "unix"

// maxMsgLen bounds an allocation driven by a length read off the wire.
const maxMsgLen = 16 << 20

func (c *JSONUnix) writeMsg(msg []byte) error {
	// Length and payload in a single Write, so a message is never split by a
	// partial write between the two.
	framed := make([]byte, 4+len(msg))
	binary.LittleEndian.PutUint32(framed[:4], uint32(len(msg)))
	copy(framed[4:], msg)
	_, err := c.conn.Write(framed)
	return err
}

func (c *JSONUnix) readMsg() ([]byte, error) {
	var hdr [4]byte
	if _, err := io.ReadFull(c.conn, hdr[:]); err != nil {
		return nil, err
	}
	l := int(binary.LittleEndian.Uint32(hdr[:]))
	if l < 0 || l > maxMsgLen {
		return nil, fmt.Errorf("signaling message length %d is implausible; stream out of sync", l)
	}
	if l > len(c.buff) {
		c.buff = make([]byte, (l+4095)&^4095)
	}
	if _, err := io.ReadFull(c.conn, c.buff[:l]); err != nil {
		return nil, err
	}
	return c.buff[:l], nil
}
