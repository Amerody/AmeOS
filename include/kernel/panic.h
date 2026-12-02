// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Amerody

#pragma once

/**
 * @file panic.h
 * @brief Kernel panic: report an unrecoverable error and stop.
 * @ingroup print
 */

#ifdef __cplusplus
extern "C"
{
#endif

	/**
	 * @brief Prints a panic message to the console and stops this CPU. Never returns.
	 *
	 * Masks IRQs and switches the console to panic mode with console_panic_begin(), so the
	 * message bypasses the console's queue and drain lock. Then prints
	 * @c "*** KERNEL PANIC: " on a new line, the formatted message and a newline, and
	 * stops this CPU with arch_halt().
	 *
	 * If a panic or exception report is already in progress (console_panic_begin()
	 * returns true: the output itself panicked or faulted, for example inside a sink),
	 * it halts at once without printing anything.
	 *
	 * Callable from any context, including interrupt and exception handlers, and also
	 * while a console drain is in progress (see console_panic_begin()).
	 *
	 * @param fmt Format string; see kprintf.h for the supported conversions
	 * @param ... Arguments for the conversions in @p fmt
	 */
	[[noreturn]] void panic(const char* fmt, ...);

	[[noreturn]] void panic_stop(bool output_ok);

#ifdef __cplusplus
}
#endif
