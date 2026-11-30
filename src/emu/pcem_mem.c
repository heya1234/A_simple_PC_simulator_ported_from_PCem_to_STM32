/* PCem-M4: 内存子系统（PCem V17 mem.c 的裸机精简版）
 *
 * 与 PCem 原版语义一致的部分：
 *   - mem_mapping 链表与 read/write/exec 三张分派表（16KB 粒度）
 *   - TLB（readlookup2/writelookup2）用于虚拟页 -> 宿主指针快路径
 *   - 保护模式分页翻译（mmutranslatereal / mmutranslate_noabrt）
 *   - A20 门、ROM 映射（E0000/FFFFF 共 64KB）、RAM 低端/mid 映射
 *
 * 裁剪掉的部分（STM32 无 dynarec）：
 *   - page_t 脏页/代码页跟踪、codegen 相关刷新
 *   - 高位 BIOS 映射（0xFFFE0000，本配置不需要）
 *   - 顶层重映射（mem_remap_top_*）、romext、mem_set_704kb
 *
 * 关键规模约束：read_mapping 等 4 张表只覆盖 0x000000..0x10FFFF（17 项），
 * readlookup2 只覆盖 272 个 4KB 页；超出范围的访问走慢路径并按
 * "无映射返回 0xFF / 写丢弃" 处理（与真实 1MB 机器总线浮空行为一致）。
 */
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "config.h"
#include "mem.h"
#include "video.h"
#include "x86.h"
#include "cpu.h"
#include "x86_ops.h"
#include "pcem_port.h"

#define MEM_MAP_ENTRIES  (0x110000 >> 14)   /* 17 */
#define LOOKUP_PAGES     (0x110000 >> 12)   /* 272 */

static mem_mapping_t *read_mapping[MEM_MAP_ENTRIES];
static mem_mapping_t *write_mapping[MEM_MAP_ENTRIES];
static uint8_t       *_mem_exec[MEM_MAP_ENTRIES];
static uint8_t        _mem_state[MEM_MAP_ENTRIES];

static mem_mapping_t base_mapping;
mem_mapping_t ram_low_mapping;
mem_mapping_t ram_high_mapping;
mem_mapping_t ram_mid_mapping;
mem_mapping_t ram_remapped_mapping;
mem_mapping_t bios_mapping[8];
mem_mapping_t bios_high_mapping[9];

static uint8_t ff_array[0x1000];

int mem_size;
uint32_t biosmask;
int readlnum = 0, writelnum = 0;
int cachesize = 256;

uint8_t *ram;
uint8_t *rom = NULL;
uint8_t romext[32768] = {0};

/* 由 pcem_model.c / 平台层提供 */
extern int xi8088_bios_128kb(void);

page_t *pages;
page_t **page_lookup = NULL;

uint64_t *byte_dirty_mask = NULL;
uint64_t *byte_code_present_mask = NULL;

uint32_t mem_logical_addr;

void (*smram_enable)(void);
void (*smram_disable)(void);

int mmuflush = 0;
int mmu_perm = 4;

uint32_t get_phys_virt, get_phys_phys;

static uintptr_t readlookup2_buf[LOOKUP_PAGES];
static uintptr_t writelookup2_buf[LOOKUP_PAGES];
uintptr_t *readlookup2 = readlookup2_buf;
uintptr_t *writelookup2 = writelookup2_buf;

/* codegen 桩（本移植不使用动态重编译，但 PCem 的共享代码会引用） */
void codegen_flush(void) {}
int codegen_in_recompile = 0;
uint32_t recomp_page = 0xFFFFFFFFu;
int codegen_flags_changed = 0;
int codegen_flat_ds = 0;
int codegen_flat_ss = 0;
void codegen_reset(void) {}
void codegen_set_rounding_mode(int mode) { (void)mode; }

static inline int mem_addr_ok(uint32_t addr)
{
    return addr < 0x110000;
}

int mem_addr_is_ram(uint32_t addr)
{
    mem_mapping_t *mapping;
    if (!mem_addr_ok(addr)) {
        return 0;
    }
    mapping = read_mapping[addr >> 14];
    return (mapping == &ram_low_mapping) || (mapping == &ram_high_mapping) ||
           (mapping == &ram_mid_mapping) || (mapping == &ram_remapped_mapping);
}

void resetreadlookup(void)
{
    int c;
    for (c = 0; c < LOOKUP_PAGES; c++) {
        readlookup2[c] = (uintptr_t)-1;
        writelookup2[c] = (uintptr_t)-1;
    }
    for (c = 0; c < 256; c++) {
        readlookup[c] = 0xFFFFFFFF;
        writelookup[c] = 0xFFFFFFFF;
    }
    readlnext = 0;
    writelnext = 0;
    pccache = 0xFFFFFFFF;
}

