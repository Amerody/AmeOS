# 0007: Project purpose: a console-style OS for game ROMs {#decision_0007-project-purpose}

- Date: 2026-12-12
- Status: accepted

## Context
AmeOS started as "a kernel, eventually a multitasking OS with a graphical UI",
with learning OS internals as the main goal. That gave no concrete end point to
decide priorities against. The roadmap needs a product to aim for, while still
being a learning project and a resource for others.

## Decision
- AmeOS becomes a console-style OS for playing game ROMs, like the Nintendo
  DS/3DS: a graphical home menu lists the games, the player picks one, it runs,
  and a home button brings back the menu at any time with the game paused.
- ROMs come in through the platform's own storage. On the Pi 4: a FAT32 microSD card.
- Emulators are **existing libretro cores**, ported to AmeOS, occasionally my own.
- Cores are separate programs loaded from the SD card, never compiled into the kernel.
  A package with metadata (and an icon) tells the home menu what each one is.
- Systems, in order: GB/GBC and other 8/16-bit systems, GBA, PS1. PS2 is out of
  scope: too heavy for the Pi 4.
- The UART shell stays as the debug console.

## Alternatives considered and why not
**Keep the general-purpose OS goal**
- No concrete end point to decide priorities against.

**Write my own emulators**
- Writing emulators is a different kind of project, out of the scope of this one.
- Using libretro cores keeps it from getting overcomplicated.

**Build the cores into the kernel image**
- It doesn't make sense to compile emulators with the kernel.
- It would break compatibility with how the cores are built and shipped.

## Consequences
- The roadmap is reordered around what running a core needs: caches on with the
  MMU, SD card + FAT32, EL0 processes and an ELF loader, a userland libc and C++
  runtime, input, audio, frame pacing. Storage and USB input were needed sooner
  or later anyway.
- The kernel stays freestanding; libc exists only in userland.
- A compatibility layer between libretro cores and AmeOS has to be designed
  (its own decision record).
- Third-party code enters the picture: every core's license has to be checked
  against how it's built and shipped alongside AmeOS (GPLv3).
- Emulation speed can only be judged on a real Pi 4, not in QEMU.
- A V3D GPU driver becomes a possible far-future step (hardware-rendered cores).
