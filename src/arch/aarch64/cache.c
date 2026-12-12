// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Amerody

#include "arch/cache.h"

#include <stdint.h>

/**
 * @file cache.c
 * @brief aarch64 implementation of the arch/cache.h contract (see cache.h)
 * @ingroup arch
 */

/// @brief CTR_EL0.DminLine: log2 of the number of 4-byte words in the smallest data cache line, bits [19:16]
#define CTR_EL0_DMINLINE(ctr) (((ctr) >> 16) & 0xFu)

/**
 * @brief Reads CTR_EL0 (Cache Type Register).
 * @return Contents of CTR_EL0.
 */
static inline uint64_t read_ctr_el0()
{
	uint64_t v;
	__asm__ volatile("mrs %0, ctr_el0" : "=r"(v));
	return v;
}

/// @brief Waits until every earlier cache maintenance operation and memory access has completed, for every observer
static inline void dsb_sy()
{
	__asm__ volatile("dsb sy" ::: "memory");
}

size_t arch_dcache_line_size()
{
	return (size_t) 4u << CTR_EL0_DMINLINE(read_ctr_el0());
}

void arch_dcache_clean_range(const void* start, size_t size)
{
	if (size == 0)
		return;

	const uintptr_t line = arch_dcache_line_size();
	const uintptr_t end  = (uintptr_t) start + size;
	for (uintptr_t addr = (uintptr_t) start & ~(line - 1); addr < end; addr += line)
		__asm__ volatile("dc cvac, %0" ::"r"(addr) : "memory");
	dsb_sy();
}

// Lines fully inside the range are invalidated (DC IVAC). A line only partly inside it
// holds bytes this call must not lose, so it is cleaned and invalidated (DC CIVAC).
void arch_dcache_invalidate_range(void* start, size_t size)
{
	if (size == 0)
		return;

	const uintptr_t line = arch_dcache_line_size();
	const uintptr_t mask = line - 1;
	const uintptr_t end  = (uintptr_t) start + size;
	for (uintptr_t addr = (uintptr_t) start & ~mask; addr < end; addr += line)
	{
		bool is_partial = addr < (uintptr_t) start || addr + line > end;
		if (is_partial)
			__asm__ volatile("dc civac, %0" ::"r"(addr) : "memory");
		else
			__asm__ volatile("dc ivac, %0" ::"r"(addr) : "memory");
	}
	dsb_sy();
}

void arch_dcache_clean_invalidate_range(const void* start, size_t size)
{
	if (size == 0)
		return;

	const uintptr_t line = arch_dcache_line_size();
	const uintptr_t end  = (uintptr_t) start + size;
	for (uintptr_t addr = (uintptr_t) start & ~(line - 1); addr < end; addr += line)
		__asm__ volatile("dc civac, %0" ::"r"(addr) : "memory");
	dsb_sy();
}