void flushmmucache(void)
{
    int c;
    for (c = 0; c < 256; c++) {
        if (readlookup[c] != 0xFFFFFFFF) {
            readlookup2[readlookup[c]] = (uintptr_t)-1;
            readlookup[c] = 0xFFFFFFFF;
        }
        if (writelookup[c] != 0xFFFFFFFF) {
            writelookup2[writelookup[c]] = (uintptr_t)-1;
            writelookup[c] = 0xFFFFFFFF;
        }
    }
    mmuflush++;
    pccache = 0xFFFFFFFF;
    pccache2 = (uint8_t *)0xFFFFFFFF;
}

void flushmmucache_nopc(void)
{
    int c;
    for (c = 0; c < 256; c++) {
        if (readlookup[c] != 0xFFFFFFFF) {
            readlookup2[readlookup[c]] = (uintptr_t)-1;
            readlookup[c] = 0xFFFFFFFF;
        }
        if (writelookup[c] != 0xFFFFFFFF) {
            writelookup2[writelookup[c]] = (uintptr_t)-1;
            writelookup[c] = 0xFFFFFFFF;
        }
    }
}

void flushmmucache_cr3(void)
{
    int c;
    for (c = 0; c < 256; c++) {
        if (readlookup[c] != 0xFFFFFFFF) {
            readlookup2[readlookup[c]] = (uintptr_t)-1;
            readlookup[c] = 0xFFFFFFFF;
        }
        if (writelookup[c] != 0xFFFFFFFF) {
            writelookup2[writelookup[c]] = (uintptr_t)-1;
            writelookup[c] = 0xFFFFFFFF;
        }
    }
}

/* 无 page/codegen 机制：仅作接口保留 */
void mem_flush_write_page(uint32_t addr, uint32_t virt)
{
    (void)addr;
    (void)virt;
}

void page_add_to_evict_list(page_t *p) { (void)p; }
void page_remove_from_evict_list(page_t *p) { (void)p; }

#define mmutranslate_read(addr) mmutranslatereal(addr, 0)
#define mmutranslate_write(addr) mmutranslatereal(addr, 1)

static inline uint32_t mmu_readl(uint32_t addr)
{
    return *(uint32_t *)&_mem_exec[addr >> 14][addr & 0x3fff];
}

static inline void mmu_writel(uint32_t addr, uint32_t val)
{
    *(uint32_t *)&_mem_exec[addr >> 14][addr & 0x3fff] = val;
}

uint32_t mmutranslatereal(uint32_t addr, int rw)
{
    uint32_t addr2;
    uint32_t temp, temp2, temp3;

    if (cpu_state.abrt) {
        return 0xFFFFFFFF;
    }
    addr2 = (cr3 & ~0xfff) + ((addr >> 20) & 0xffc);
    temp = temp2 = mmu_readl(addr2);
    if (!(temp & 1)) {
        cr2 = addr;
        temp &= 1;
        if (CPL == 3) temp |= 4;
        if (rw) temp |= 2;
        cpu_state.abrt = ABRT_PF;
        abrt_error = temp;
        return 0xFFFFFFFF;
    }

    if ((temp & 0x80) && (cr4 & CR4_PSE)) {
        /* 4MB page */
        if ((CPL == 3 && !(temp & 4) && !cpl_override) ||
            (rw && !(temp & 2) && ((CPL == 3 && !cpl_override) || (cr0 & WP_FLAG)))) {
            cr2 = addr;
            temp &= 1;
            if (CPL == 3) temp |= 4;
            if (rw) temp |= 2;
            cpu_state.abrt = ABRT_PF;
            abrt_error = temp;
            return 0xFFFFFFFF;
        }
        mmu_perm = temp & 4;
        mmu_writel(addr2, temp2 | 0x20);
        return (temp & ~0x3fffff) + (addr & 0x3fffff);
    }

    temp = mmu_readl((temp & ~0xfff) + ((addr >> 10) & 0xffc));
    temp3 = temp & temp2;
    if (!(temp & 1) || (CPL == 3 && !(temp3 & 4) && !cpl_override) ||
        (rw && !(temp3 & 2) && ((CPL == 3 && !cpl_override) || (cr0 & WP_FLAG)))) {
        cr2 = addr;
        temp &= 1;
        if (CPL == 3) temp |= 4;
        if (rw) temp |= 2;
        cpu_state.abrt = ABRT_PF;
        abrt_error = temp;
        return 0xFFFFFFFF;
    }
    mmu_perm = temp & 4;
    mmu_writel(addr2, temp2 | 0x20);
    mmu_writel((temp2 & ~0xfff) + ((addr >> 10) & 0xffc), temp | (rw ? 0x60 : 0x20));
    return (temp & ~0xFFF) + (addr & 0xFFF);
}

