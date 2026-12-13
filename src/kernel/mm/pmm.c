// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Amerody

#include "kernel/mm/pmm.h"

#include "arch/mmu.h"
#include "kernel/error.h"
#include "kernel/mm/memmap.h"
#include "kernel/spinlock.h"

#include <lib/math.h>

/**
 * @file pmm.c
 * @brief Bitmap implementation of the physical page allocator (see pmm.h, decision 0009)
 * @ingroup kernel
 *
 * Frame number @c pfn is bit <tt>pfn % 64</tt> of word <tt>pfn / 64</tt> in each bitmap.
 * Frames are numbered from physical address 0, which is where RAM starts on the Pi 4.
 * Unless a comment says otherwise, the static helpers expect the caller to hold #s_lock.
 */

#define MAX_MEM_BYTES   (1ull << 33) ///< Physical memory the bitmaps cover: 8 GiB, the largest Pi 4
#define PAGES_PER_ENTRY 64u          ///< Frames per bitmap word (one bit each)
/// @brief Words in each bitmap: one bit per 4 KiB frame of #MAX_MEM_BYTES
#define BITMAP_SIZE     ((MAX_MEM_BYTES / PAGE_SIZE) / PAGES_PER_ENTRY)

/// @brief Set on reserved frames and on the first frame of each allocation
static uint64_t s_head[BITMAP_SIZE];
/// @brief Set on every frame of an allocation
static uint64_t s_used[BITMAP_SIZE];
/// @brief One past the highest usable frame; no scan goes past it. Set once by pmm_init().
static size_t s_max_pfn;

/// @brief Protects the bitmaps and the counters. Never taken from an interrupt handler.
static struct spinlock s_lock;

// utility / debug
/// @brief Pages that were free right after pmm_init(). Set once by pmm_init().
static size_t s_total_pages;
/// @brief Pages free now: frames with neither bit set
static size_t s_free_pages;

#ifdef KERNEL_DEBUG

/**
 * @brief Fills the page of frame @p pfn with @c 0xDEADBEEF, so a use-after-free reads an
 *        obvious pattern. Debug builds only.
 * @param pfn Frame number of the page; it must be mapped through phys_to_virt()
 */
static void poison_page(size_t pfn)
{
	uint32_t* p = phys_to_virt((paddr_t) pfn << PAGE_SHIFT);
	for (size_t i = 0; i < PAGE_SIZE / sizeof(uint32_t); i++)
		p[i] = 0xDEADBEEFu;
}

#endif

/**
 * @brief Tests the bit of frame @p pfn in @p map.
 * @param map #s_used or #s_head
 * @param pfn Frame number, below #BITMAP_SIZE * #PAGES_PER_ENTRY
 * @retval true  The bit is set
 * @retval false The bit is clear
 */
static inline bool frame_test(const uint64_t* map, size_t pfn)
{
	return (map[pfn / PAGES_PER_ENTRY] & (1ull << (pfn % PAGES_PER_ENTRY))) != 0;
}

/**
 * @brief Sets the bit of frame @p pfn in @p map.
 * @param map #s_used or #s_head
 * @param pfn Frame number, below #BITMAP_SIZE * #PAGES_PER_ENTRY
 */
static inline void frame_set(uint64_t* map, size_t pfn)
{
	map[pfn / PAGES_PER_ENTRY] |= (1ull << (pfn % PAGES_PER_ENTRY));
}

/**
 * @brief Clears the bit of frame @p pfn in @p map.
 * @param map #s_used or #s_head
 * @param pfn Frame number, below #BITMAP_SIZE * #PAGES_PER_ENTRY
 */
static inline void frame_clear(uint64_t* map, size_t pfn)
{
	map[pfn / PAGES_PER_ENTRY] &= ~(1ull << (pfn % PAGES_PER_ENTRY));
}

/**
 * @brief Tells whether frame @p pfn can be allocated: neither its @c used nor its @c head
 *        bit is set.
 * @param pfn Frame number, below #BITMAP_SIZE * #PAGES_PER_ENTRY
 * @retval true  The frame is free
 * @retval false The frame is reserved or part of an allocation
 */
static inline bool frame_is_free(size_t pfn)
{
	return !frame_test(s_used, pfn) && !frame_test(s_head, pfn);
}

// Doesn't take s_lock: it runs once, on the boot CPU, before anything else can call in.
uint32_t pmm_init()
{
	s_free_pages = 0;
	// Set every block as reserved
	for (size_t i = 0; i < BITMAP_SIZE; i++)
	{
		s_head[i] = ~0ull;
		s_used[i] = 0ull;
	}

	// mark the usable regions free
	struct mem_region regions[MEMMAP_MAX_PLATFORM_REGIONS];
	size_t            count = min_size(memmap_usable_regions(regions, MEMMAP_MAX_PLATFORM_REGIONS), MEMMAP_MAX_PLATFORM_REGIONS);

	s_max_pfn = 0;
	for (size_t i = 0; i < count; i++)
	{
		size_t start = regions[i].base >> PAGE_SHIFT;
		size_t end   = start + regions[i].size / PAGE_SIZE;

		const size_t limit = BITMAP_SIZE * PAGES_PER_ENTRY; // frames the bitmap can hold
		if (start >= limit)
			continue; // region is entirely above 8 GiB: skip it
		if (end > limit)
			end = limit; // region crosses 8 GiB so keep only the part below

		for (size_t p = start; p < end; p++)
			frame_clear(s_head, p);
		s_free_pages += end - start; // count only the frames you actually freed
		if (end > s_max_pfn)
			s_max_pfn = end;
	}

	// Re-reserve page 0
	if (!frame_test(s_head, 0))
	{
		frame_set(s_head, 0);
		s_free_pages--;
	}

	s_total_pages = s_free_pages;
	return s_free_pages;
}

