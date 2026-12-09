// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
//go:build !windows

package main

import (
	"github.com/hugelgupf/p9/linux"
	"os"
)

func supportsObjectDelete() bool { return false }
func deleteOpenedObject(file *os.File, location ...*node) error {
	// Linux has no atomic unlink-by-open-fd (unlinkat AT_EMPTY_PATH is not
	// supported). stat+unlink, /proc links and path identity comparisons leave
	// a guest rename/create race, so they are deliberately not used here.
	return linux.EOPNOTSUPP
}