uint32_t mmutranslate_noabrt(uint32_t addr, int rw)
{
    uint32_t addr2;
    uint32_t temp, temp2, temp3;

    if (cpu_state.abrt) {
        return 0xFFFFFFFF;
    }
    addr2 = (cr3 & ~0xfff) + ((addr >> 20) & 0xffc);
    temp = temp2 = mmu_readl(addr2);
    if (!(temp & 1)) {
        return 0xFFFFFFFF;
    }
    if ((temp & 0x80) && (cr4 & CR4_PSE)) {
        if ((CPL == 3 && !(temp & 4) && !cpl_override) ||
            (rw && !(temp & 2) && (CPL == 3 || (cr0 & WP_FLAG)))) {
            return 0xFFFFFFFF;
        }
        return (temp & ~0x3fffff) + (addr & 0x3fffff);
    }
    temp = mmu_readl((temp & ~0xfff) + ((addr >> 10) & 0xffc));
    temp3 = temp & temp2;
    if (!(temp & 1) || (CPL == 3 && !(temp3 & 4) && !cpl_override) ||
        (rw && !(temp3 & 2) && (CPL == 3 || (cr0 & WP_FLAG)))) {
        return 0xFFFFFFFF;
    }
    return (temp & ~0xFFF) + (addr & 0xFFF);
}

void mmu_invalidate(uint32_t addr)
{
    (void)addr;
    flushmmucache_cr3();
}

void addreadlookup(uint32_t virt, uint32_t phys)
{
    uint32_t pg;
    if (virt == 0xffffffff) {
        return;
    }
    pg = virt >> 12;
    if (pg >= LOOKUP_PAGES) {
        return;
    }
    if (readlookup2[pg] != (uintptr_t)-1) {
        return;
    }
    if (readlookup[readlnext] != 0xFFFFFFFF) {
        readlookup2[readlookup[readlnext]] = (uintptr_t)-1;
    }
    readlookup2[pg] = (uintptr_t)&ram[(uintptr_t)(phys & ~0xFFF) - (uintptr_t)(virt & ~0xfff)];
    readlookupp[readlnext] = mmu_perm;
    readlookup[readlnext++] = pg;
    readlnext &= (cachesize - 1);
    cycles -= 9;
}

void addwritelookup(uint32_t virt, uint32_t phys)
{
    uint32_t pg;
    if (virt == 0xffffffff) {
        return;
    }
    pg = virt >> 12;
    if (pg >= LOOKUP_PAGES) {
        return;
    }
    if (writelookup2[pg] != (uintptr_t)-1) {
        return;
    }
    if (writelookup[writelnext] != 0xFFFFFFFF) {
        writelookup2[writelookup[writelnext]] = (uintptr_t)-1;
    }
    writelookup2[pg] = (uintptr_t)&ram[(uintptr_t)(phys & ~0xFFF) - (uintptr_t)(virt & ~0xfff)];
    writelookupp[writelnext] = mmu_perm;
    writelookup[writelnext++] = pg;
    writelnext &= (cachesize - 1);
    cycles -= 9;
}

uint8_t *getpccache(uint32_t a)
{
    uint32_t a2 = a;

    if (cr0 >> 31) {
        a = mmutranslate_read(a);
        if (a == 0xFFFFFFFF) {
            return ram;
        }
    }
    a &= rammask;

    if (mem_addr_ok(a) && _mem_exec[a >> 14]) {
        if (read_mapping[a >> 14]->flags & MEM_MAPPING_ROM) {
            cpu_prefetch_cycles = cpu_rom_prefetch_cycles;
        } else {
            cpu_prefetch_cycles = cpu_mem_prefetch_cycles;
        }
        return &_mem_exec[a >> 14][(uintptr_t)(a & 0x3000) - (uintptr_t)(a2 & ~0xFFF)];
    }

    return &ff_array[0 - (uintptr_t)(a2 & ~0xFFF)];
}

uint8_t readmembl(uint32_t addr)
{
    mem_mapping_t *map;

    mem_logical_addr = addr;
    if (cr0 >> 31) {
        addr = mmutranslate_read(addr);
        if (addr == 0xFFFFFFFF) return 0xFF;
    }
    addr &= rammask;

    if (!mem_addr_ok(addr)) {
        return 0xFF;
    }
    map = read_mapping[addr >> 14];
    if (map && map->read_b) {
        return map->read_b(addr, map->p);
    }
    return 0xFF;
}

void writemembl(uint32_t addr, uint8_t val)
{
    mem_mapping_t *map;

    mem_logical_addr = addr;
    if (cr0 >> 31) {
        addr = mmutranslate_write(addr);
        if (addr == 0xFFFFFFFF) return;
    }
    addr &= rammask;

    if (!mem_addr_ok(addr)) {
        return;
    }
    map = write_mapping[addr >> 14];
    if (map && map->write_b) {
        map->write_b(addr, val, map->p);
    }
}

