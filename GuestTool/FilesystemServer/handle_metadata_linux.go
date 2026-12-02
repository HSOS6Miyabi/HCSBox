// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
//go:build linux

package main

import (
	"os"
	"runtime"
	"time"
	"unsafe"

	"golang.org/x/sys/unix"
)

func metadataHandle(file *os.File) (*os.File, func(), error) {
	return file, func() {}, nil
}

func handleChtimes(file *os.File, atime, mtime time.Time) error {
	at, err := unix.TimeToTimespec(atime)
	if err != nil {
		return err
	}
	mt, err := unix.TimeToTimespec(mtime)
	if err != nil {
		return err
	}
	times := [2]unix.Timespec{at, mt}
	// Linux's futimens operation is utimensat(fd, NULL, times, 0). Unlike a
	// /proc pathname or reopening n.name, this keeps the original open inode.
	_, _, errno := unix.Syscall6(unix.SYS_UTIMENSAT, file.Fd(), 0, uintptr(unsafe.Pointer(&times[0])), 0, 0, 0)
	runtime.KeepAlive(file)
	if errno != 0 {
		return errno
	}
	return nil
}
