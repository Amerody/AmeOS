// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Amerody

#include "arch/mmu.h"

#include "arch/cache.h"

#include <kernel/error.h>
#include <kernel/kprintf.h>

#include <stddef.h>
#include <stdint.h>

/**
 * @file mmu.c
 * @brief aarch64 implementation of the arch/mmu.h contract: early page tables and MMU enable
 * @ingroup arch
 *
 * Translation regime: EL1&0 stage 1, TTBR0_EL1 only (TTBR1 walks are disabled until the
 * kernel moves to the upper half), 4 KiB granule and a 39-bit virtual address space
 * (T0SZ = 25). With that combination the walk starts at level 1:
 *
 * | Level | VA bits indexed | One entry maps |
 * |-------|-----------------|----------------|
 * | 1     | [38:30]         | 1 GiB          |
 * | 2     | [29:21]         | 2 MiB          |
 * | 3     | [20:12]         | 4 KiB          |
 *
 * Every table is 512 eight-byte entries (4 KiB) and comes from a static pool in .bss,
 * which boot.S zeroes (a zero entry is invalid).
 *
 * References (ARM ARM, DDI 0487, "The AArch64 Virtual Memory System Architecture"
 * chapter: D5 in older revisions, D8 in recent ones):
 *  - translation granule and starting level: "Translation table walks" / "Selection
 *    between TTBR0 and TTBR1" and the tables of levels per granule and T0SZ;
 *  - descriptor bits: "Translation table descriptor formats" and "Memory region
 *    attributes" (AttrIndx, SH, AF, AP, PXN, UXN);
 *  - MAIR_EL1, TCR_EL1, TTBR0_EL1, SCTLR_EL1 and ID_AA64MMFR0_EL1 in "AArch64 System
 *    Register Descriptions";
 *  - the enable sequence: TLB maintenance ("TLBI VMALLE1") and the synchronization
 *    requirements for system register writes (DSB, ISB).
 */

// ---- Geometry ---------------------------------------------------------------------------

#define PAGE_SHIFT              12u                  ///< log2 of the 4 KiB granule
#define PAGE_SIZE               (1ull << PAGE_SHIFT) ///< Translation granule: 4 KiB
#define ENTRIES_PER_TABLE       512u                 ///< Entries in one 4 KiB table
#define VA_BITS                 39u                  ///< Size of the virtual address space, in bits
#define VA_LIMIT                (1ull << VA_BITS)    ///< One past the largest virtual address
#define PA_LIMIT                (1ull << 48)         ///< One past the largest output address the descriptors can hold
#define FIRST_LEVEL             1u                   ///< Level the walk starts at (4 KiB granule, 39-bit VA)
#define LAST_LEVEL              3u                   ///< Level of the page descriptors

/// @brief Number of 4 KiB tables in the static pool (the L1 table is the first one)
#define TABLE_POOL_COUNT        8u

/**
 * @brief log2 of the size one entry maps at @p level (30, 21 or 12)
 * @param level Translation level, #FIRST_LEVEL to #LAST_LEVEL
 */
#define LEVEL_SHIFT(level)      (PAGE_SHIFT + 9u * (LAST_LEVEL - (level)))

// ---- Descriptor fields (VMSAv8-64, 4 KiB granule) -----------------------------------------

#define DESC_VALID              (1ull << 0)             ///< Bit 0: the entry is valid
#define DESC_TYPE_MASK          3ull                    ///< Bits [1:0]: valid bit and descriptor type
#define DESC_TYPE_BLOCK         1ull                    ///< Level 1-2: block descriptor (maps 1 GiB / 2 MiB)
#define DESC_TYPE_TABLE         3ull                    ///< Level 1-2: points to the next-level table
#define DESC_TYPE_PAGE          3ull                    ///< Level 3: page descriptor (same encoding as a table)
#define DESC_ATTR_IDX(idx)      ((uint64_t) (idx) << 2) ///< Bits [4:2] AttrIndx: which MAIR_EL1 attribute byte applies
#define DESC_ATTR_IDX_MASK      (7ull << 2)             ///< Mask of AttrIndx
#define DESC_AP_EL1_RW          (0ull << 6)             ///< Bits [7:6] AP = 00: read/write at EL1, no access at EL0
#define DESC_SH_INNER           (3ull << 8)             ///< Bits [9:8] SH = 11: Inner Shareable
#define DESC_AF                 (1ull << 10)            ///< Bit 10: Access Flag. 0 faults on first access (no hardware AF on Armv8.0)
#define DESC_PXN                (1ull << 53)            ///< Bit 53: never executable at EL1
#define DESC_UXN                (1ull << 54)            ///< Bit 54: never executable at EL0
#define DESC_ADDR_MASK          0x0000FFFFFFFFF000ull   ///< Bits [47:12]: output address / next-level table address

