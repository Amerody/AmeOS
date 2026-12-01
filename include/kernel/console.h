// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Amerody

/**
 * @file console.h
 * @brief Kernel console: a registry of output sinks that kprintf() writes to,
 *        which can also be read from.
 * @ingroup console
 *
 * The registry (src/kernel/lib/console.c) knows nothing about devices. It keeps
 * a small list of sinks and sends every byte to all of them. A sink may also
 * provide input (a @c getc), which console_getc() reads, a way to clear
 * its screen (a @c clear), which console_clear() calls, and a way to wait
 * until its output has left the device (a @c flush), which console_flush()
 * calls. Concrete sinks
 * (UART, framebuffer, ...) live in src/drivers/; kmain() initialises
 * the registry and then asks each driver it wants to register its sink:
 *
 * @code
 * console_init();
 * console_uart_init(1);           // driver registers its sink (UART1)
 * console_fb_init();
 * kprintf("hello\n");             // kprintf() ends up in console_write()
 * @endcode
 *
 * Output is raw bytes. The registry does no newline translation: each sink
 * handles that itself, because it depends on the device (a serial terminal
 * wants "\r\n", a framebuffer console treats '\n' natively).
 *
 * Output is queued, then drained (see decision 0007). console_write() puts its
 * whole buffer in a 4 KiB output queue in one go, then tries to drain the queue:
 * send every queued byte to all sinks. Only one context drains at a time. A
 * context that finds a drain in progress returns at once and leaves its bytes
 * to that drain, so the sinks are never entered by two contexts at once, and the
 * context that drains may also send output that other contexts queued. Output
 * from different contexts interleaves only between console_write() calls, not
 * inside one. When the queue is full, new bytes are silently dropped.
 *
 * Context:
 * - console_putc() and console_write() are safe from interrupt and exception
 *   handlers. The queue is locked with IRQs masked only while bytes are copied
 *   into it; the sinks run with the IRQ mask the draining caller had.
 * - console_register(), console_clear() and console_flush() wait for any drain
 *   in progress, so they must not be called from an interrupt handler: a
 *   handler that interrupted a drain would wait forever.
 * - After console_panic_begin(), output ignores the drain lock: what is already
 *   queued is sent, then new output goes straight to the sinks without being
 *   queued, so a panic that interrupted a drain still prints.
 * - Nothing may print before console_init(), because the queue has no storage
 *   until then.
 */
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

