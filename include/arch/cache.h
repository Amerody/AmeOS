// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Amerody

/**
 * @file cache.h
 * @brief CPU-architecture contract for data cache maintenance by address range.
 * @ingroup arch
 *
 * Needed once the MMU maps RAM as cacheable (arch_mmu_enable()) for any buffer that
 * another bus master reads or writes behind the CPU's back: the VideoCore mailbox, DMA.
 * Those masters see RAM, not the CPU's caches, so:
 *   - before handing a buffer to them, clean it (the CPU's writes reach RAM);
 *   - after they wrote it, invalidate it (the CPU's next reads come from RAM, not from
 *     lines the CPU fetched, possibly speculatively, while the device was working).
 *
 * Every operation works on whole cache lines, to the point of coherency (where all
 * observers see the same copy). Invalidating a line also drops anything the CPU
 * wrote to the rest of that line, so a shared buffer must start on a line boundary
 * and cover whole lines (see arch_dcache_line_size()).
 *
 * Each function returns only after the maintenance has completed (it ends with a
 * full-system barrier). They are harmless while the caches are still off.
 *
 * Context: any, including interrupt handlers.
 *
 * aarch64 reference: ARM ARM, "DC CVAC", "DC IVAC" and "DC CIVAC" in the
 * system instruction descriptions, and CTR_EL0 for the line size.
 */
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

	/**
	 * @brief Size of the smallest data cache line of this CPU, in bytes.
	 *
	 * Buffers shared with another bus master must be aligned to it and be a multiple of
	 * it in size. aarch64: read from CTR_EL0.DminLine (64 bytes on the Cortex-A72).
	 *
	 * @return The line size in bytes, a power of two.
	 */
	size_t arch_dcache_line_size();

	/**
	 * @brief Writes the dirty data cache lines covering [@p start, @p start + @p size)
	 *        back to memory. The lines stay valid in the cache.
	 *
	 * Use before another bus master reads the buffer.
	 *
	 * @param start First byte of the range; any alignment (whole lines are cleaned)
	 * @param size  Length in bytes; 0 does nothing
	 */
	void arch_dcache_clean_range(const void* start, size_t size);

	/**
	 * @brief Discards the data cache lines covering [@p start, @p start + @p size), so
	 *        the next reads come from memory.
	 *
	 * Use after another bus master wrote the buffer and before the CPU reads it.
	 *
	 * A line only partly inside the range (at an unaligned @p start or end) is cleaned
	 * and invalidated instead, so the bytes outside the range are kept. That line's bytes
	 * inside the range are then whatever the CPU last had: align shared buffers to
	 * arch_dcache_line_size() so this never happens.
	 *
	 * @param start First byte of the range
	 * @param size  Length in bytes; 0 does nothing
	 */
	void arch_dcache_invalidate_range(void* start, size_t size);

	/**
	 * @brief Writes back, then discards, the data cache lines covering
	 *        [@p start, @p start + @p size).
	 *
	 * @param start First byte of the range; any alignment (whole lines are affected)
	 * @param size  Length in bytes; 0 does nothing
	 */
	void arch_dcache_clean_invalidate_range(const void* start, size_t size);

#ifdef __cplusplus
}
#endif