// ---- MAIR_EL1 -----------------------------------------------------------------------------

#define MAIR_IDX_DEVICE         0u ///< Attribute index for #MMU_MEM_TYPE_DEVICE
#define MAIR_IDX_NORMAL         1u ///< Attribute index for #MMU_MEM_TYPE_NORMAL
#define MAIR_IDX_NORMAL_NC      2u ///< Attribute index for #MMU_MEM_TYPE_NORMAL_NC

/// @brief MAIR attribute 0b0000_0000: Device-nGnRnE (the type every data access has while the MMU is off)
#define MAIR_ATTR_DEVICE_NGNRNE 0x00ull
/// @brief MAIR attribute 0b1111_1111: Normal, outer and inner write-back non-transient, read and write allocate
#define MAIR_ATTR_NORMAL_WB     0xFFull
/// @brief MAIR attribute 0b0100_0100: Normal, outer and inner non-cacheable
#define MAIR_ATTR_NORMAL_NC     0x44ull

/// @brief MAIR_EL1 value: one attribute byte per index, byte n at bits [8n+7:8n]
#define MAIR_VALUE \
	((MAIR_ATTR_DEVICE_NGNRNE << (8 * MAIR_IDX_DEVICE)) | (MAIR_ATTR_NORMAL_WB << (8 * MAIR_IDX_NORMAL)) | (MAIR_ATTR_NORMAL_NC << (8 * MAIR_IDX_NORMAL_NC)))

// ---- TCR_EL1 ------------------------------------------------------------------------------

#define TCR_T0SZ(bits)          ((uint64_t) (64u - (bits)))       ///< Bits [5:0]: TTBR0 region is 2^(64 - T0SZ) bytes
#define TCR_IRGN0_WBWA          (1ull << 8)                       ///< Bits [9:8]: table walks inner write-back, read/write allocate
#define TCR_ORGN0_WBWA          (1ull << 10)                      ///< Bits [11:10]: table walks outer write-back, read/write allocate
#define TCR_SH0_INNER           (3ull << 12)                      ///< Bits [13:12]: table walks Inner Shareable
#define TCR_TG0_4K              (0ull << 14)                      ///< Bits [15:14]: TTBR0 granule 4 KiB
#define TCR_T1SZ(bits)          ((uint64_t) (64u - (bits)) << 16) ///< Bits [21:16]: TTBR1 region size (unused while EPD1 = 1)
#define TCR_EPD1                (1ull << 23)                      ///< Bit 23: no table walks through TTBR1 (upper-half addresses fault)
#define TCR_TG1_4K              (2ull << 30)                      ///< Bits [31:30]: TTBR1 granule 4 KiB (encoding differs from TG0)
#define TCR_IPS_SHIFT           32u                               ///< Bits [34:32]: intermediate physical address size

/// @brief ID_AA64MMFR0_EL1.PARange, bits [3:0]: physical address size the CPU supports
#define ID_AA64MMFR0_PARANGE(v) ((v) & 0xFull)
/// @brief Largest PARange/IPS encoding usable with the 48-bit descriptor format (0b0101 = 48 bits)
#define PARANGE_48_BITS         5ull

// ---- SCTLR_EL1 ----------------------------------------------------------------------------

