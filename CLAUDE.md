# CLAUDE.md

A from-scratch OS for the Raspberry Pi 4, developed and tested in QEMU. The main goal is **learning OS internals at a deep level**, and the project is also meant as a learning resource for others.

**Purpose** (decision `0008`): a console-style OS for playing game ROMs. A graphical home menu lists the games on the platform's storage (on the Pi 4, a FAT32 microSD card). The player picks one, it runs in an emulator, and a home button brings back the menu with the game paused, like the 3DS.
- Emulators are **existing libretro cores**, ported to AmeOS and loaded from the SD card as separate programs. They are never built into the kernel. Writing emulators is a different project and out of scope here.
- Systems, in order: GB/GBC (and other 8/16-bit systems), GBA, PS1. PS2 is out of scope: too heavy for the Pi 4.
- The UART shell stays as the debug console. The home menu is what a player sees.

## How to help me (read this first)

- **Explain and review. Don't write whole drivers or subsystems unless I explicitly ask.** I want to write the code myself. Prefer explaining the concept, pointing out bugs, reviewing my diffs and suggesting what to look at next. Small snippets that illustrate a point are fine. This covers everything that is AmeOS: kernel, drivers, the userland runtime, the libretro frontend and the home menu. Third-party emulator cores aren't AmeOS code.
- **Point me to the relevant documentation section** when hardware or architecture details matter: the BCM2711 ARM Peripherals PDF (section/table and register name), the Arm Architecture Reference Manual for A-profile (ARM ARM; section and register/instruction name), or the GIC-400 / GICv2 spec. Cite where to look instead of just giving me the magic values.
- If you're not sure about a register, offset, bit field or QEMU behaviour, say so. Don't guess.
- When I ask "where should this go?", answer using the layout rules below and the design stance. Don't invent new top-level folders without discussing it.
- When you review, check for: missing `volatile` / barriers on MMIO, wrong register offsets, alignment, exception-level assumptions, and code that bypasses the HAL from kernel core.

## Target

- Hardware: Raspberry Pi 4 (BCM2711, Cortex-A72, AArch64). I don't own a Pi yet so QEMU is the main target for now. QEMU's timing says nothing about real emulation speed: performance has to be judged on a real Pi.
- Emulator: QEMU `raspi4b` machine (not `virt`).
- Boot: started from the OSDev wiki Pi 4 `boot.s`. The kernel runs Non-secure at **EL1** and relies on the armstub for GIC interrupt group setup.
- The kernel reads the RAM map (decision `0005`) and the peripheral base (decision `0006`) from the DTB. Other DTB parsing is added when a driver needs it.

## Toolchain

- Development is mainly on **Windows**, sometimes on a Linux laptop. Commands should work on both, or give both variants.
- Compiler: **clang from my LLVM install**, cross-compiling for AArch64 bare metal. Not GCC, not MSVC.
- Build: CMake with `CMakePresets.json`. Main configure/build preset: `rpi4-debug`. To avoid building documentation pass `KERNEL_BUILD_DOCS OFF`
- Editor: VS Code with CMake presets and clangd.
- Debugging: `aarch64-none-elf-gdb` attached to QEMU started with `-s -S`, set up in `.vscode/launch.json` and `tasks.json`.
- Docs: Doxygen, generated from CMake and enabled by default. Everything gets documentation, even if it's internal.

## Build and run

Shell on Windows is Git Bash. Build and test with `tools/run.sh` (headless, 10 s timeout,
UART output on stdout). Use `-t N` for longer runs. Never run the `debug` mode: it waits for GDB.
`kernel.elf` is for GDB/symbols; QEMU boots `kernel8.img`.

## Build system rules

- **Explicit source lists, no globbing.** When adding a `.c`/`.S` file, add it to the right list in `CMakeLists.txt`.
- One CMake OBJECT library per category (`kernel_core`, `platform`, `aarch64`, ...), all linked into `kernel.elf`.

## Layout and architecture

HAL-based design, so it can be ported later (other ARM boards, maybe x86_64). Modeled on a university project where `drv_leds` sits on `hal_gpio`, with one implementation per board.

- `include/hal/`: hardware abstraction interfaces (`hal_irq`, `hal_timer`, `hal_fb`, UART, ...).
- `include/arch/aarch64/`, `src/arch/aarch64/`: CPU-architecture code (exception vectors, IRQ enable/disable, generic timer).
- `include/platform/rpi4/`, `src/platform/rpi4/`: board/SoC-specific code (MMIO base and accessors, GPIO, AUX/mini UART, GIC-400, mailbox, framebuffer).
- `src/drivers/`: drivers built on the HAL.
- `include/kernel/`, `src/kernel/`: kernel core (`kmain`, `kprintf`, console).
- Userland (home menu, libretro frontend, libc glue, program startup code) will need its own top-level folder. Not decided yet: discuss before creating it. Where ported cores are built (in this repo or outside it) isn't decided either.

