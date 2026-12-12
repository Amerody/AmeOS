// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Amerody

#include "kernel/mm/memmap.h"

#include <stdint.h>

/**
 * @file memmap.c
 * @brief Kernel-image subtraction from the platform RAM map (see memmap.h)
 * @ingroup kernel
 */

/// @brief First byte of the kernel image (rpi4.ld), page-aligned
extern char __kernel_start[];
/// @brief One past the last byte the kernel owns, including the boot stack (rpi4.ld), page-aligned
extern char __kernel_end[];

/**
 * @brief Appends [base, end) to @p out if it isn't empty, counting it even when @p out is full.
 * @param out   Array to fill
 * @param max   Capacity of @p out in entries
 * @param count In/out: total number of regions so far
 * @param base  First byte
 * @param end   One past the last byte
 */
static void emit(struct mem_region* out, size_t max, size_t* count, uintptr_t base, uintptr_t end)
{
	if (base >= end)
		return;
	if (*count < max)
		out[*count] = (struct mem_region){ base, end - base };
	(*count)++;
}

// Each region is cut against [__kernel_start, __kernel_end): the part below it and the part
// above it are kept, in that order, so the output stays sorted.
size_t memmap_usable_regions(struct mem_region* out, size_t max)
{
	struct mem_region regions[MEMMAP_MAX_PLATFORM_REGIONS];
	size_t            total = platform_mem_regions(regions, MEMMAP_MAX_PLATFORM_REGIONS);
	if (total > MEMMAP_MAX_PLATFORM_REGIONS)
		total = MEMMAP_MAX_PLATFORM_REGIONS;

	const uintptr_t kb    = (uintptr_t) __kernel_start;
	const uintptr_t ke    = (uintptr_t) __kernel_end;
	size_t          count = 0;

	for (size_t i = 0; i < total; i++)
	{
		uintptr_t base = regions[i].base;
		uintptr_t end  = base + regions[i].size;

		if (ke <= base || kb >= end)
		{
			emit(out, max, &count, base, end); // no overlap
			continue;
		}
		emit(out, max, &count, base, kb); // below the kernel (empty if the kernel starts first)
		emit(out, max, &count, ke, end);  // above the kernel (empty if the kernel ends last)
	}
	return count;
}
