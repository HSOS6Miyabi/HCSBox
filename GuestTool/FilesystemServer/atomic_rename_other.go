// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
//go:build !linux && !windows

package main

import (
	"github.com/hugelgupf/p9/linux"
	"os"
)

func platformRenameNoReplace(root *os.Root, oldParent, oldLeaf, newParent, newLeaf string) error {
	return linux.EOPNOTSUPP
}
