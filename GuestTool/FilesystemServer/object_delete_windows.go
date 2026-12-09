// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
//go:build windows

package main

import (
	"errors"
	"github.com/hugelgupf/p9/linux"
	"golang.org/x/sys/windows"
	"os"
	"path"
	"runtime"
	"unsafe"
)

func supportsObjectDelete() bool { return true }

type deleteObjectIdentity struct {
	Volume uint64
	ID     [16]byte
}

func objectIdentity(handle windows.Handle) (deleteObjectIdentity, error) {
	var id deleteObjectIdentity
	err := windows.GetFileInformationByHandleEx(handle, windows.FileIdInfo,
		(*byte)(unsafe.Pointer(&id)), uint32(unsafe.Sizeof(id)))
	return id, err
}

func reopenDirectoryForDelete(file *os.File, location ...*node) (windows.Handle, error) {
	defer runtime.KeepAlive(file)
	if len(location) != 1 || location[0] == nil || location[0].owner == nil || location[0].owner.root == nil {
		return windows.InvalidHandle, linux.EOPNOTSUPP
	}
	// The caller holds node.mu. This name is only a confined lookup hint;
	// the original open object's full identity remains authoritative.
	parentName, leaf := path.Split(location[0].name)
	if !nativeComponent(leaf) || path.IsAbs(location[0].name) {
		return windows.InvalidHandle, linux.EACCES
	}
	if parentName == "" {
		parentName = "."
	}
	var before windows.ByHandleFileInformation
	if err := windows.GetFileInformationByHandle(windows.Handle(file.Fd()), &before); err != nil {
		return windows.InvalidHandle, &os.PathError{Op: "query-directory-delete", Err: atomicWindowsError(err)}
	}
	if before.FileAttributes&(windows.FILE_ATTRIBUTE_DIRECTORY|windows.FILE_ATTRIBUTE_REPARSE_POINT) != windows.FILE_ATTRIBUTE_DIRECTORY {
		return windows.InvalidHandle, &os.PathError{Op: "reopen-object-delete", Err: linux.EACCES}
	}
	expected, err := objectIdentity(windows.Handle(file.Fd()))
	if err != nil {
		return windows.InvalidHandle, &os.PathError{Op: "query-directory-delete-id", Err: atomicWindowsError(err)}
	}
	// A by-ID handle has no named link context for disposition. Acquire a
	// named directory handle from a root-confined parent, then reject any
	// replacement before mutation. Never unlink or remove by this hint.
	parent, err := location[0].owner.root.Open(parentName)
	if err != nil {
		return windows.InvalidHandle, err
	}
	defer parent.Close()
	leafName, err := windows.NewNTUnicodeString(leaf)
	if err != nil {
		return windows.InvalidHandle, linux.EINVAL
	}
	oa := windows.OBJECT_ATTRIBUTES{RootDirectory: windows.Handle(parent.Fd()), ObjectName: leafName, Attributes: windows.OBJ_CASE_INSENSITIVE}
	oa.Length = uint32(unsafe.Sizeof(oa))
	var h windows.Handle
	var iosb windows.IO_STATUS_BLOCK
	err = windows.NtCreateFile(&h, windows.DELETE|windows.FILE_READ_ATTRIBUTES|windows.SYNCHRONIZE, &oa, &iosb, nil, 0,
		windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE|windows.FILE_SHARE_DELETE, windows.FILE_OPEN,
		windows.FILE_DIRECTORY_FILE|windows.FILE_OPEN_REPARSE_POINT|windows.FILE_OPEN_FOR_BACKUP_INTENT|windows.FILE_SYNCHRONOUS_IO_NONALERT, 0, 0)
	runtime.KeepAlive(parent)
	if err != nil {
		return windows.InvalidHandle, &os.PathError{Op: "open-directory-delete-link", Err: atomicWindowsError(err)}
	}
	accepted := false
	defer func() {
		if !accepted {
			windows.CloseHandle(windows.Handle(h))
		}
	}()
	actual, err := objectIdentity(windows.Handle(h))
	if err != nil {
		return windows.InvalidHandle, &os.PathError{Op: "verify-directory-delete-id", Err: atomicWindowsError(err)}
	}
	var after windows.ByHandleFileInformation
	if err = windows.GetFileInformationByHandle(windows.Handle(h), &after); err != nil {
		return windows.InvalidHandle, &os.PathError{Op: "verify-directory-delete", Err: atomicWindowsError(err)}
	}
	if actual != expected || after.FileAttributes&(windows.FILE_ATTRIBUTE_DIRECTORY|windows.FILE_ATTRIBUTE_REPARSE_POINT) != windows.FILE_ATTRIBUTE_DIRECTORY {
		return windows.InvalidHandle, &os.PathError{Op: "verify-directory-delete-id", Err: linux.EACCES}
	}
	accepted = true
	return windows.Handle(h), nil
}

func deleteOpenedObject(file *os.File, location ...*node) error {
	// Request DELETE on this object, not on the current occupant of any name.
	// ReOpenFile rechecks the filesystem ACL for the requested authority.
	h, _, err := reopenPinnedObject.Call(file.Fd(), uintptr(windows.DELETE),
		uintptr(windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE|windows.FILE_SHARE_DELETE),
		uintptr(windows.FILE_FLAG_BACKUP_SEMANTICS|windows.FILE_FLAG_OPEN_REPARSE_POINT))
	runtime.KeepAlive(file)
	if windows.Handle(h) == windows.InvalidHandle {
		if !errors.Is(err, windows.ERROR_ACCESS_DENIED) {
			return &os.PathError{Op: "reopen-object-delete", Err: atomicWindowsError(err)}
		}
		reopened, directoryErr := reopenDirectoryForDelete(file, location...)
		if directoryErr != nil {
			return directoryErr
		}
		h = uintptr(reopened)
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
		// No delayed-disposition or pathname mutation: commit only through
		// the verified open object's handle, or return an explicit safe error.
		if mapped == linux.EOPNOTSUPP {
			return linux.EOPNOTSUPP
		}
		return &os.PathError{Op: "set-object-disposition", Err: mapped}
	}
	return nil
}