#define SCTLR_M                 (1ull << 0)  ///< Bit 0: stage 1 address translation enabled
#define SCTLR_C                 (1ull << 2)  ///< Bit 2: data accesses to Normal memory cacheable
#define SCTLR_I                 (1ull << 12) ///< Bit 12: instruction fetches cacheable
#define SCTLR_WXN               (1ull << 19) ///< Bit 19: writable memory is never executable (kept off: the early map is RW+X)

// ---- State --------------------------------------------------------------------------------

/// @brief Static pool of translation tables; entry 0 is the level 1 table (TTBR0_EL1)
alignas(4096) static uint64_t s_tables[TABLE_POOL_COUNT][ENTRIES_PER_TABLE];
/// @brief Number of tables of #s_tables in use (0 until the first arch_mmu_map())
static size_t s_tables_used;
/// @brief Set by arch_mmu_enable(); arch_mmu_map() refuses to change live tables
static bool s_is_enabled;

/// @brief First byte of the kernel image (linker script)
extern char __kernel_start[];
/// @brief One past the last byte the kernel owns: image, .bss (with these tables) and boot stack
extern char __kernel_end[];

// ---- System register accessors ------------------------------------------------------------

/**
 * @brief Reads ID_AA64MMFR0_EL1 (memory model features: PARange, granules supported)
 * @return Contents of ID_AA64MMFR0_EL1.
 */
static inline uint64_t read_id_aa64mmfr0_el1()
{
	uint64_t v;
	__asm__ volatile("mrs %0, id_aa64mmfr0_el1" : "=r"(v));
	return v;
}

/**
 * @brief Reads SCTLR_EL1 (system control: MMU, caches, alignment checks)
 * @return Contents of SCTLR_EL1.
 */
static inline uint64_t read_sctlr_el1()
{
	uint64_t v;
	__asm__ volatile("mrs %0, sctlr_el1" : "=r"(v));
	return v;
}

/**
 * @brief Writes SCTLR_EL1, then an isb so every following instruction sees the new value
 * @param v New value
 */
static inline void write_sctlr_el1(uint64_t v)
{
	__asm__ volatile("msr sctlr_el1, %0\n\tisb" ::"r"(v) : "memory");
}

/**
 * @brief Writes MAIR_EL1 (memory attribute bytes the descriptors' AttrIndx selects)
 * @param v New value
 */
static inline void write_mair_el1(uint64_t v)
{
	__asm__ volatile("msr mair_el1, %0" ::"r"(v) : "memory");
}

/**
 * @brief Writes TCR_EL1 (translation control: region sizes, granules, walk cacheability)
 * @param v New value
 */
static inline void write_tcr_el1(uint64_t v)
{
	__asm__ volatile("msr tcr_el1, %0" ::"r"(v) : "memory");
}

/**
 * @brief Writes TTBR0_EL1 (physical address of the level 1 table for the lower half; ASID 0)
 * @param v New value
 */
static inline void write_ttbr0_el1(uint64_t v)
{
	__asm__ volatile("msr ttbr0_el1, %0" ::"r"(v) : "memory");
}

// ---- Tables -------------------------------------------------------------------------------

/**
 * @brief Prepares the table pool on the first call: takes the level 1 table.
 *
 * Also discards any cache line the pool's addresses might still have from before the
 * kernel ran. The tables are written while the caches are off (straight to memory), and
 * the walker later reads them through the cache: a stale line from the firmware would
 * hide the new entries, or be written back over them when evicted.
 */
static void tables_prepare()
{
	if (s_tables_used != 0)
		return;
	arch_dcache_invalidate_range(s_tables, sizeof s_tables);
	s_tables_used = 1;
}

/**
 * @brief Takes a zeroed table from the pool.
 * @return The table, or NULL if the pool is exhausted.
 */
static uint64_t* table_alloc()
{
	if (s_tables_used >= TABLE_POOL_COUNT)
		return NULL;
	return s_tables[s_tables_used++];
}