uint16_t readmemwl(uint32_t addr)
{
    mem_mapping_t *map;

    mem_logical_addr = addr;

    if (addr & 1) {
        if (!cpu_cyrix_alignment || (addr & 7) == 7) {
            cycles -= timing_misaligned;
        }
        if ((addr & 0xFFF) > 0xFFE) {
            if (cr0 >> 31) {
                if (mmutranslate_read(addr) == 0xFFFFFFFF) return 0xFFFF;
                if (mmutranslate_read(addr + 1) == 0xFFFFFFFF) return 0xFFFF;
            }
            return readmembl(addr) | (readmembl(addr + 1) << 8);
        } else if (mem_addr_ok(addr) && readlookup2[addr >> 12] != (uintptr_t)-1) {
            return *(uint16_t *)(readlookup2[addr >> 12] + addr);
        }
    }
    if (cr0 >> 31) {
        addr = mmutranslate_read(addr);
        if (addr == 0xFFFFFFFF) return 0xFFFF;
    }
    addr &= rammask;
    if (!mem_addr_ok(addr)) {
        return 0xFFFF;
    }
    map = read_mapping[addr >> 14];
    if (map) {
        if (map->read_w) {
            return map->read_w(addr, map->p);
        }
        if (map->read_b) {
            return map->read_b(addr, map->p) | (map->read_b(addr + 1, map->p) << 8);
        }
    }
    return 0xFFFF;
}

void writememwl(uint32_t addr, uint16_t val)
{
    mem_mapping_t *map;

    mem_logical_addr = addr;

    if (addr & 1) {
        if (!cpu_cyrix_alignment || (addr & 7) == 7) {
            cycles -= timing_misaligned;
        }
        if ((addr & 0xFFF) > 0xFFE) {
            if (cr0 >> 31) {
                if (mmutranslate_write(addr) == 0xFFFFFFFF) return;
                if (mmutranslate_write(addr + 1) == 0xFFFFFFFF) return;
            }
            writemembl(addr, val);
            writemembl(addr + 1, val >> 8);
            return;
        } else if (mem_addr_ok(addr) && writelookup2[addr >> 12] != (uintptr_t)-1) {
            *(uint16_t *)(writelookup2[addr >> 12] + addr) = val;
            return;
        }
    }
    if (cr0 >> 31) {
        addr = mmutranslate_write(addr);
        if (addr == 0xFFFFFFFF) return;
    }
    addr &= rammask;
    if (!mem_addr_ok(addr)) {
        return;
    }
    map = write_mapping[addr >> 14];
    if (map) {
        if (map->write_w) {
            map->write_w(addr, val, map->p);
        } else if (map->write_b) {
            map->write_b(addr, val, map->p);
            map->write_b(addr + 1, val >> 8, map->p);
        }
    }
}

uint32_t readmemll(uint32_t addr)
{
    mem_mapping_t *map;

    mem_logical_addr = addr;

    if (addr & 3) {
        if (!cpu_cyrix_alignment || (addr & 7) > 4) {
            cycles -= timing_misaligned;
        }
        if ((addr & 0xFFF) > 0xFFC) {
            if (cr0 >> 31) {
                if (mmutranslate_read(addr) == 0xFFFFFFFF) return 0xFFFFFFFF;
                if (mmutranslate_read(addr + 3) == 0xFFFFFFFF) return 0xFFFFFFFF;
            }
            return readmemwl(addr) | (readmemwl(addr + 2) << 16);
        } else if (mem_addr_ok(addr) && readlookup2[addr >> 12] != (uintptr_t)-1) {
            return *(uint32_t *)(readlookup2[addr >> 12] + addr);
        }
    }
    if (cr0 >> 31) {
        addr = mmutranslate_read(addr);
        if (addr == 0xFFFFFFFF) return 0xFFFFFFFF;
    }
    addr &= rammask;
    if (!mem_addr_ok(addr)) {
        return 0xFFFFFFFF;
    }
    map = read_mapping[addr >> 14];
    if (map) {
        if (map->read_l) {
            return map->read_l(addr, map->p);
        }
        if (map->read_w) {
            return map->read_w(addr, map->p) | (map->read_w(addr + 2, map->p) << 16);
        }
        if (map->read_b) {
            return map->read_b(addr, map->p) | (map->read_b(addr + 1, map->p) << 8) |
                   (map->read_b(addr + 2, map->p) << 16) | (map->read_b(addr + 3, map->p) << 24);
        }
    }
    return 0xFFFFFFFF;
}