// First fit: when frame j of a candidate run isn't free, no start at or before j can work,
// so the next candidate is the first aligned frame after j.
paddr_t pmm_alloc_pages(uint32_t page_count, uint32_t align)
{
	// page count checks
	if (page_count == 0 || page_count > s_max_pfn)
		return 0;

	// align checks
	if ((align & (align - 1)) != 0 || align < PAGE_SIZE)
		return 0;

	size_t align_frames = align >> PAGE_SHIFT;

	spin_lock(&s_lock);

	if (page_count > s_free_pages)
	{
		spin_unlock(&s_lock);
		return 0;
	}

	size_t start = 0;
	bool   found = false;
	while (start + page_count <= s_max_pfn && !found)
	{
		// check frames [start, start + page_count - 1] in order.
		size_t end = start + page_count;
		size_t j   = start;
		while (j < end && frame_is_free(j))
			j++;

		if (j == start + page_count)
			found = true;
		else
			start = ((j + 1) + align_frames - 1) & ~(align_frames - 1);
	}

	paddr_t ret = 0;
	if (found)
	{
		// we found a place to put the memory
		for (size_t i = start; i < start + page_count; i++)
		{
			/// @todo: make more efficient
			frame_set(s_used, i);
		}
		frame_set(s_head, start);
		s_free_pages -= page_count;
		ret = (paddr_t) start << PAGE_SHIFT;
	}

	spin_unlock(&s_lock);

	return ret;
}

int pmm_free_pages(paddr_t pa)
{
	// validation
	if ((pa & (PAGE_SIZE - 1)) != 0)
		return -ERROR_BAD_FREE;

	size_t pfn = pa >> PAGE_SHIFT;
	if (pfn >= s_max_pfn)
		return -ERROR_BAD_FREE;

	spin_lock(&s_lock);

	// check state
	if (!(frame_test(s_used, pfn) && frame_test(s_head, pfn)))
	{
		// pfn is not the first frame of an allocation
		spin_unlock(&s_lock);
		return -ERROR_BAD_FREE;
	}

	// clear the first frame
	frame_clear(s_used, pfn);
	frame_clear(s_head, pfn);

#ifdef KERNEL_DEBUG
	poison_page(pfn);
#endif

	uint32_t n = 1;

	size_t p = pfn + 1;
	// while p is inside an allocation (`used` set, `head` clear)
	while (p < s_max_pfn && frame_test(s_used, p) && !frame_test(s_head, p))
	{
		frame_clear(s_used, p);
#ifdef KERNEL_DEBUG
		poison_page(p);
#endif
		p++;
		n++;
	}

	s_free_pages += n;

	spin_unlock(&s_lock);

	return SUCCESS;
}

/**
 * @brief Finds the longest run of consecutive free frames below #s_max_pfn, ignoring
 *        alignment. Linear in the number of frames.
 *
 * The caller must hold #s_lock: spinlocks aren't recursive, so this function can't take it.
 *
 * @return Length of the longest free run, in frames (0 if no frame is free)
 */
static size_t scan_largest_free_run()
{
	size_t n       = 0;
	size_t largest = 0;
	for (size_t i = 0; i < s_max_pfn; i++)
	{
		if (frame_is_free(i))
			n++;
		else
		{
			if (n > largest)
				largest = n;

			n = 0;
		}
	}

	if (n > largest)
		largest = n;

	return largest;
}

void pmm_get_stats(struct pmm_stats* out)
{
	spin_lock(&s_lock);

	out->free_pages       = s_free_pages;
	out->total_pages      = s_total_pages;
	out->largest_free_run = scan_largest_free_run();

	spin_unlock(&s_lock);
}

bool pmm_check()
{
	spin_lock(&s_lock);
	size_t n = 0;
	for (size_t i = 0; i < s_max_pfn; i++)
	{
		if (frame_is_free(i))
			n++;
	}
	bool ok = n == s_free_pages;

	spin_unlock(&s_lock);
	return ok;
}

enum pmm_frame_state pmm_frame_state(paddr_t pa)
{
	size_t pfn = pa >> PAGE_SHIFT;
	if (pfn >= s_max_pfn)
		return PMM_FRAME_ERROR;

	spin_lock(&s_lock);

	int head = (int) frame_test(s_head, pfn);
	int used = (int) frame_test(s_used, pfn);

	spin_unlock(&s_lock);

	return ((used << 1) | head);
}
