// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Amerody

/**
 * @file pmm.h
 * @brief Physical page allocator: hands out runs of physically contiguous 4 KiB frames.
 * @ingroup kernel
 *
 * A bitmap allocator (decision 0009). Two bitmaps, @c used and @c head, give each frame
 * one of four states (#pmm_frame_state): free, reserved (never handed out nor freed),
 * first frame of an allocation, or inside an allocation. The @c head bit lets
 * pmm_free_pages() find the size of an allocation and reject wrong addresses.
 *
 * The bitmaps are static and cover the first 8 GiB of physical memory; RAM above that is
 * ignored. Allocation is a first-fit linear scan, so it is slow and memory can fragment.
 *
 * Context: call from thread context only, never from an interrupt handler. One spinlock
 * protects the allocator; it is taken without masking IRQs, so a handler that called in
 * while the lock is held would spin forever. Calls never block, apart from waiting for
 * that lock.
 *
 * Pages are not zeroed: callers that need zeroed memory (page tables, process memory) must
 * clear it themselves. In debug builds (@c KERNEL_DEBUG), freed pages are filled with
 * @c 0xDEADBEEF to make use-after-free easier to spot.
 */

#pragma once

#include "kernel/mm/addr.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

	/**
	 * @brief Initializes the physical page allocator from memmap_usable_regions().
	 *
	 * Every frame starts reserved. The frames of the usable regions (the platform RAM map
	 * without the kernel image) are then marked free, up to 8 GiB and to the first
	 * #MEMMAP_MAX_PLATFORM_REGIONS regions. Frames that aren't in a usable region (holes,
	 * GPU memory, the kernel image, the DTB) stay reserved forever. Page 0 is then marked
	 * reserved again, so 0 is never a valid allocation and pmm_alloc_pages() can use it
	 * as its failure value.
	 *
	 * Precondition: call once, on the boot CPU, after platform_init() and before any other
	 * pmm_*() function.
	 *
	 * @return Number of free pages. 0 means there is no usable RAM, and every allocation
	 *         will fail.
	 */
	uint32_t pmm_init();

	/**
	 * @brief Allocates @p page_count physically contiguous pages.
	 *
	 * Returns the lowest-addressed run of @p page_count free frames whose first frame is
	 * aligned to @p align. The pages are not zeroed.
	 *
	 * @param page_count Number of 4 KiB pages to allocate; at least 1
	 * @param align      Alignment of the first page, in bytes: a power of two of at least
	 *                   #PAGE_SIZE (#PAGE_SIZE means no extra alignment)
	 *
	 * @return Physical address of the first page. Free the whole run with
	 *         pmm_free_pages() on that address.
	 * @retval 0 @p page_count is 0 or more than the allocator manages, @p align is not a
	 *           power of two or is smaller than #PAGE_SIZE, or no aligned run of free
	 *           frames is long enough
	 */
	paddr_t pmm_alloc_pages(uint32_t page_count, uint32_t align);

	/**
	 * @brief Frees the allocation that starts at @p pa.
	 *
	 * The size isn't needed: every frame after the first one that is still inside the
	 * allocation is freed too. In debug builds, the freed pages are filled with
	 * @c 0xDEADBEEF.
	 *
	 * @param pa Physical address returned by pmm_alloc_pages()
	 *
	 * @retval SUCCESS         The allocation was freed
	 * @retval -ERROR_BAD_FREE @p pa is not page-aligned, is above the highest usable
	 *                         frame, or is not the first frame of an allocation (a double
	 *                         free, a reserved frame or a frame inside an allocation).
	 *                         Nothing was changed.
	 */
	int pmm_free_pages(paddr_t pa);

	/// @brief Usage counters returned by pmm_get_stats(), all in pages.
	struct pmm_stats
	{
		size_t total_pages;      ///< Pages free right after pmm_init(): all RAM the allocator manages
		size_t free_pages;       ///< Pages free now
		size_t largest_free_run; ///< Longest run of consecutive free pages, ignoring alignment
	};

	/**
	 * @brief Fills @p out with the allocator's counters, read together under the lock.
	 *
	 * Meant for debugging (the @c pmm shell command): finding #pmm_stats::largest_free_run
	 * scans the whole bitmap while holding the lock.
	 *
	 * @param out Filled with the counters; must not be NULL
	 */
	void pmm_get_stats(struct pmm_stats* out);

	/**
	 * @brief Recounts the free frames in the bitmaps and compares them with the stored count.
	 *
	 * A debugging aid: it scans the whole bitmap while holding the lock. It only checks the
	 * count, not that the frames inside each allocation follow a first frame.
	 *
	 * @retval true  The number of free frames matches the stored free page count
	 * @retval false They differ: the bitmaps or the counter were corrupted
	 */
	bool pmm_check();

	/**
	 * @brief State of one frame, as returned by pmm_frame_state().
	 *
	 * The first four values are the two bitmap bits as @c (used << 1) | head, and
	 * pmm_frame_state() relies on that: don't reorder them.
	 */
	enum pmm_frame_state
	{
		PMM_FRAME_FREE,     ///< used 0, head 0: can be allocated
		PMM_FRAME_RESERVED, ///< used 0, head 1: never handed out nor freed
		PMM_FRAME_INSIDE,   ///< used 1, head 0: part of an allocation, not its first frame
		PMM_FRAME_HEAD,     ///< used 1, head 1: first frame of an allocation
		PMM_FRAME_ERROR     ///< The address is above the highest usable frame
	};

	/**
	 * @brief Returns the state of the frame that contains @p pa.
	 *
	 * @p pa doesn't have to be page-aligned. Meant for debugging: the state can change as
	 * soon as the function returns, if another caller allocates or frees.
	 *
	 * @param pa Any physical address inside the frame
	 *
	 * @return State of the frame
	 * @retval PMM_FRAME_ERROR @p pa is above the highest usable frame
	 */
	enum pmm_frame_state pmm_frame_state(paddr_t pa);

#ifdef __cplusplus
}
#endif