void writememll(uint32_t addr, uint32_t val)
{
    mem_mapping_t *map;

    mem_logical_addr = addr;

    if (addr & 3) {
        if (!cpu_cyrix_alignment || (addr & 7) > 4) {
            cycles -= timing_misaligned;
        }
        if ((addr & 0xFFF) > 0xFFC) {
            if (cr0 >> 31) {
                if (mmutranslate_write(addr) == 0xFFFFFFFF) return;
                if (mmutranslate_write(addr + 3) == 0xFFFFFFFF) return;
            }
            writememwl(addr, val);
            writememwl(addr + 2, val >> 16);
            return;
        } else if (mem_addr_ok(addr) && writelookup2[addr >> 12] != (uintptr_t)-1) {
            *(uint32_t *)(writelookup2[addr >> 12] + addr) = val;
            return;
        }
    }
    if (cr0 >> 31) {
        addr = mmutranslate_write(addr);
        if (addr == 0xFFFFFFFF) return;
    }
    addr &= rammask;
    if (!mem_addr_ok(addr)) {
        return;
    }
    map = write_mapping[addr >> 14];
    if (map) {
        if (map->write_l) {
            map->write_l(addr, val, map->p);
        } else if (map->write_w) {
            map->write_w(addr, val, map->p);
            map->write_w(addr + 2, val >> 16, map->p);
        } else if (map->write_b) {
            map->write_b(addr, val, map->p);
            map->write_b(addr + 1, val >> 8, map->p);
            map->write_b(addr + 2, val >> 16, map->p);
            map->write_b(addr + 3, val >> 24, map->p);
        }
    }
}

uint64_t readmemql(uint32_t addr)
{
    if (addr & 7) {
        cycles -= timing_misaligned;
        if ((addr & 0xFFF) > 0xFF8) {
            if (cr0 >> 31) {
                if (mmutranslate_read(addr) == 0xFFFFFFFF) return 0xFFFFFFFF;
                if (mmutranslate_read(addr + 7) == 0xFFFFFFFF) return 0xFFFFFFFF;
            }
            return readmemll(addr) | ((uint64_t)readmemll(addr + 4) << 32);
        } else if (mem_addr_ok(addr) && readlookup2[addr >> 12] != (uintptr_t)-1) {
            return *(uint64_t *)(readlookup2[addr >> 12] + addr);
        }
    }
    return readmemll(addr) | ((uint64_t)readmemll(addr + 4) << 32);
}

void writememql(uint32_t addr, uint64_t val)
{
    if (addr & 7) {
        cycles -= timing_misaligned;
        if ((addr & 0xFFF) > 0xFF8) {
            if (cr0 >> 31) {
                if (mmutranslate_write(addr) == 0xFFFFFFFF) return;
                if (mmutranslate_write(addr + 7) == 0xFFFFFFFF) return;
            }
            writememll(addr, val);
            writememll(addr + 4, val >> 32);
            return;
        } else if (mem_addr_ok(addr) && writelookup2[addr >> 12] != (uintptr_t)-1) {
            *(uint64_t *)(writelookup2[addr >> 12] + addr) = val;
            return;
        }
    }
    writememll(addr, val);
    writememll(addr + 4, val >> 32);
}

uint8_t mem_readb_phys(uint32_t addr)
{
    mem_mapping_t *map;
    mem_logical_addr = 0xffffffff;
    if (!mem_addr_ok(addr)) return 0xFF;
    map = read_mapping[addr >> 14];
    if (map && map->read_b) return map->read_b(addr, map->p);
    return 0xFF;
}

uint16_t mem_readw_phys(uint32_t addr)
{
    mem_mapping_t *map;
    mem_logical_addr = 0xffffffff;
    if (!mem_addr_ok(addr)) return 0xFFFF;
    map = read_mapping[addr >> 14];
    if (map && map->read_w) return map->read_w(addr, map->p);
    return mem_readb_phys(addr) | (mem_readb_phys(addr + 1) << 8);
}

uint32_t mem_readl_phys(uint32_t addr)
{
    mem_mapping_t *map;
    mem_logical_addr = 0xffffffff;
    if (!mem_addr_ok(addr)) return 0xFFFFFFFF;
    map = read_mapping[addr >> 14];
    if (map && map->read_l) return map->read_l(addr, map->p);
    return mem_readw_phys(addr) | (mem_readw_phys(addr + 2) << 16);
}

void mem_writeb_phys(uint32_t addr, uint8_t val)
{
    mem_mapping_t *map;
    mem_logical_addr = 0xffffffff;
    if (!mem_addr_ok(addr)) return;
    map = write_mapping[addr >> 14];
    if (map && map->write_b) map->write_b(addr, val, map->p);
}

void mem_writew_phys(uint32_t addr, uint16_t val)
{
    mem_mapping_t *map;
    mem_logical_addr = 0xffffffff;
    if (!mem_addr_ok(addr)) return;
    map = write_mapping[addr >> 14];
    if (map && map->write_w && !(addr & 1)) {
        map->write_w(addr, val, map->p);
    } else {
        mem_writeb_phys(addr, val);
        mem_writeb_phys(addr + 1, val >> 8);
    }
}