/**
 * @brief Upper and lower attribute bits of a block or page descriptor for @p type.
 *
 * Every mapping is read/write at EL1 only, never executable at EL0, global (nG = 0) and
 * has the Access Flag set. Device and non-cacheable memory are never executable at EL1
 * either, so the CPU never fetches instructions (speculatively or not) from them.
 *
 * @param type  Memory type
 * @param attrs The attribute bits, without the descriptor type or output address
 * @return false if @p type is unknown.
 */
static bool type_attrs(enum mmu_mem_type type, uint64_t* attrs)
{
	const uint64_t common = DESC_AF | DESC_AP_EL1_RW | DESC_UXN;
	switch (type)
	{
	case MMU_MEM_TYPE_NORMAL:
		*attrs = common | DESC_ATTR_IDX(MAIR_IDX_NORMAL) | DESC_SH_INNER;
		return true;
	case MMU_MEM_TYPE_NORMAL_NC:
		*attrs = common | DESC_ATTR_IDX(MAIR_IDX_NORMAL_NC) | DESC_SH_INNER | DESC_PXN;
		return true;
	case MMU_MEM_TYPE_DEVICE:
		// SH doesn't apply: Device memory is always treated as Outer Shareable
		*attrs = common | DESC_ATTR_IDX(MAIR_IDX_DEVICE) | DESC_PXN;
		return true;
	}
	return false;
}

/**
 * @brief Memory type of a block or page descriptor, from its AttrIndx.
 * @param desc A valid block or page descriptor
 * @return Its type; #MMU_MEM_TYPE_DEVICE for an index this file never writes.
 */
static enum mmu_mem_type desc_type(uint64_t desc)
{
	switch ((desc & DESC_ATTR_IDX_MASK) >> 2)
	{
	case MAIR_IDX_NORMAL:
		return MMU_MEM_TYPE_NORMAL;
	case MAIR_IDX_NORMAL_NC:
		return MMU_MEM_TYPE_NORMAL_NC;
	default:
		return MMU_MEM_TYPE_DEVICE;
	}
}

/**
 * @brief Maps the start of [@p va, @p va + @p size) with the largest entry that fits.
 *
 * Walks down from level 1. At each level an entry is used directly as a block (or page,
 * at level 3) when @p va and @p pa are aligned to the size it maps and @p size covers it;
 * otherwise the walk goes through the next-level table, taken from the pool if the entry
 * is still empty.
 *
 * @param va     Virtual address, page-aligned
 * @param pa     Physical address, page-aligned
 * @param size   Bytes left to map, at least one page
 * @param attrs  Attribute bits from type_attrs()
 * @param mapped Bytes the new entry maps (1 GiB, 2 MiB or 4 KiB)
 *
 * @retval SUCCESS         One entry was written
 * @retval -ERROR_BUSY     The address is already mapped (by a block, or a page entry)
 * @retval -ERROR_NO_SPACE A table was needed and the pool is empty
 */
static int map_one(uint64_t va, uint64_t pa, uint64_t size, uint64_t attrs, uint64_t* mapped)
{
	uint64_t* table = s_tables[0];
	for (unsigned level = FIRST_LEVEL; level <= LAST_LEVEL; level++)
	{
		const unsigned shift = LEVEL_SHIFT(level);
		const uint64_t span  = 1ull << shift;
		uint64_t*      entry = &table[(va >> shift) & (ENTRIES_PER_TABLE - 1)];

		bool fits = ((va | pa) & (span - 1)) == 0 && size >= span;
		if (fits)
		{
			if (*entry & DESC_VALID)
				return -ERROR_BUSY;
			*entry  = (pa & DESC_ADDR_MASK) | attrs | (level == LAST_LEVEL ? DESC_TYPE_PAGE : DESC_TYPE_BLOCK);
			*mapped = span;
			return SUCCESS;
		}

		// Doesn't fit at this level (only possible above level 3): go one level down
		if (!(*entry & DESC_VALID))
		{
			uint64_t* next = table_alloc();
			if (!next)
				return -ERROR_NO_SPACE;
			*entry = ((uint64_t) (uintptr_t) next & DESC_ADDR_MASK) | DESC_TYPE_TABLE; // identity: VA == PA
		}
		else if ((*entry & DESC_TYPE_MASK) != DESC_TYPE_TABLE)
		{
			return -ERROR_BUSY; // a block already maps this address
		}
		table = (uint64_t*) (uintptr_t) (*entry & DESC_ADDR_MASK);
	}
	return -ERROR_BUSY; // unreachable: level 3 always fits a page-aligned range
}

