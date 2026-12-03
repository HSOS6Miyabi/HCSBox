// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
//go:build windows

package main

import (
	"errors"
	"github.com/hugelgupf/p9/linux"
	"golang.org/x/sys/windows"
	"os"
	"runtime"
	"unsafe"
)

func supportsObjectDelete() bool { return true }

func deleteOpenedObject(file *os.File) error {
	// Request DELETE on this object, not on the current occupant of any name.
	// ReOpenFile rechecks the filesystem ACL for the requested authority.
	h, _, err := reopenPinnedObject.Call(file.Fd(), uintptr(windows.DELETE),
		uintptr(windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE|windows.FILE_SHARE_DELETE),
		uintptr(windows.FILE_FLAG_BACKUP_SEMANTICS|windows.FILE_FLAG_OPEN_REPARSE_POINT))
	runtime.KeepAlive(file)
	if windows.Handle(h) == windows.InvalidHandle {
		return atomicWindowsError(err)
	}
	defer windows.CloseHandle(windows.Handle(h))
	// POSIX disposition removes this object's directory entry while existing
	// handles remain valid. It also atomically checks directory emptiness.
	// Do not ignore READONLY, override sharing, or recursively delete anything.
	flags := uint32(windows.FILE_DISPOSITION_DELETE | windows.FILE_DISPOSITION_POSIX_SEMANTICS)
	err = windows.SetFileInformationByHandle(windows.Handle(h), windows.FileDispositionInfoEx, (*byte)(unsafe.Pointer(&flags)), uint32(unsafe.Sizeof(flags)))
	if err != nil {
		if errors.Is(err, windows.ERROR_DIR_NOT_EMPTY) {
			return linux.ENOTEMPTY
		}
		mapped := atomicWindowsError(err)
		// No classic delayed-disposition or pathname fallback: the operation
		// promises immediate namespace deletion, or an explicit safe error.
		if mapped == linux.EOPNOTSUPP {
			return linux.EOPNOTSUPP
		}
		return mapped
	}
	return nil
}
