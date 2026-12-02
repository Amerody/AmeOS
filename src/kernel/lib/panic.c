// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Amerody

#include "kernel/panic.h"

#include "kernel/console.h"
#include "kernel/delay.h"
#include "kernel/kprintf.h"

#include <arch/arch.h>
#include <arch/irq.h>
#include <hal/platform.h>

#include <stdarg.h>

/**
 * @file panic.c
 * @brief panic() implementation (see panic.h)
 * @ingroup print
 */

void panic_stop(bool output_ok)
{
	if (output_ok)
		console_flush(); // panic mode skips the drain lock; mini UART waits for TX idle
	if (KERNEL_PANIC_REBOOT)
	{
		delay_ms(5000); // time to read the screen; also slows down a boot loop
		platform_reboot();
	}
	arch_halt();
}

void panic(const char* fmt, ...)
{
	arch_irq_disable();
	if (console_panic_begin())
		panic_stop(false); // already panicking: the output itself faulted

	va_list ap;
	kprintf("\n*** KERNEL PANIC: ");
	va_start(ap, fmt);
	kvprintf(fmt, ap);
	va_end(ap);
	kprintf("\n");
	panic_stop(true);
}
