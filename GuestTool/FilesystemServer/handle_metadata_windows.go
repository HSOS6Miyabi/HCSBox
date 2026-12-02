// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
//go:build windows

package main

import (
	"os"
	"runtime"
	"time"

	"golang.org/x/sys/windows"
)

var reopenMetadataFile = windows.NewLazySystemDLL("kernel32.dll").NewProc("ReOpenFile")

func metadataHandle(file *os.File) (*os.File, func(), error) {
	// ReOpenFile upgrades access on this very object. A fresh CreateFile(path)
	// would bind to a replacement occupying the old name. Failure is returned
	// rather than falling back to any pathname operation.
	handle, _, err := reopenMetadataFile.Call(file.Fd(), uintptr(windows.FILE_READ_ATTRIBUTES|windows.FILE_WRITE_ATTRIBUTES),
		uintptr(windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE|windows.FILE_SHARE_DELETE), uintptr(windows.FILE_FLAG_BACKUP_SEMANTICS))
	runtime.KeepAlive(file)
	if windows.Handle(handle) == windows.InvalidHandle {
		return nil, nil, err
	}
	out := os.NewFile(handle, "9p-metadata-handle")
	if out == nil {
		windows.CloseHandle(windows.Handle(handle))
		return nil, nil, windows.ERROR_INVALID_HANDLE
	}
	return out, func() { out.Close() }, nil
}

func handleChtimes(file *os.File, atime, mtime time.Time) error {
	// Convert explicitly to FILETIME without time.UnixNano overflow.
	convert := func(value time.Time) (windows.Filetime, error) {
		sec := value.Unix()
		if sec < -11644473600 || sec > 253402300799 {
			return windows.Filetime{}, windows.ERROR_INVALID_PARAMETER
		}
		ticks := uint64(sec+11644473600)*10000000 + uint64(value.Nanosecond()/100)
		return windows.Filetime{LowDateTime: uint32(ticks), HighDateTime: uint32(ticks >> 32)}, nil
	}
	a, err := convert(atime)
	if err != nil {
		return err
	}
	m, err := convert(mtime)
	if err != nil {
		return err
	}
	err = windows.SetFileTime(windows.Handle(file.Fd()), nil, &a, &m)
	runtime.KeepAlive(file)
	return err
}