/**
 * @brief Looks @p va up in the tables, like the hardware walker would.
 * @param va   Virtual address
 * @param type Memory type of the entry that maps it
 * @param pa   Physical address @p va translates to
 * @param span Bytes the entry maps (1 GiB, 2 MiB or 4 KiB); the entry starts at @p va rounded down to it
 * @return false if @p va isn't mapped.
 */
static bool lookup(uint64_t va, enum mmu_mem_type* type, uint64_t* pa, uint64_t* span)
{
	if (s_tables_used == 0 || va >= VA_LIMIT)
		return false;

	const uint64_t* table = s_tables[0];
	for (unsigned level = FIRST_LEVEL; level <= LAST_LEVEL; level++)
	{
		const unsigned shift = LEVEL_SHIFT(level);
		const uint64_t desc  = table[(va >> shift) & (ENTRIES_PER_TABLE - 1)];
		if (!(desc & DESC_VALID))
			return false;

		bool is_leaf = level == LAST_LEVEL || (desc & DESC_TYPE_MASK) == DESC_TYPE_BLOCK;
		if (is_leaf)
		{
			*span = 1ull << shift;
			*type = desc_type(desc);
			*pa   = (desc & DESC_ADDR_MASK & ~(*span - 1)) | (va & (*span - 1));
			return true;
		}
		table = (const uint64_t*) (uintptr_t) (desc & DESC_ADDR_MASK);
	}
	return false;
}

/**
 * @brief Tells whether every page of the kernel image is mapped as Normal memory at its own address.
 * @return false if any page isn't, or is mapped elsewhere or with another type.
 */
static bool is_kernel_identity_mapped()
{
	uint64_t va = (uintptr_t) __kernel_start & ~(PAGE_SIZE - 1);
	while (va < (uintptr_t) __kernel_end)
	{
		enum mmu_mem_type type;
		uint64_t          pa, span;
		if (!lookup(va, &type, &pa, &span) || type != MMU_MEM_TYPE_NORMAL || pa != va)
			return false;
		va = (va & ~(span - 1)) + span; // next entry
	}
	return true;
}

// ---- Public interface ---------------------------------------------------------------------

int arch_mmu_map(uintptr_t va, uint64_t pa, size_t size, enum mmu_mem_type type)
{
	if (s_is_enabled)
		return -ERROR_BUSY;

	uint64_t attrs;
	if (!type_attrs(type, &attrs))
		return -ERROR_INVALID_ARG;
	if (size == 0 || ((va | pa | size) & (PAGE_SIZE - 1)) != 0)
		return -ERROR_INVALID_ARG;
	if (va >= VA_LIMIT || size > VA_LIMIT - va || pa >= PA_LIMIT || size > PA_LIMIT - pa)
		return -ERROR_INVALID_ARG;

	tables_prepare();

	uint64_t done = 0;
	while (done < size)
	{
		uint64_t mapped;
		int      rc = map_one(va + done, pa + done, size - done, attrs, &mapped);
		if (rc != SUCCESS)
			return rc;
		done += mapped;
	}
	return SUCCESS;
}

