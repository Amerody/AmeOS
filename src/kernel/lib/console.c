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

static bool s_panic = false;

#define OUT_BUFFER_SIZE 4096u
static struct ringbuf  s_out_buffer;
static struct spinlock s_queue_lock;
static struct spinlock s_drain_lock;

// ignores the lock. In a panic, the interrupted drain doesn't return
static void console_drain_locked()
{
	char c;
	while (ringbuf_get(&s_out_buffer, (uint8_t*) &c))
	{
		for (size_t i = 0; i < s_sinks_registered; i++)
		{
			s_consoles[i].putc(c);
		}
	}
}

static void console_drain()
{
	do
	{
		if (!spin_trylock(&s_drain_lock))
			return;

		console_drain_locked();

		spin_unlock(&s_drain_lock);
	}
	while (!ringbuf_is_empty(&s_out_buffer));
}

static void console_enqueue_buffer(const char buf[], size_t len)
{
	arch_irq_flags_t f = spin_lock_irqsave(&s_queue_lock);
	size_t           i = 0;
	while (i < len && ringbuf_put(&s_out_buffer, (uint8_t) buf[i]))
		i++;
	spin_unlock_irqrestore(&s_queue_lock, f);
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

	spin_lock(&s_drain_lock);
	s_consoles[s_sinks_registered] = *con;

	s_sinks_registered++;

	spin_unlock(&s_drain_lock);

	return SUCCESS;
}

void console_putc(char c)
{
	console_write(&c, 1);
}

void console_write(const char* buf, size_t len)
{
	if (!__atomic_load_n(&s_panic, __ATOMIC_ACQUIRE))
	{
		console_enqueue_buffer(buf, len);
		console_drain();
		return;
	}

	// Panic mode
	console_drain_locked(); // skip the lock if a panic has happened

	// Write directly to the sinks

	do
	{
		char c = *buf++;

		for (size_t i = 0; i < s_sinks_registered; i++)
		{
			s_consoles[i].putc(c);
		}
	}
	while (!buf);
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
	spin_lock(&s_drain_lock);
	console_drain_locked();

	for (size_t i = 0; i < s_sinks_registered; i++)
	{
		if (s_consoles[i].clear != NULL)
			s_consoles[i].clear();
	}

	spin_unlock(&s_drain_lock);
	console_drain();
}

void console_flush()
{
	if (!__atomic_load_n(&s_panic, __ATOMIC_ACQUIRE))
		spin_lock(&s_drain_lock);

	console_drain_locked();

	for (size_t i = 0; i < s_sinks_registered; i++)
	{
		if (s_consoles[i].flush != NULL)
			s_consoles[i].flush();
	}

	if (!__atomic_load_n(&s_panic, __ATOMIC_ACQUIRE))
	{
		spin_unlock(&s_drain_lock);
		console_drain();
	}
}

void console_panic_begin()
{
	__atomic_store_n(&s_panic, true, __ATOMIC_RELEASE);
}