void mem_writel_phys(uint32_t addr, uint32_t val)
{
    mem_mapping_t *map;
    mem_logical_addr = 0xffffffff;
    if (!mem_addr_ok(addr)) return;
    map = write_mapping[addr >> 14];
    if (map && map->write_l && !(addr & 3)) {
        map->write_l(addr, val, map->p);
    } else {
        mem_writew_phys(addr, val);
        mem_writew_phys(addr + 2, val >> 16);
    }
}

uint8_t mem_read_ram(uint32_t addr, void *priv)
{
    (void)priv;
    addreadlookup(mem_logical_addr, addr);
    return ram[addr];
}

uint16_t mem_read_ramw(uint32_t addr, void *priv)
{
    (void)priv;
    addreadlookup(mem_logical_addr, addr);
    return *(uint16_t *)&ram[addr];
}

uint32_t mem_read_raml(uint32_t addr, void *priv)
{
    (void)priv;
    addreadlookup(mem_logical_addr, addr);
    return *(uint32_t *)&ram[addr];
}

void mem_write_ram(uint32_t addr, uint8_t val, void *priv)
{
    (void)priv;
    addwritelookup(mem_logical_addr, addr);
    ram[addr] = val;
}

void mem_write_ramw(uint32_t addr, uint16_t val, void *priv)
{
    (void)priv;
    addwritelookup(mem_logical_addr, addr);
    *(uint16_t *)&ram[addr] = val;
}

void mem_write_raml(uint32_t addr, uint32_t val, void *priv)
{
    (void)priv;
    addwritelookup(mem_logical_addr, addr);
    *(uint32_t *)&ram[addr] = val;
}

uint8_t mem_read_bios(uint32_t addr, void *priv)
{
    (void)priv;
    return rom[addr & biosmask];
}

uint16_t mem_read_biosw(uint32_t addr, void *priv)
{
    (void)priv;
    return *(uint16_t *)&rom[addr & biosmask];
}

uint32_t mem_read_biosl(uint32_t addr, void *priv)
{
    (void)priv;
    return *(uint32_t *)&rom[addr & biosmask];
}

void mem_write_null(uint32_t addr, uint8_t val, void *p)
{
    (void)addr; (void)val; (void)p;
}

void mem_write_nullw(uint32_t addr, uint16_t val, void *p)
{
    (void)addr; (void)val; (void)p;
}

void mem_write_nulll(uint32_t addr, uint32_t val, void *p)
{
    (void)addr; (void)val; (void)p;
}

void mem_invalidate_range(uint32_t start_addr, uint32_t end_addr)
{
    (void)start_addr;
    (void)end_addr;
}

static inline int mem_mapping_read_allowed(uint32_t flags, int state)
{
    switch (state & MEM_READ_MASK) {
    case MEM_READ_ANY:
        return 1;
    case MEM_READ_EXTERNAL:
        return !(flags & MEM_MAPPING_INTERNAL);
    case MEM_READ_INTERNAL:
        return !(flags & MEM_MAPPING_EXTERNAL);
    default:
        break;
    }
    return 0;
}

static inline int mem_mapping_write_allowed(uint32_t flags, int state)
{
    switch (state & MEM_WRITE_MASK) {
    case MEM_WRITE_DISABLED:
        return 0;
    case MEM_WRITE_ANY:
        return 1;
    case MEM_WRITE_EXTERNAL:
        return !(flags & MEM_MAPPING_INTERNAL);
    case MEM_WRITE_INTERNAL:
        return !(flags & MEM_MAPPING_EXTERNAL);
    default:
        break;
    }
    return 0;
}

static void mem_mapping_recalc(uint64_t base, uint64_t size)
{
    uint64_t c;
    mem_mapping_t *mapping;

    if (!size || base >= 0x110000ULL) {
        return;
    }
    if (base + size > 0x110000ULL) {
        size = 0x110000ULL - base;
    }
    /* 清空旧分派 */
    for (c = base; c < base + size; c += 0x4000) {
        read_mapping[c >> 14] = NULL;
        write_mapping[c >> 14] = NULL;
        _mem_exec[c >> 14] = NULL;
    }

    mapping = base_mapping.next;
    while (mapping != NULL) {
        if (mapping->enable && (uint64_t)mapping->base < (base + size) &&
            ((uint64_t)mapping->base + (uint64_t)mapping->size) > base) {
            uint64_t start = (mapping->base < base) ? base : mapping->base;
            uint64_t end = ((uint64_t)mapping->base + mapping->size) < (base + size)
                               ? ((uint64_t)mapping->base + mapping->size)
                               : (base + size);
            if (start < mapping->base) {
                start = mapping->base;
            }
            if (start < base) {
                start = base;
            }
            for (c = start; c < end; c += 0x4000) {
                if ((mapping->read_b || mapping->read_w || mapping->read_l) &&
                    mem_mapping_read_allowed(mapping->flags, _mem_state[c >> 14])) {
                    read_mapping[c >> 14] = mapping;
                    if (mapping->exec) {
                        _mem_exec[c >> 14] = mapping->exec + (c - mapping->base);
                    } else {
                        _mem_exec[c >> 14] = NULL;
                    }
                }
                if ((mapping->write_b || mapping->write_w || mapping->write_l) &&
                    mem_mapping_write_allowed(mapping->flags, _mem_state[c >> 14])) {
                    write_mapping[c >> 14] = mapping;
                }
            }
        }
        mapping = mapping->next;
    }
    flushmmucache_cr3();
}

