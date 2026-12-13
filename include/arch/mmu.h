// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Amerody

/**
 * @file mmu.h
 * @brief CPU-architecture contract for the boot-time MMU: build the early page tables,
 *        then turn on translation and the caches. Also defines the page size.
 * @ingroup arch
 *
 * #PAGE_SIZE is the translation granule. Everything that works in pages (the platform RAM
 * map, the physical page allocator) uses it, so the pages it hands out are exactly what one
 * page descriptor maps.
 *
 * This is the early MMU only: static tables, filled before translation is on and never
 * changed afterwards. The ranges to map come from the platform (platform_mmu_regions());
 * kmain() hands each one to arch_mmu_map() and then calls arch_mmu_enable().
 *
 * The kernel's later page tables (permissions per section, guard pages, per-process
 * address spaces) replace these; they need the physical page allocator.
 *
 * Context: boot CPU only, before other CPUs run and before interrupts are unmasked.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define PAGE_SHIFT 12u                  ///< log2 of the 4 KiB granule
#define PAGE_SIZE  (1ull << PAGE_SHIFT) ///< Translation granule: 4 KiB

	/// @brief How a mapped range behaves: its memory type and cacheability.
	enum mmu_mem_type
	{
		/// RAM: Normal memory, write-back cacheable, executable at EL1.
		MMU_MEM_TYPE_NORMAL,
		/// Memory shared with a non-coherent bus master that the CPU writes in bulk (e.g.
		/// the framebuffer): Normal memory, not cacheable, never executable.
		MMU_MEM_TYPE_NORMAL_NC,
		/// Peripheral registers: Device memory (no gathering, no reordering, no early
		/// write acknowledgement), never executable.
		MMU_MEM_TYPE_DEVICE,
	};

	/**
	 * @brief Adds a mapping of @p size bytes from @p va to @p pa to the early page tables.
	 *
	 * Uses the largest blocks the alignment of @p va, @p pa and the remaining size allow
	 * (aarch64: 1 GiB, 2 MiB, then 4 KiB pages). Does not touch the MMU itself: call
	 * arch_mmu_enable() once every range is mapped.
	 *
	 * On failure the ranges already mapped by this call stay mapped.
	 *
	 * @pre arch_mmu_enable() hasn't been called yet.
	 *
	 * @param va   First virtual address, page-aligned (4 KiB)
	 * @param pa   First physical address, page-aligned
	 * @param size Length in bytes, a non-zero multiple of the page size
	 * @param type Memory type of the whole range
	 *
	 * @retval SUCCESS            The range is mapped
	 * @retval -ERROR_INVALID_ARG Misaligned address or size, zero size, unknown type, or
	 *                            the range goes past the largest virtual address
	 * @retval -ERROR_BUSY        Part of the range is already mapped, or the MMU is already on
	 * @retval -ERROR_NO_SPACE    The static pool of page tables is exhausted
	 */
	int arch_mmu_map(uintptr_t va, uint64_t pa, size_t size, enum mmu_mem_type type);

	/**
	 * @brief Turns on address translation and the data and instruction caches.
	 *
	 * Refuses to enable when the kernel image (the linker range [__kernel_start,
	 * __kernel_end), which holds the code, data, page tables and boot stack) isn't
	 * mapped as #MMU_MEM_TYPE_NORMAL at its own address: turning the MMU on would then
	 * fault on the very next instruction. Only identity mappings are useful before this
	 * call for the same reason.
	 *
	 * After it returns, any access outside the mapped ranges takes a translation fault
	 * (a synchronous exception), and memory shared with other bus masters (the VideoCore
	 * mailbox, DMA) needs cache maintenance (see arch/cache.h).
	 *
	 * @retval SUCCESS        Translation and caches are on
	 * @retval -ERROR_BUSY    Already enabled
	 * @retval -ERROR_GENERIC The kernel image isn't fully identity-mapped as Normal
	 *                        memory; nothing was changed
	 */
	int arch_mmu_enable();

	/**
	 * @brief Tells whether arch_mmu_enable() has turned translation on.
	 * @return true once the MMU is on. Safe from any context.
	 */
	bool arch_mmu_is_enabled();

	/**
	 * @brief Prints the early page tables with kprintf(): one line per run of
	 *        consecutive entries with the same type and block size.
	 *
	 * Each line shows the virtual range, the physical address it starts at, the memory
	 * type and the block size used. For debugging (the shell's @c mmu command).
	 */
	void arch_mmu_dump();

#ifdef __cplusplus
}
#endif
