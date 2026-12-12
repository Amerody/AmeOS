// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Amerody

#pragma once

/**
 * @file memmap.h
 * @brief The RAM the kernel may hand out: the platform RAM map minus the kernel image.
 * @ingroup kernel
 *
 * platform_mem_regions() excludes firmware and GPU memory but still contains the
 * kernel image (see platform.h). This module removes the range
 * [__kernel_start, __kernel_end) from the linker script, which covers the image,
 * .bss and the boot stack and is page-aligned at both ends.
 *
 * Precondition: call only after platform_init().
 *
 * Context: reads only, so it may be called from any context.
 */

#include <hal/platform.h>

#include <stddef.h>

/// @brief Maximum number of platform regions memmap_usable_regions() looks at.
#define MEMMAP_MAX_PLATFORM_REGIONS 16u

#ifdef __cplusplus
extern "C"
{
#endif

	/**
	 * @brief Describe the RAM that is free for the physical allocator.
	 *
	 * Same regions as platform_mem_regions(), with the kernel image cut out (a
	 * region containing it may become two). Regions stay sorted, non-overlapping and
	 * page-aligned. Only the first #MEMMAP_MAX_PLATFORM_REGIONS platform regions are
	 * considered; RAM past them is left out.
	 *
	 * Follows the snprintf convention: the return value is the total number of
	 * regions, which may exceed @p max. At most @p max entries are written.
	 *
	 * @param out Array to fill; may be NULL when @p max is 0 (to just count).
	 * @param max Capacity of @p out in entries.
	 * @return    Total number of usable regions.
	 */
	size_t memmap_usable_regions(struct mem_region* out, size_t max);

#ifdef __cplusplus
}
#endif
