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
 *        with an output that writes each character to console_putc()
 * @ingroup print
 */

#define BUFFER_SIZE 256u

/**
 * @brief Console output for fmt_vformat(): sends @p c to console_putc().
 *
 * Uses none of the buffer members of @p o.
 *
 * @param o Output (unused)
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
