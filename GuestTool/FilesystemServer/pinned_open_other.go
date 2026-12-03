// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
//go:build !linux && !windows

package main

import (
	"github.com/hugelgupf/p9/linux"
	"os"
)

func pinOpenFile(file *os.File) (*os.File, error)                { return nil, linux.EOPNOTSUPP }
func reopenPinnedFile(pin *os.File, flags int) (*os.File, error) { return nil, linux.EOPNOTSUPP }
