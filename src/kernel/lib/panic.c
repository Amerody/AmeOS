// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Amerody

#include "kernel/panic.h"

#include "kernel/console.h"
#include "kernel/kprintf.h"

#include <arch/arch.h>
#include <arch/irq.h>

#include <stdarg.h>

/**
 * @file panic.c
 * @brief panic() implementation (see panic.h)
 * @ingroup print
 */

/// @brief True once panic() has started. Checked with IRQs masked, so a panic raised
///        while the panic output is printed halts instead of printing again
static bool s_panic = false;

void panic(const char* fmt, ...)
{
	arch_irq_disable();
	// Avoid nested panics
	if (s_panic)
		arch_halt();

	s_panic = true;
	console_panic_begin();
	va_list ap;
	kprintf("\n*** KERNEL PANIC: ");
	va_start(ap, fmt);
	kvprintf(fmt, ap);
	va_end(ap);
	kprintf("\n");
	arch_halt();
}
