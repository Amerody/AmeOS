// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Amerody

#include "kernel/console.h"

#include "kernel/error.h"

#include <kernel/spinlock.h>
#include <lib/ringbuf.h>

#include <stddef.h>

/**
 * @file console.c
 * @brief Console sink registry: queues output bytes and drains them to all registered
 *        sinks, one context at a time (see console.h)
 * @ingroup console
 *
 * Two locks, one per side of the output queue (#s_out_buffer), whose ring buffer
 * allows only one producer and one consumer:
 * - #s_queue_lock turns every producer into one: it's held, with IRQs masked, only
 *   while bytes are copied into the queue.
 * - #s_drain_lock makes the drainer the only consumer, and the only code calling the
 *   sinks. Panic mode skips it (see console_drain_locked()).
 *
 * Lock order: code holding #s_drain_lock may take #s_queue_lock, never the other way
 * round.
 */

/// @brief Registered sinks, in registration order. Only the first #s_sinks_registered are valid
static struct console s_consoles[CONSOLE_MAX_SINKS];

/// @brief Number of valid entries in #s_consoles. Reset to 0 by console_init()
static size_t s_sinks_registered;

/// @brief True once console_panic_begin() was called; never cleared. Accessed only with
///        @c __atomic builtins
static bool s_panic = false;

/// @brief Capacity of the output queue in bytes. Must be a power of 2 (see ringbuf_init())
#define OUT_BUFFER_SIZE 4096u

/// @brief Output queue: bytes written but not yet sent to the sinks. Set up by console_init()
static struct ringbuf s_out_buffer;

/// @brief Serialises the producers of #s_out_buffer. Always taken with spin_lock_irqsave(),
///        because interrupt handlers print too
static struct spinlock s_queue_lock;

/**
 * @brief Held by whoever sends queued bytes to the sinks; outside panic mode, only its
 *        holder reads #s_out_buffer or calls a sink.
 *
 * Interrupt handlers only ever take it with spin_trylock(), and only normal context
 * (console_register(), console_clear(), console_flush()) waits for it with
 * spin_lock(). So unlike the rule in spinlock.h, it's taken without masking IRQs: a
 * handler that finds it taken returns instead of spinning, so it can't deadlock
 * against the code it interrupted.
 */
static struct spinlock s_drain_lock;

/**
 * @brief Sends every queued byte to all sinks, oldest first, until the queue is empty.
 *
 * The caller must hold #s_drain_lock, except in panic mode, where it is called
 * without it: the drain a panic interrupted never resumes, because the panic doesn't
 * return, so there is still only one consumer that runs.
 */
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

/**
 * @brief Drains the queue if no other context is draining it.
 *
 * Takes #s_drain_lock with spin_trylock(). If it's taken, returns at once: the
 * holder sends the bytes. After draining and releasing the lock, checks the queue
 * again and drains again if it isn't empty, so a byte that an interrupt handler
 * queued after the last read, but before the release (and failed to drain itself),
 * isn't left behind.
 *
 * Runs with IRQs as the caller left them. Safe from interrupt handlers.
 */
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

/**
 * @brief Copies @p buf into the output queue, under #s_queue_lock.
 *
 * The whole buffer is copied under one hold of the lock, so other contexts' bytes
 * can't land inside it. Stops at the first byte that doesn't fit: that byte and the
 * rest are silently dropped (decision 0007). Doesn't drain.
 *
 * @param buf Bytes to queue
 * @param len Number of bytes in @p buf
 */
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
	for (size_t j = 0; j < len; j++)
		for (size_t i = 0; i < s_sinks_registered; i++)
			s_consoles[i].putc(buf[j]);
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

bool console_panic_begin()
{
	return __atomic_exchange_n(&s_panic, true, __ATOMIC_ACQ_REL);
}
