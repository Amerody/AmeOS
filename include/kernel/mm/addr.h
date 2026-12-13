// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Amerody

#pragma once

#include <stdint.h>

typedef uint64_t paddr_t;

static inline void* phys_to_virt(paddr_t pa)
{
	return (void*) (uintptr_t) pa;
}

static inline paddr_t virt_to_phys(const void* va)
{
	return (paddr_t) (uintptr_t) va;
}
