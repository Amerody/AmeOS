# 0007: Buffered console output {#decision_0007-buffered-console}

- Date: 2026-11-25
- Status: accepted

## Context
`console_putc()` sends every byte straight to the sinks. The framebuffer sink
does unprotected read-modify-writes of its cursor and scrolls with a long
`memmove()`, so output from an interrupt handler that lands in the middle of
normal-context output can scroll twice, overwrite characters or corrupt the
scrolled image. No handler prints today, so the bug is latent.

The current fix is a stopgap: `console_putc()` and `console_clear()` mask IRQs
while the sinks run. That is correct on a single core, but it keeps IRQs off
for a whole fb scroll (so received UART bytes can be lost) and does nothing
for SMP.

## Decision
Queue the output and let one context at a time drain it to the sinks
("print if you can", like Linux `printk`):
- `console_write()` only enqueues into a static `ringbuf`, then tries to drain.
  `console_putc()` is `console_write()` with a one-byte buffer.
  Every context is a producer and `ringbuf.h` allows only one, so the put is
  done under a queue lock taken with `spin_lock_irqsave()`.
- When the queue is full, new bytes are silently dropped. This might change later.
- The drain takes a drain lock with a new `spin_trylock()`. If the lock is
  taken it returns, because the current drainer picks up the new bytes.
  Otherwise it sends every queued byte to the sinks with IRQs enabled.
- After releasing the drain lock, the drainer checks the queue again and
  drains once more if it isn't empty, so a byte queued just before the release
  isn't left behind.
- `console_register()` takes the drain lock while it adds the sink, so a drain
  never sees a half-registered sink.
- `console_clear()` takes the drain lock, drains, then clears, so queued text
  isn't drawn after the clear and an IRQ can't draw in the middle of it.
- `console_flush()` drains before flushing the sinks, so `kernel_shutdown()`'s
  last message isn't lost at reset.
- Panic mode: `panic()` and `exception_panic()` mask IRQs and switch the
  console to a mode that drains and writes to the sinks directly, ignoring the
  drain lock, so a panic during a drain still prints.
- `console_panic_begin()` is also the nesting guard for both panic paths: it
  sets the panic flag with one atomic exchange and returns whether a panic was
  already in progress. If so, the output itself panicked or faulted (for
  example inside a sink), and the caller halts without printing.
- `kvprintf()` formats into a buffer on the stack and `console_write()` queues
  it in one go, so output from different contexts only interleaves between
  messages, not in the middle of a line.

## Alternatives considered and why not
**Mask IRQs around the sinks in `console_putc()`** (the current stopgap)
- IRQs stay off for a whole fb scroll.
- Doesn't help with SMP.

**Mask IRQs inside each sink** (like `uart_mini_putc()`)
- Every sink has to remember to do it.
- The masking is scattered over the drivers instead of in one place.

**Deferred drain**: my first idea, where `console_putc()` only enqueues and
`kmain`'s loop calls a `console_update()`
- Output only appears once control gets back to the loop.
- If the kernel hangs, the output that explains why is never printed.

## Consequences
- An interrupt handler can end up doing the drain, scroll included. It's slow
  but safe, because nothing else touches the sinks at the same time.
- Needs `spin_trylock()` in `spinlock.h`.
- Lock order: the drain lock may take the queue lock, never the other way round.
- `console_clear()` and `console_register()` must not be called from an
  interrupt handler.
- Sinks can be registered after boot. Bytes still queued when a sink is
  registered also go to it, so "output written before registration is not
  replayed" only holds for bytes already drained.
- Output is lost without a trace when the queue overflows.
- A panic that interrupts a drain may produce garbled output, because a sink's
  state can be half-updated.
- On SMP the queue lock and drain lock become real cross-CPU locks; the design
  doesn't change.
