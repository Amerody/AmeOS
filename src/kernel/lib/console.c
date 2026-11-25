// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Amerody

#include "kernel/console.h"

#include "kernel/error.h"

#include <kernel/spinlock.h>
#include <lib/ringbuf.h>

#include <stddef.h>

/**
 * @file console.c
 * @brief Console sink registry: fans every output byte out to all registered sinks
 *        (see console.h)
 * @ingroup console
 */

/// @brief Registered sinks, in registration order. Only the first #s_sinks_registered are valid
static struct console s_consoles[CONSOLE_MAX_SINKS];

/// @brief Number of valid entries in #s_consoles. Reset to 0 by console_init()
static size_t s_sinks_registered;

#define OUT_BUFFER_SIZE 4096u
static struct ringbuf  s_out_buffer;
static struct spinlock s_lock;

static void console_drain()
{
	arch_irq_flags_t f = spin_lock_irqsave(&s_lock);

	char c;
	while (ringbuf_get(&s_out_buffer, (uint8_t*) &c))
	{
		for (size_t i = 0; i < s_sinks_registered; i++)
		{
			s_consoles[i].putc(c);
		}
	}

	spin_unlock_irqrestore(&s_lock, f);
}

void console_init()
{
	static char out[OUT_BUFFER_SIZE];
	s_sinks_registered = 0;
	ringbuf_init(&s_out_buffer, (uint8_t*) &out, OUT_BUFFER_SIZE);
}

int console_register(const struct console* con)
{
	if (s_sinks_registered >= CONSOLE_MAX_SINKS)
		return -ERROR_NO_SPACE;

	if (!con || !con->putc)
		return -ERROR_INVALID_ARG;

	s_consoles[s_sinks_registered] = *con;

	s_sinks_registered++;

	return SUCCESS;
}

void console_putc(char c)
{
	ringbuf_put(&s_out_buffer, (uint8_t) c);
	if (spin_trylock(&s_lock))
	{
		console_drain();
		spin_unlock(&s_lock);
	}
}

void console_write(const char* buf, size_t len)
{
	for (size_t i = 0; i < len; i++)
	{
		console_putc(buf[i]);
	}
}

bool console_getc(char* c)
{
	for (size_t i = 0; i < s_sinks_registered; i++)
	{
		if (s_consoles[i].getc != NULL && s_consoles[i].getc(c))
			return true;
	}

	return false;
}

void console_clear()
{
	for (size_t i = 0; i < s_sinks_registered; i++)
	{
		if (s_consoles[i].clear != NULL)
			s_consoles[i].clear();
	}
}

void console_flush()
{
	for (size_t i = 0; i < s_sinks_registered; i++)
	{
		if (s_consoles[i].flush != NULL)
			s_consoles[i].flush();
	}
}
