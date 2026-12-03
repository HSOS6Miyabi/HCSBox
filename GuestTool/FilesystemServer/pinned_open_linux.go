// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
//go:build linux

package main

import (
	"github.com/hugelgupf/p9/linux"
	"golang.org/x/sys/unix"
	"os"
	"runtime"
	"strconv"
)

func pinOpenFile(file *os.File) (*os.File, error) {
	fd, err := unix.FcntlInt(file.Fd(), unix.F_DUPFD_CLOEXEC, 0)
	runtime.KeepAlive(file)
	if err != nil {
		return nil, err
	}
	return os.NewFile(uintptr(fd), "9p-object-pin"), nil
}
func reopenPinnedFile(pin *os.File, flags int) (*os.File, error) {
	// Reopen an authorized pinned kernel object, never its old export name.
	// This creates an independent open description: O_APPEND must not be set
	// via F_SETFL on a dup sharing the positioned descriptor's flags.
	before, err := pin.Stat()
	if err != nil {
		return nil, err
	}
	f, err := os.OpenFile("/proc/self/fd/"+strconv.FormatUint(uint64(pin.Fd()), 10), (flags&^os.O_TRUNC)|extraOpenFlags(), 0)
	runtime.KeepAlive(pin)
	if err != nil {
		return nil, err
	}
	after, err := f.Stat()
	if err != nil || !os.SameFile(before, after) {
		f.Close()
		if err != nil {
			return nil, err
		}
		return nil, linux.ESTALE
	}
	// Do not perform any mutation until object identity is verified.
	if flags&os.O_TRUNC != 0 {
		if err = f.Truncate(0); err != nil {
			f.Close()
			return nil, err
		}
	}
	return f, nil
}
