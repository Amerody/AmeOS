// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Amerody

/**
 * @file addr.h
 * @brief The physical address type #paddr_t and the conversions between physical and
 *        kernel virtual addresses.
 * @ingroup kernel
 *
 * A physical address is an integer (#paddr_t), since the CPU can't dereference it once the
 * MMU is on. A kernel virtual address is a pointer. phys_to_virt() and virt_to_phys() are
 * the only place that knows how the two relate (decision 0009).
 *
 * Today the kernel runs on an identity map covering all of RAM, so both conversions are a
 * cast. Once the kernel moves to the higher half, they add or remove its offset and the
 * callers don't change.
 *
 * Context: no state, never block; callable from any context, including interrupt handlers.
 */

#pragma once

#include <stdint.h>

/**
 * @brief A physical address.
 *
 * An integer rather than a pointer, so it can't be dereferenced by mistake: convert it with
 * phys_to_virt() first. 64 bits wide, as the BCM2711 has physical addresses above 4 GiB.
 */
typedef uint64_t paddr_t;

/**
 * @brief Returns the kernel virtual address that maps the physical address @p pa.
 *
 * A cast while the kernel runs on the identity map.
 *
 * Precondition: @p pa is covered by the kernel's map (all RAM and the peripherals today).
 * Dereferencing the result of an address outside it raises a data abort.
 *
 * @param pa Physical address
 * @return   Kernel virtual address of @p pa
 */
static inline void* phys_to_virt(paddr_t pa)
{
	return (void*) (uintptr_t) pa;
}

/**
 * @brief Returns the physical address that the kernel virtual address @p va maps to.
 *
 * A cast while the kernel runs on the identity map. Only valid for addresses in the
 * kernel's own map (for example the kernel image or memory from phys_to_virt()), not for
 * the address space of a future process.
 *
 * @param va Kernel virtual address
 * @return   Physical address @p va maps to
 */
static inline paddr_t virt_to_phys(const void* va)
{
	return (paddr_t) (uintptr_t) va;
}
