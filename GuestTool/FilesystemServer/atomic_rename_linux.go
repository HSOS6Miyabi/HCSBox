// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
//go:build linux

package main

import (
	"errors"
	"github.com/hugelgupf/p9/linux"
	"golang.org/x/sys/unix"
	"os"
)

func platformRenameNoReplace(root *os.Root, oldParent, oldLeaf, newParent, newLeaf string) error {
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
	err = unix.Renameat2(int(a.Fd()), oldLeaf, int(b.Fd()), newLeaf, unix.RENAME_NOREPLACE)
	if errors.Is(err, unix.ENOSYS) || errors.Is(err, unix.EINVAL) || errors.Is(err, unix.EOPNOTSUPP) {
		return linux.EOPNOTSUPP
	}
	return err
}