/** @brief Maximum number of sinks that can be registered at once. */
#define CONSOLE_MAX_SINKS 4

	/** @brief An output sink, optionally also an input source. */
	struct console
	{
		/** Short name for diagnostics, e.g. "uart". Must stay valid (use a string
		 *  literal). */
		const char* name;

		/**
		 * Send one byte to the device. Must work with CPU IRQs masked and without
		 * kernel services (see the context note above). Must not call back into
		 * the console. Called by one context at a time (the one draining), except
		 * in panic mode, where a panic may call it while an interrupted call is
		 * still in progress.
		 */
		void (*putc)(char c);

		/**
		 * Take one received byte from the device, if there is one. Must never
		 * block: return false when nothing is available. NULL for output-only
		 * devices (e.g. the framebuffer). Must not call back into the console.
		 * Returns true if a byte was stored in @p c.
		 */
		bool (*getc)(char* c);

		/**
		 * Clear the device's screen and move its cursor to the top-left corner.
		 * NULL if the device has nothing to clear. Same rules as @c putc.
		 */
		void (*clear)(void);

		/**
		 * Wait until every byte already given to @c putc has left the device (for a
		 * UART: its transmit FIFO has drained). NULL if the device has nothing to
		 * wait for. Same rules as @c putc; it may busy-wait.
		 */
		void (*flush)(void);
	};

	/**
	 * @brief Reset the registry to empty (no sinks) and set up the output queue.
	 *
	 * Call once, early in kmain(), before registering any sink and before anything
	 * prints: until then the output queue has no storage. Calling it again later
	 * forgets every registered sink and every byte still queued. Not safe while
	 * another context prints.
	 */
	void console_init();

	/**
	 * @brief Add a sink; it receives all output from now on.
	 *
	 * Normally called by a driver's init function (for example
	 * console_uart_init()), not by kmain() directly. The struct is copied, so it
	 * may live on the caller's stack. Output already sent to the other sinks is
	 * not replayed, but bytes still in the queue also go to the new sink.
	 *
	 * Waits for any drain in progress, so a drain never sees a half-registered
	 * sink. Not for interrupt handlers (see the file description).
	 *
	 * @param con  Sink description; @c putc must not be NULL, @c getc, @c clear and
	 *             @c flush may be.
	 *
	 * @retval 0 The sink was registered
	 * @retval -ERROR_INVALID_ARG @p con or its @c putc is NULL
	 * @retval -ERROR_NO_SPACE CONSOLE_MAX_SINKS sinks are already registered (checked first, so
	 *                 this is returned even when @p con is invalid)
	 */
	int console_register(const struct console* con);

	/**
	 * @brief Send one byte to every registered sink: console_write() with a
	 *        one-byte buffer.
	 *
	 * With no sinks registered the byte is silently discarded, so it is safe to
	 * call before any sink exists (but not before console_init()).
	 *
	 * @param c  Byte to output, passed through untouched.
	 */
	void console_putc(char c);

	/**
	 * @brief Queue a buffer for every registered sink, then try to drain the queue.
	 *
	 * The whole buffer is queued under one lock, so output from other contexts
	 * can't land inside it. Bytes that don't fit in the queue are silently
	 * dropped. If no other context is draining, this call sends everything
	 * queued to the sinks before it returns, including other contexts' output,
	 * so it can take as long as the slowest sink needs (a framebuffer scroll).
	 * If a drain is in progress (this call interrupted it), it returns at once
	 * and that drain sends the bytes.
	 *
	 * In panic mode (see console_panic_begin()) it sends what is queued, then
	 * writes @p buf straight to the sinks, without the queue or the drain lock.
	 *
	 * kprintf() calls this once per message (in pieces of up to 256 bytes).
	 * Safe from interrupt and exception handlers.
	 *
	 * @param buf  Bytes to output; not required to be NUL-terminated.
	 * @param len  Number of bytes.
	 */
	void console_write(const char* buf, size_t len);

	/**
	 * @brief Take one received byte from the first sink that has one. Never
	 *        blocks.
	 *
	 * Sinks are asked in registration order; those without a @c getc are
	 * skipped. Waiting for input means calling this in a loop.
	 *
	 * Unlike console_putc(), not for interrupt handlers: the drivers' input
	 * buffers have a single consumer, so read from one context only.
	 *
	 * @param[out] c  Where the byte is stored; untouched if there is none.
	 *
	 * @retval true A byte was stored in @p c
	 * @retval false No sink had a byte
	 */
	bool console_getc(char* c);

	/**
	 * @brief Clear every registered sink that has a @c clear.
	 *
	 * Sinks are cleared in registration order; those without a @c clear are
	 * skipped. With no sinks registered this does nothing. Used by the shell's
	 * @c clear command.
	 *
	 * Holds the drain lock throughout: it first sends everything already queued,
	 * so that text isn't drawn after the clear, then clears. Output that other
	 * contexts queue meanwhile is sent after the clear. A sink's @c clear can take
	 * long (the framebuffer sink fills the whole screen).
	 *
	 * Waits for any drain in progress, so not for interrupt handlers (see the file
	 * description).
	 */
	void console_clear();

	/**
	 * @brief Wait until every registered sink that has a @c flush has sent all its
	 *        output.
	 *
	 * Sinks are flushed in registration order; those without a @c flush are
	 * skipped. With no sinks registered this does nothing. Call it before anything
	 * that would cut the output short: kernel_shutdown() calls it before resetting
	 * the board, so its last message isn't lost.
	 *
	 * Sends everything still queued first, holding the drain lock, then waits for
	 * the sinks. Works with CPU IRQs masked. It busy-waits as long as the slowest
	 * sink needs (the UART sink until its transmit FIFO has drained). Like
	 * console_clear(), it waits for any drain in progress, so not for interrupt
	 * handlers, except in panic mode, where it skips the drain lock.
	 */
	void console_flush();

	/**
	 * @brief Switch the console to panic mode, for good.
	 *
	 * From now on console_write(), console_putc() and console_flush() ignore the
	 * drain lock: they send what is queued, and console_write() then writes
	 * straight to the sinks. That way a panic that interrupted a drain (for
	 * example a fault inside a sink) still prints; the interrupted drain never
	 * resumes, because the panic doesn't return. If it interrupted a sink in the
	 * middle of a byte, that sink's state may be half-updated, so the first
	 * output can be garbled.
	 *
	 * Called by panic() and exception_panic() right after they mask IRQs, before
	 * they print anything. There is no way back to normal mode. Call it with IRQs
	 * masked, so that no interrupt handler prints at the same time.
	 *
	 * Also the nesting guard for both panic paths: the flag is set with one atomic
	 * exchange, so only the first call returns false. A caller that gets true is
	 * inside a panic that faulted or panicked again while printing (for example
	 * from inside a sink), and should halt without printing.
	 *
	 * @retval false This call started panic mode; the caller prints its report
	 * @retval true A panic was already in progress; the caller should halt
	 */
	bool console_panic_begin();

#ifdef __cplusplus
}
#endif
