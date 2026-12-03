// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
//go:build windows

package main

import (
	"golang.org/x/sys/windows"
	"os"
	"runtime"
)

var reopenPinnedObject = windows.NewLazySystemDLL("kernel32.dll").NewProc("ReOpenFile")

func pinOpenFile(file *os.File) (*os.File, error) {
	var duplicated windows.Handle
	process := windows.CurrentProcess()
	err := windows.DuplicateHandle(process, windows.Handle(file.Fd()), process, &duplicated, 0, false, windows.DUPLICATE_SAME_ACCESS)
	runtime.KeepAlive(file)
	if err != nil {
		return nil, err
	}
	return os.NewFile(uintptr(duplicated), "9p-object-pin"), nil
}
func reopenPinnedFile(pin *os.File, flags int) (*os.File, error) {
	var access uint32
	switch flags & 3 {
	case os.O_RDONLY:
		access = windows.FILE_GENERIC_READ
	case os.O_WRONLY:
		access = windows.FILE_GENERIC_WRITE
	case os.O_RDWR:
		access = windows.FILE_GENERIC_READ | windows.FILE_GENERIC_WRITE
	}
	if flags&os.O_APPEND != 0 {
		access &^= windows.FILE_WRITE_DATA
		access |= windows.FILE_APPEND_DATA
	}
	h, _, err := reopenPinnedObject.Call(pin.Fd(), uintptr(access), uintptr(windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE|windows.FILE_SHARE_DELETE), uintptr(windows.FILE_FLAG_BACKUP_SEMANTICS))
	runtime.KeepAlive(pin)
	if windows.Handle(h) == windows.InvalidHandle {
		return nil, err
	}
	f := os.NewFile(h, "9p-reopened-object")
	if flags&os.O_TRUNC != 0 {
		if err = f.Truncate(0); err != nil {
			f.Close()
			return nil, err
		}
	}
	return f, nil
}