// The order follows the architecture's requirements for turning stage 1 on:
//  1. the table writes (made with the MMU off, so as Device-nGnRnE straight to memory)
//     must be complete before the walker can read them: dsb;
//  2. MAIR, TCR and TTBR0 must be in effect before translation starts: isb;
//  3. no TLB entry may survive from before (the firmware ran here): tlbi vmalle1;
//  4. no stale instruction may be fetched from the I-cache once it's on: ic iallu;
//  5. SCTLR_EL1.M, C and I in one write, then an isb so the next instruction is
//     fetched through the new translation. The map is an identity map, so the PC
//     stays valid across the switch.
int arch_mmu_enable()
{
	if (s_is_enabled)
		return -ERROR_BUSY;
	if (!is_kernel_identity_mapped())
		return -ERROR_GENERIC;

	uint64_t parange = ID_AA64MMFR0_PARANGE(read_id_aa64mmfr0_el1());
	if (parange > PARANGE_48_BITS)
		parange = PARANGE_48_BITS; // 52-bit addresses need FEAT_LPA's descriptor format

	const uint64_t tcr = TCR_T0SZ(VA_BITS) | TCR_IRGN0_WBWA | TCR_ORGN0_WBWA | TCR_SH0_INNER | TCR_TG0_4K | TCR_T1SZ(VA_BITS) | TCR_EPD1 | TCR_TG1_4K | (parange << TCR_IPS_SHIFT);

	__asm__ volatile("dsb ish" ::: "memory"); // 1.

	write_mair_el1(MAIR_VALUE); // 2.
	write_tcr_el1(tcr);
	write_ttbr0_el1((uint64_t) (uintptr_t) s_tables[0]);
	__asm__ volatile("isb" ::: "memory");

	__asm__ volatile("tlbi vmalle1\n\t" // 3.
	                 "dsb ish\n\t"
	                 "isb" ::
	                     : "memory");

	__asm__ volatile("ic iallu\n\t" // 4.
	                 "dsb ish\n\t"
	                 "isb" ::
	                     : "memory");

	uint64_t sctlr = read_sctlr_el1(); // 5.
	sctlr |= SCTLR_M | SCTLR_C | SCTLR_I;
	sctlr &= ~SCTLR_WXN;
	write_sctlr_el1(sctlr);

	s_is_enabled = true;
	return SUCCESS;
}

bool arch_mmu_is_enabled()
{
	return s_is_enabled;
}

// ---- Dump ---------------------------------------------------------------------------------

/// @brief A run of consecutive, physically contiguous entries with the same type and size, for arch_mmu_dump()
struct dump_run
{
	bool              is_open;  ///< The run holds at least one entry
	uint64_t          va_start; ///< First virtual address
	uint64_t          va_end;   ///< One past the last virtual address
	uint64_t          pa_start; ///< Physical address of @c va_start
	uint64_t          span;     ///< Size of each entry in the run
	enum mmu_mem_type type;     ///< Memory type of every entry
};

/**
 * @brief Prints @p run (if it holds anything) and empties it.
 * @param run Run to print
 */
static void dump_flush(struct dump_run* run)
{
	if (!run->is_open)
		return;

	static const char* const type_names[] = {
		[MMU_MEM_TYPE_NORMAL]    = "normal",
		[MMU_MEM_TYPE_NORMAL_NC] = "normal-nc",
		[MMU_MEM_TYPE_DEVICE]    = "device",
	};
	const char* size_name = run->span == (1ull << 30) ? "1G" : run->span == (1ull << 21) ? "2M"
	                                                                                     : "4K";

	kprintf("  %lx-%lx -> %lx  %s, %lu x %s\n", run->va_start, run->va_end - 1, run->pa_start, type_names[run->type], (run->va_end - run->va_start) / run->span, size_name);
	run->is_open = false;
}

/**
 * @brief Adds one block or page entry to @p run, printing the run first if the entry doesn't continue it.
 * @param run  Current run
 * @param va   First virtual address the entry maps
 * @param desc The block or page descriptor
 * @param span Bytes the entry maps
 */
static void dump_add(struct dump_run* run, uint64_t va, uint64_t desc, uint64_t span)
{
	const uint64_t          pa   = desc & DESC_ADDR_MASK & ~(span - 1);
	const enum mmu_mem_type type = desc_type(desc);

	bool continues = run->is_open && run->va_end == va && run->span == span && run->type == type && run->pa_start + (run->va_end - run->va_start) == pa;
	if (!continues)
	{
		dump_flush(run);
		*run = (struct dump_run){ true, va, va, pa, span, type };
	}
	run->va_end = va + span;
}

