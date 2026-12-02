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

func atomicWindowsError(err error) error {
	var status windows.NTStatus
	if errors.As(err, &status) {
		err = status.Errno()
	}
	switch {
	case err == nil:
		return nil
	case errors.Is(err, windows.ERROR_ALREADY_EXISTS), errors.Is(err, windows.ERROR_FILE_EXISTS):
		return linux.EEXIST
	case errors.Is(err, windows.ERROR_NOT_SUPPORTED), errors.Is(err, windows.ERROR_INVALID_FUNCTION), errors.Is(err, windows.ERROR_INVALID_PARAMETER):
		return linux.EOPNOTSUPP
	case errors.Is(err, windows.ERROR_NOT_SAME_DEVICE):
		return linux.EXDEV
	case errors.Is(err, windows.ERROR_ACCESS_DENIED):
		return linux.EACCES
	case errors.Is(err, windows.ERROR_SHARING_VIOLATION):
		return linux.EBUSY
	case errors.Is(err, windows.ERROR_FILE_NOT_FOUND), errors.Is(err, windows.ERROR_PATH_NOT_FOUND):
		return linux.ENOENT
	default:
		return err
	}
}

func platformRenameNoReplace(root *os.Root, oldParent, oldLeaf, newParent, newLeaf string) error {
	// os.Root resolves parents using handles and confines symlink traversal.
	// Never convert these handles back into paths for MoveFileEx: a guest can
	// exchange a junction between validation and a path-based rename.
	a, err := root.Open(oldParent)
	if err != nil {
		return err
	}
	defer a.Close()
	b, err := root.Open(newParent)
	if err != nil {
		return err
	}
	defer b.Close()
	for _, parent := range []*os.File{a, b} {
		fi, err := parent.Stat()
		if err != nil {
			return err
		}
		if !fi.IsDir() {
			return linux.ENOTDIR
		}
	}
	name, err := windows.NewNTUnicodeString(oldLeaf)
	if err != nil {
		return linux.EINVAL
	}
	oa := windows.OBJECT_ATTRIBUTES{RootDirectory: windows.Handle(a.Fd()), ObjectName: name, Attributes: windows.OBJ_CASE_INSENSITIVE}
	oa.Length = uint32(unsafe.Sizeof(oa))
	var source windows.Handle
	var iosb windows.IO_STATUS_BLOCK
	err = windows.NtCreateFile(&source, windows.DELETE|windows.SYNCHRONIZE|windows.FILE_READ_ATTRIBUTES, &oa, &iosb, nil, 0,
		windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE|windows.FILE_SHARE_DELETE, windows.FILE_OPEN,
		windows.FILE_OPEN_REPARSE_POINT|windows.FILE_OPEN_FOR_BACKUP_INTENT|windows.FILE_SYNCHRONOUS_IO_NONALERT, 0, 0)
	if err != nil {
		return atomicWindowsError(err)
	}
	defer windows.CloseHandle(source)
	var attrs windows.ByHandleFileInformation
	if err = windows.GetFileInformationByHandle(source, &attrs); err != nil {
		return atomicWindowsError(err)
	}
	if attrs.FileAttributes&windows.FILE_ATTRIBUTE_REPARSE_POINT != 0 {
		return linux.EOPNOTSUPP
	}
	leaf, err := windows.UTF16FromString(newLeaf)
	if err != nil {
		return linux.EINVAL
	}
	leaf = leaf[:len(leaf)-1]
	// The extended information class supports POSIX directory rename with open
	// descendants. Match os.Root.Rename's handle strategy, but NEVER request
	// FILE_RENAME_REPLACE_IF_EXISTS. The extended ULONG Flags and classic
	// BOOLEAN ReplaceIfExists occupy the same zero-padded first DWORD.
	type renameHeader struct {
		Flags  uint32
		Root   windows.Handle
		Length uint32
		Name   uint16
	}
	var header renameHeader
	nameOffset := unsafe.Offsetof(header.Name)
	buffer := make([]byte, int(nameOffset)+len(leaf)*2)
	*(*windows.Handle)(unsafe.Pointer(&buffer[unsafe.Offsetof(header.Root)])) = windows.Handle(b.Fd())
	*(*uint32)(unsafe.Pointer(&buffer[unsafe.Offsetof(header.Length)])) = uint32(len(leaf) * 2)
	copy(unsafe.Slice((*uint16)(unsafe.Pointer(&buffer[nameOffset])), len(leaf)), leaf)
	*(*uint32)(unsafe.Pointer(&buffer[0])) = windows.FILE_RENAME_POSIX_SEMANTICS
	const fileRenameInformationEx = 65
	err = windows.NtSetInformationFile(source, &iosb, &buffer[0], uint32(len(buffer)), fileRenameInformationEx)
	// Older kernels/filesystems can lack the extended class or flag. The
	// fallback remains OS-atomic no-replace; ordinary rename is never used.
	if errors.Is(err, windows.STATUS_INVALID_INFO_CLASS) || errors.Is(err, windows.STATUS_INVALID_PARAMETER) || errors.Is(err, windows.STATUS_NOT_SUPPORTED) {
		*(*uint32)(unsafe.Pointer(&buffer[0])) = 0
		err = windows.NtSetInformationFile(source, &iosb, &buffer[0], uint32(len(buffer)), windows.FileRenameInformation)
	}
	runtime.KeepAlive(a)
	runtime.KeepAlive(b)
	return atomicWindowsError(err)
}