void mem_mapping_add(mem_mapping_t *mapping, uint32_t base, uint32_t size,
                     uint8_t (*read_b)(uint32_t addr, void *p),
                     uint16_t (*read_w)(uint32_t addr, void *p),
                     uint32_t (*read_l)(uint32_t addr, void *p),
                     void (*write_b)(uint32_t addr, uint8_t val, void *p),
                     void (*write_w)(uint32_t addr, uint16_t val, void *p),
                     void (*write_l)(uint32_t addr, uint32_t val, void *p),
                     uint8_t *exec, uint32_t flags, void *p)
{
    mem_mapping_t *dest = &base_mapping;

    while (dest->next) {
        dest = dest->next;
    }
    dest->next = mapping;

    mapping->enable = size ? 1 : 0;
    mapping->base = base;
    mapping->size = size;
    mapping->read_b = read_b;
    mapping->read_w = read_w;
    mapping->read_l = read_l;
    mapping->write_b = write_b;
    mapping->write_w = write_w;
    mapping->write_l = write_l;
    mapping->exec = exec;
    mapping->flags = flags;
    mapping->p = p;
    mapping->next = NULL;

    mem_mapping_recalc(mapping->base, mapping->size);
}

void mem_mapping_set_handler(mem_mapping_t *mapping,
                             uint8_t (*read_b)(uint32_t addr, void *p),
                             uint16_t (*read_w)(uint32_t addr, void *p),
                             uint32_t (*read_l)(uint32_t addr, void *p),
                             void (*write_b)(uint32_t addr, uint8_t val, void *p),
                             void (*write_w)(uint32_t addr, uint16_t val, void *p),
                             void (*write_l)(uint32_t addr, uint32_t val, void *p))
{
    mapping->read_b = read_b;
    mapping->read_w = read_w;
    mapping->read_l = read_l;
    mapping->write_b = write_b;
    mapping->write_w = write_w;
    mapping->write_l = write_l;
    mem_mapping_recalc(mapping->base, mapping->size);
}

void mem_mapping_set_addr(mem_mapping_t *mapping, uint32_t base, uint32_t size)
{
    mapping->enable = 0;
    mem_mapping_recalc(mapping->base, mapping->size);
    mapping->enable = 1;
    mapping->base = base;
    mapping->size = size;
    mem_mapping_recalc(mapping->base, mapping->size);
}

void mem_mapping_set_exec(mem_mapping_t *mapping, uint8_t *exec)
{
    mapping->exec = exec;
    mem_mapping_recalc(mapping->base, mapping->size);
}

void mem_mapping_set_p(mem_mapping_t *mapping, void *p)
{
    mapping->p = p;
}

void mem_mapping_disable(mem_mapping_t *mapping)
{
    mapping->enable = 0;
    mem_mapping_recalc(mapping->base, mapping->size);
}

void mem_mapping_enable(mem_mapping_t *mapping)
{
    mapping->enable = 1;
    mem_mapping_recalc(mapping->base, mapping->size);
}

void mem_set_mem_state(uint32_t base, uint32_t size, int state)
{
    uint32_t c;
    for (c = 0; c < size; c += 0x4000) {
        uint32_t a = (c + base) >> 14;
        if (a < MEM_MAP_ENTRIES) {
            _mem_state[a] = (uint8_t)state;
        }
    }
    mem_mapping_recalc(base, size);
}