Rules and design stance:
- **Kernel core goes through the drivers / kernel libs (e.g. `kprintf`)**, not straight to platform registers.
- **No modules that only wrap the HAL or arch code** (no `ktimer`/`kinterrupts` that just forward calls). A module needs to add real logic.
- `hal_irq` is a layer on top of the existing GIC-400 driver (handler table + dispatch), not a rewrite of it.
- Console: `kmain` calls `console_init()` (declared in `include/kernel/console.h`), then registers the sinks it wants (`console_uart_init`, later `console_fb_init`). `kprintf` uses `console_write()`. `struct console` has no ctx pointer.
- `platform_init()` currently only does interrupt bring-up (GIC).
- Header placement is still being made consistent. If you see a header in the wrong place, point it out, don't silently move it.
- Windows reserves the file name `aux`, which is why the header is `auxiliary.h`. Never name a file `aux.*`, `con.*`, `nul.*`, `prn.*`, `com1.*` and so on.

## Code conventions
- Style guide: `docs/internal/style.md`
- Language: C23 for now; moving to C++ later where it fits naturally. Small parts in C or assembly are fine.
- Pointer style: star attached to the type: `const char* path`. Unless it's a function: `void (*callback)(...)`.
- Freestanding kernel: no libc in the kernel. String/memory functions (`strlen`, `memcpy`, `memset`, `memmove`, `memcmp`, ...) are our own. Userland programs (home menu, ported cores) will link against a libc; which one isn't decided yet.

## Status and roadmap

<!-- Keep this section short and update it as things change -->
Done:
- Mini UART output with my own init (ALT5 pin setup, AUX enable, 8-bit mode, FIFO clear)
- GIC-400 driver, exception handlers (C handlers take `struct trap_frame*`), virtual timer (`cntv`) tick IRQ
- Framebuffer via the mailbox with `hal_fb` (`hal_fb_init`, `hal_fb_set_pixel`, `hal_fb_fill_rect`, `hal_fb_draw_line`, pixel coordinates)
- TTY: font, terminal abstraction (cursor cell vs pixel position), console changes
- Own string/memory functions
- Basic shell: UART RX via interrupt on the mini UART
- MMU on with data/instruction caches, using an early static identity map of RAM and peripherals
- Physical page allocator (`pmm`, bitmap, decision `0009`) and the `pmm` shell command

In progress / next (in order):
1. Memory: kernel heap (`kmalloc`) on top of the page allocator.
2. Storage: SD card driver (EMMC2, SDHCI-compatible), FAT32 (read-only first), shell commands to browse it.
3. Processes: single-core scheduler, EL0 with per-process address spaces and syscalls (FP/SIMD registers saved on context switch), loading static ELF programs from the SD card. Pausing a game is suspending its process.
4. Userland runtime and C++ support: program startup code, syscall wrappers, a libc, C++ runtime. First EL0 programs.
5. Video and input for programs: double-buffered framebuffer, 60 Hz frame pacing, framebuffer access from EL0, input events (UART keys in QEMU first).
6. First game: libretro frontend running a GB core from the SD card, then a minimal home menu and the home button. Get a real Pi 4 around here.
7. Audio: PWM (headphone jack) fed by DMA, behind a HAL interface.
8. More systems: GBA, then PS1 (dynarec: memory that is both written and executed, plus cache maintenance).
9. Multicore (emulator, audio and UI on separate cores), save states.
10. USB (PCIe, xHCI, HID) for real controllers. GPIO buttons are a simpler stopgap.

Much later, maybe: V3D GPU driver (hardware-rendered cores, fast scaling), custom filesystem.

## References

- BCM2711 ARM Peripherals: `docs/bcm2711-peripherals.pdf`
- Arm Architecture Reference Manual (A-profile)
- ARM GIC-400 TRM / GICv2 architecture spec
- *Operating Systems: Three Easy Pieces* (OSTEP), for concepts
- Coming up: SD Association's *SD Host Controller Simplified Specification* and *Physical Layer Simplified Specification* (SD driver), Microsoft's FAT32 specification (`fatgen103`), the libretro API (`libretro.h` and docs.libretro.com)