/**
 * @brief Walks @p table and everything below it, adding each block and page to @p run.
 * @param table   Table to walk
 * @param level   Its level
 * @param va_base First virtual address the table covers
 * @param run     Current run
 */
static void dump_table(const uint64_t* table, unsigned level, uint64_t va_base, struct dump_run* run)
{
	const unsigned shift = LEVEL_SHIFT(level);
	for (unsigned i = 0; i < ENTRIES_PER_TABLE; i++)
	{
		const uint64_t desc = table[i];
		const uint64_t va   = va_base + ((uint64_t) i << shift);
		if (!(desc & DESC_VALID))
			continue;

		if (level == LAST_LEVEL || (desc & DESC_TYPE_MASK) == DESC_TYPE_BLOCK)
			dump_add(run, va, desc, 1ull << shift);
		else
			dump_table((const uint64_t*) (uintptr_t) (desc & DESC_ADDR_MASK), level + 1, va, run);
	}
}

void arch_mmu_dump()
{
	kprintf("MMU %s, %lu of %u tables used\n", s_is_enabled ? "on" : "off", s_tables_used, TABLE_POOL_COUNT);
	if (s_tables_used == 0)
		return;

	struct dump_run run = { 0 };
	dump_table(s_tables[0], FIRST_LEVEL, 0, &run);
	dump_flush(&run);
}

/*
 * Notes from the Cortex-A72 TRM, "Memory Management Unit" chapter:
 *
 * The Cortex-A72 processor implements a 2-level TLB structure.
 *
 * The TLBs, at either the L1 or the L2 level, do not require to be flushed on a context or virtual machine switch.
 * The MMU does not support the locking of TLB entries at either Level 1 or Level 2.
 *
 * The L1 instruction TLB is a 48-entry fully-associative structure. This TLB caches entries of three different page sizes, natively 4KB, 64KB, and 1MB,
 * of VA to PA mappings. If the page tables map the memory region to a larger granularity than 1MB, it only allocates one mapping for the particular 1MB
 * region to which the current access corresponds.
 * A hit in the instruction TLB provides a single CLK cycle access to the translation, and returns the PA to the instruction cache for comparison.
 * It also checks the access permissions to signal a Prefetch Abort.
 *
 * The L1 data TLB is a 32-entry fully-associative TLB that is used for data loads and stores. This TLB caches entries of three different page sizes,
 * natively 4KB, 64KB, and 1MB, of VA to PA mappings.
 * A hit in the data TLB provides a single CLK cycle access to the translation, and returns the PA to the data cache for comparison.
 * It also checks the access permissions to signal a Data Abort.
 *
 * Misses from the L1 instruction and data TLBs are handled by a unified L2 TLB. This is a 1024-entry 4-way set-associative structure.
 * The L2 TLB supports the page sizes of 4K, 64K, 1MB and 16MB. It also supports page sizes of 2MB and 1GB for the long descriptor format
 * translation in AArch32 state and in AArch64 state when using the 4KB translation granule. In addition, the L2 TLB supports the 512MB page map
 * size defined for the AArch64 translations that use a 64KB translation granule.
 * Accesses to the L2 TLB take a variable number of cycles, based on the competing requests from each of the L1 TLBs, TLB maintenance operations
 * in flight, and the different page size mappings in use.
 *
 * The memory region attributes specified in the TLB entry determine if the access is:
 *
 *     Secure or Non-secure.
 *     Inner, Outer or not Cacheable.
 *     Normal Memory or Device type, Strongly-ordered or Device type when using the Short Descriptor Format in AArch32.
 *
 *     One of the four different device memory types defined for ARMv8:
 *     Device-nGnRnE	Device non-Gathering, non-Reordering, No Early Write Acknowledgment.
 *     Device-nGnRE	Device non-Gathering, non-Reordering, Early Write Acknowledgment.
 *     Device-nGRE	    Device non-Gathering, Reordering, Early Write Acknowledgment.
 *     Device-GRE	    Device Gathering, Reordering, Early Write Acknowledgment.
 */
