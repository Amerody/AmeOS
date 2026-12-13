# 0009: Physical page allocator {#decision_0009-page-allocator}

- Date: 2026-12-12
- Status: accepted

## Context
The kernel needs physical page frames for page tables (the MMU, later one address
space per process), for `kmalloc`'s slabs, for program images and for DMA buffers
(SD card, audio). DMA needs physically contiguous runs, not just single pages.

The input is `memmap_usable_regions()`: the RAM map from the device tree
(decision `0005`) without the kernel image. The MMU is on with an identity map
covering all RAM, so the allocator can read and write any frame.

I want something that works now so I can move on with the project (SD card,
processes, the first game), and replace it if it becomes a limit.

## Decision
- A bitmap allocator in `src/kernel/mm/`. It's kernel core: nothing in it is
  board-specific.
- 4 KiB pages. Two bitmaps, `used` and `head`, with one bit per frame. Together
  they give each frame one of four states:

  | `used` | `head` | State                                 |
  |--------|--------|---------------------------------------|
  | 0      | 0      | free                                  |
  | 1      | 1      | first frame of an allocation          |
  | 1      | 0      | inside an allocation (not the first)  |
  | 0      | 1      | reserved: never handed out nor freed  |

  A frame is free only when both bits are clear, so a scan tests
  `~(used[w] | head[w])` one word at a time.
- Both bitmaps are static arrays in `.bss`, sized for 8 GiB of RAM (the largest
  Pi 4), so no memory has to be carved out for them at boot.
- Init marks every frame reserved (all `head` bits set; `used` is already zero in
  `.bss`), then marks the frames in `memmap_usable_regions()` free. Usable frames
  past 8 GiB are ignored. Holes, the kernel image and the DTB are never marked free,
  so they stay reserved forever. Page 0 is set reserved again afterwards, in case
  the device tree doesn't reserve it.
- API:
  - `pmm_alloc_pages(page_count, align)` scans for `page_count` consecutive free
    frames whose first frame is aligned to `align`, sets their `used` bits, sets
    the `head` bit of the first one and returns its physical address (`paddr_t`).
    It returns 0 when no such run exists (physical page 0 is reserved, so it is
    never a valid result).
  - `align` is in bytes, a power of two of at least 4 KiB (4 KiB means no extra
    alignment). The scan only tries start frames that are multiples of
    `align / 4 KiB`. Callers ask for what they need, e.g. a 2 MiB-aligned run for
    a large mapping or a DMA buffer on a given boundary.
  - `pmm_free_pages(pa)` checks that the frame at `pa` is the first frame of an
    allocation (`used` and `head` set), so a double free, a reserved frame or an
    address inside an allocation is rejected. It clears both bits of that frame,
    then clears `used` on the frames after it while they are inside the allocation
    (`used` set, `head` clear). It stops at a free frame, a reserved frame, the
    first frame of another allocation or the end of the bitmap.
- The interface doesn't expose the bitmap, so it can be replaced by a buddy
  allocator later without changing its callers.
- `paddr_t` becomes an integer (`uint64_t`) in `include/kernel/mm/`, out of
  `lib/memory.h`. `vaddr_t` goes away: a kernel virtual address is a pointer.
  `phys_to_virt()` / `virt_to_phys()` convert between them (a cast while the map
  is an identity map).
- Contract: thread context only, never from interrupt handlers. Pages are not
  zeroed. One spinlock protects the allocator.

## Alternatives considered and why not
**Buddy allocator**
- More work now: per-frame metadata carved out at boot, the aligned split of each
  region at init, splitting and merging.
- The bitmap covers what the project needs today, including contiguous runs.
- It's the planned replacement if allocation speed or fragmentation becomes a problem.

**Simple free-list of single pages**
- Can't hand out contiguous runs, so it would be replaced before the SD driver
  and DMA audio.

**`pmm_free_pages(pa, page_count)`**
- The caller has to remember the size. The `head` bitmap lets the allocator find
  it, and also catches double frees and wrong addresses.

**Reserved frames as `used` without `head`**
- That is the same encoding as the inside of an allocation. Freeing an allocation
  that ends right before a reserved frame (e.g. just below the kernel image, or at
  the end of a region before a hole) would go on clearing the reserved frames, and
  the next allocation would hand out the kernel image or GPU memory.

**A third bitmap marking the last frame of each allocation**
- Also lets free stop at the right frame, but costs 256 KiB more of `.bss`. The
  two bitmaps already have a fourth, unused state, which is enough for reserved.

**Returning pointers**
- Page tables and DMA need the physical address.
- Once the kernel moves to the higher half, physical and virtual addresses
  differ; the conversion stays in one place (`phys_to_virt()`).

Source: *Operating Systems: Three Easy Pieces*, chapter 17 "Free-Space Management"

## Consequences
- Allocation is a linear scan of the bitmap. With 960 MiB of RAM that's at most
  about 3,800 64-bit words in each bitmap (both are read, one OR per word), which
  is fine while allocation stays off hot paths.
- `used` alone no longer means "not available": code that looks at the bitmaps
  must treat a frame as free only when `used` and `head` are both clear.
- Free memory can fragment: nothing groups free frames into larger aligned blocks,
  so a large contiguous run may not be found even with enough free frames.
- The static bitmaps take 512 KiB of `.bss` (2 × 256 KiB) and set the largest
  supported RAM to 8 GiB.
- A later buddy allocator would round `page_count` up to a power of two inside,
  and pick an order large enough for both the count and `align` (a buddy block
  is always aligned to its own size).
- A large `align` makes the scan skip more start frames, so it can fail to find
  a run even when enough aligned free memory exists in smaller pieces.
- No per-frame data yet: reference counts for shared pages will need a
  `struct page` array (or similar) when they come.
- Interrupt handlers can't allocate: their buffers (e.g. audio DMA) are
  allocated beforehand.
- Pages given to a process must be zeroed by the process code, or they leak
  whatever was in them before.
- Once there is a scheduler, taking the lock must also disable preemption.
- With SMP, one lock for the whole allocator may become a bottleneck.
