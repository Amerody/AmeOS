// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Amerody

#include "kernel/kprintf.h"

#include "kernel/console.h"

#include <arch/irq.h>
#include <lib/format.h>
#include <lib/math.h>

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @file kprintf.c
 * @brief kprintf() / kvprintf() implementation: runs the lib formatter (fmt_vformat())
 *        with an output that collects the message in a buffer on the stack and passes
 *        it to console_write()
 * @ingroup print
 */

/// @brief Size in bytes of kvprintf()'s buffer on the stack: messages longer than this
///        reach console_write() in several pieces. Every kprintf() call uses this much
///        stack, also in interrupt and exception handlers
#define BUFFER_SIZE 256u

/**
 * @brief Console output for fmt_vformat(): stores @p c in the buffer of @p o and
 *        passes the buffer to console_write() when it is full.
 *
 * Uses the buffer members of @p o, but not with the meaning format.h gives @c len
 * for snprintf(): here @c len is the number of characters waiting in @c buf, and it
 * goes back to 0 every time the buffer is written out. kvprintf() writes out what is
 * left at the end.
 *
 * @param o Output set up by kvprintf(): @c buf, @c size and @c len must be valid
 * @param c Character to print
 */
static void console_out(struct fmt_out* o, char c)
{
	o->buf[o->len++] = c;
	if (o->len >= o->size)
	{
		console_write(o->buf, o->len);
		o->len = 0;
	}
}

void kvprintf(const char* fmt, va_list ap)
{
	char           buf[BUFFER_SIZE];
	struct fmt_out out;
	out.putc = console_out;
	out.buf  = buf;
	out.size = BUFFER_SIZE;
	out.len  = 0;
	fmt_vformat(&out, fmt, ap);
	if (out.len > 0)
		console_write(out.buf, out.len);
}

__attribute__((format(printf, 1, 2))) void kprintf(const char* fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	kvprintf(fmt, ap);
	va_end(ap);
}
