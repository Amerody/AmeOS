// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Amerody

#pragma once

/**
 * @file kprintf.h
 * @brief Kernel printf: formatted output to the console.
 * @ingroup print
 *
 * A small printf() subset. Each message is formatted into a 256-byte buffer on the
 * stack and passed to console_write() in one go (a longer message in several
 * pieces of 256 bytes), which queues it and sends it to every registered sink.
 * So output from different contexts interleaves only between messages, or at
 * those 256-byte boundaries, never in the middle of a short message.
 *
 * The format string is parsed by fmt_vformat() from the kernel library, so the
 * supported conversions are the ones listed in format.h. To format into a buffer
 * instead of the console, use snprintf() from format.h.
 *
 * Context: same as console_write(), so safe from interrupt and exception handlers
 * and the panic path. Uses about 256 bytes of stack. Not before console_init().
 */

#include <stdarg.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

	/**
	 * @brief Prints a formatted string to the console.
	 *
	 * See format.h for the supported conversions.
	 *
	 * @param fmt Format string
	 * @param ... Arguments for the conversions in @p fmt
	 */
	__attribute__((format(printf, 1, 2))) void kprintf(const char* fmt, ...);

	/**
	 * @brief kprintf() with the arguments given as a @c va_list.
	 *
	 * For functions that take their own variadic arguments and forward them, such as
	 * panic().
	 *
	 * @param fmt Format string, as for kprintf()
	 * @param ap Arguments for the conversions in @p fmt. Started with @c va_start() by the
	 *           caller, which also calls @c va_end() afterwards
	 */
	void kvprintf(const char* fmt, va_list ap);

#ifdef __cplusplus
}
#endif
