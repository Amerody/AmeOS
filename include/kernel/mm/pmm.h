// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Amerody

#pragma once

#include "kernel/mm/addr.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

	/**
    * @brief Initializes the physical page allocator
    *
    * Makes an initial pass, setting @p head to 0xFF to mark every block as reserved,
    * then it marks the usable regions free by clearing the corresponding @p head bits 
    * and finally it re-reserves page 0.
    * 
    * @return the number of free pages
    */
	uint32_t pmm_init();

	/**
    * @brief Allocates physical pages
    * 
    * @param page_count How many pages to allocate
    * @param align a power of two, at least 4KiB (no extra alignment)
    * @return physical address of the first allocated page or 0 if not enough space is available
    */
	paddr_t pmm_alloc_pages(uint32_t page_count, uint32_t align);

	/**
    * @brief Frees the given page allocation
    * 
    * @param pa Physical address of the allocation
    *
    * @return error code
    */
	int pmm_free_pages(paddr_t pa);

	struct pmm_stats
	{
		size_t total_pages;
		size_t free_pages;
		size_t largest_free_run;
	};

	void pmm_get_stats(struct pmm_stats* out);

	bool pmm_check();

	enum pmm_frame_state
	{
		PMM_FRAME_FREE,
		PMM_FRAME_RESERVED,
		PMM_FRAME_INSIDE,
		PMM_FRAME_HEAD,
		PMM_FRAME_ERROR
	};

	enum pmm_frame_state pmm_frame_state(paddr_t pa);

#ifdef __cplusplus
}
#endif