void mem_add_bios(void)
{
    mem_mapping_add(&bios_mapping[0], 0xE0000, 0x4000, mem_read_bios, mem_read_biosw, mem_read_biosl,
                    mem_write_null, mem_write_nullw, mem_write_nulll,
                    rom + (0x20000 & biosmask), MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM, 0);
    mem_mapping_add(&bios_mapping[1], 0xE4000, 0x4000, mem_read_bios, mem_read_biosw, mem_read_biosl,
                    mem_write_null, mem_write_nullw, mem_write_nulll,
                    rom + (0x24000 & biosmask), MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM, 0);
    mem_mapping_add(&bios_mapping[2], 0xE8000, 0x4000, mem_read_bios, mem_read_biosw, mem_read_biosl,
                    mem_write_null, mem_write_nullw, mem_write_nulll,
                    rom + (0x28000 & biosmask), MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM, 0);
    mem_mapping_add(&bios_mapping[3], 0xEC000, 0x4000, mem_read_bios, mem_read_biosw, mem_read_biosl,
                    mem_write_null, mem_write_nullw, mem_write_nulll,
                    rom + (0x2C000 & biosmask), MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM, 0);
    mem_mapping_add(&bios_mapping[4], 0xF0000, 0x4000, mem_read_bios, mem_read_biosw, mem_read_biosl,
                    mem_write_null, mem_write_nullw, mem_write_nulll,
                    rom + (0x30000 & biosmask), MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM, 0);
    mem_mapping_add(&bios_mapping[5], 0xF4000, 0x4000, mem_read_bios, mem_read_biosw, mem_read_biosl,
                    mem_write_null, mem_write_nullw, mem_write_nulll,
                    rom + (0x34000 & biosmask), MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM, 0);
    mem_mapping_add(&bios_mapping[6], 0xF8000, 0x4000, mem_read_bios, mem_read_biosw, mem_read_biosl,
                    mem_write_null, mem_write_nullw, mem_write_nulll,
                    rom + (0x38000 & biosmask), MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM, 0);
    mem_mapping_add(&bios_mapping[7], 0xFC000, 0x4000, mem_read_bios, mem_read_biosw, mem_read_biosl,
                    mem_write_null, mem_write_nullw, mem_write_nulll,
                    rom + (0x3C000 & biosmask), MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM, 0);
}

int mem_a20_key = 0, mem_a20_alt = 0;
static int mem_a20_state = 2;

void mem_remap_top_256k(void) {}
void mem_remap_top_384k(void) {}
void mem_set_704kb(void) {}

void mem_init(void)
{
    memset(ff_array, 0xff, sizeof(ff_array));
    memset(read_mapping, 0, sizeof(read_mapping));
    memset(write_mapping, 0, sizeof(write_mapping));
    memset(_mem_exec, 0, sizeof(_mem_exec));
    memset(_mem_state, 0, sizeof(_mem_state));
    memset(&base_mapping, 0, sizeof(base_mapping));
    smram_enable = NULL;
    smram_disable = NULL;
    resetreadlookup();
}

void mem_alloc(void)
{
    int c;

    ram = (uint8_t *)PCEM4_RAM_ADDR;
    memset(ram, 0, mem_size * 1024);

    pages = (page_t *)PCEM4_PAGES_ADDR;
    memset(pages, 0, (((mem_size + 384) * 1024) >> 12) * sizeof(page_t));
    for (c = 0; c < (((mem_size + 384) * 1024) >> 12); c++) {
        pages[c].mem = &ram[c << 12];
        pages[c].evict_prev = EVICT_NOT_IN_LIST;
    }

    memset(read_mapping, 0, sizeof(read_mapping));
    memset(write_mapping, 0, sizeof(write_mapping));
    memset(_mem_exec, 0, sizeof(_mem_exec));
    memset(&base_mapping, 0, sizeof(base_mapping));
    memset(_mem_state, 0, sizeof(_mem_state));

    mem_set_mem_state(0x000000, (mem_size > 640) ? 0xA0000 : mem_size * 1024,
                      MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
    mem_set_mem_state(0x0A0000, 0x60000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);

    mem_mapping_add(&ram_low_mapping, 0x00000, (mem_size > 640) ? 0xA0000 : mem_size * 1024,
                    mem_read_ram, mem_read_ramw, mem_read_raml,
                    mem_write_ram, mem_write_ramw, mem_write_raml,
                    ram, MEM_MAPPING_INTERNAL, NULL);
    if (mem_size > 768) {
        mem_mapping_add(&ram_mid_mapping, 0xA0000, 0x60000,
                        mem_read_ram, mem_read_ramw, mem_read_raml,
                        mem_write_ram, mem_write_ramw, mem_write_raml,
                        ram + 0xA0000, MEM_MAPPING_INTERNAL, NULL);
    }

    mem_a20_key = 2;
    mem_a20_alt = 0;
    mem_a20_recalc();
}

void mem_reset_page_blocks(void) {}

void mem_a20_recalc(void)
{
    int state = mem_a20_key | mem_a20_alt;
    if (state && !mem_a20_state) {
        rammask = (AT && cpu_16bitbus) ? 0xffffff : 0xffffffff;
        flushmmucache();
    } else if (!state && mem_a20_state) {
        rammask = (AT && cpu_16bitbus) ? 0xefffff : 0xffefffff;
        flushmmucache();
    }
    mem_a20_state = state;
}

void pcem4_loadbios(const uint8_t *image, uint32_t size)
{
    (void)size;
    rom = (uint8_t *)image;
    biosmask = 0xffff;
}

/* BIOS ROM 镜像指针（链接脚本 .rom_image 段） */
extern const uint8_t _rom_image_start[];
extern const uint8_t _rom_image_end[];
const uint8_t *pcem4_rom_image = _rom_image_start;
const uint32_t pcem4_rom_size = 65536u;
