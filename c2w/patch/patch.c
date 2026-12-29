// puts the pad driver into the wii ios

#include "latte.h"
#include "pro2vwii.h"
#include "pro2vwii_cfg.h"
#include "lzma.h"

// free mem2 until the ios loader runs
#define MERGE_SCRATCH 0x11000000u
#define IOS_MAX_SIZE 0x00260000u
// unpacked code, vc stack ends below
#define SEG0_UNPACKED 0x11300000u
#define UNPACK_PROBS 0x11310000u

#ifdef C2W_VC
// one image with every module in it
#define STOCK_PHDRS 65u
#define EXTRA_PHDRS 2u
#else
#define STOCK_PHDRS 15u
#define EXTRA_PHDRS 3u
#endif

#define PT_LOAD                 1u
#define PT_NOTE                 4u
#define PT_PHDR                 6u
#define ELF_MAGIC               0x7f454c46u
#define LOADMODULE_LITERAL_VA   0xffff17d4u
#define LOADMODULE_LITERAL_OLD  0xffff24a8u
#define KERNEL_HOOK_VA          0x13a7c000u
// turns the mmu off before the next ios
#define BOOT_LITERAL_VA         0xffff131cu
#define BOOT_LITERAL_OLD        0xffff2584u

struct elf32_ehdr {
    u8 ident[16];
    u16 type, machine;
    u32 version, entry, phoff, shoff, flags;
    u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct elf32_phdr {
    u32 type, offset, vaddr, paddr, filesz, memsz, flags, align;
};

static u32 align_up(u32 value, u32 align)
{
    return (value + align - 1u) & ~(align - 1u);
}

static u32 get32(const volatile u8 *p)
{
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) |
           ((u32)p[2] << 8) | (u32)p[3];
}

static void put32(volatile u8 *p, u32 value)
{
    p[0] = (u8)(value >> 24);
    p[1] = (u8)(value >> 16);
    p[2] = (u8)(value >> 8);
    p[3] = (u8)value;
}

static void copy_bytes(volatile u8 *dst, const u8 *src, u32 size)
{
    while (size--)
        *dst++ = *src++;
}

// starlet can't write bytes or halfwords to mem1
static void copy_words(volatile u32 *dst, const u32 *src, u32 size)
{
    for (u32 i = 0; i < size / 4u; ++i)
        dst[i] = src[i];
}

static void zero_bytes(volatile u8 *dst, u32 size)
{
    while (size--)
        *dst++ = 0;
}

static int range_overlap(u32 a, u32 asize, u32 b, u32 bsize)
{
    if (!asize || !bsize)
        return 0;
    if (a > 0xffffffffu - asize || b > 0xffffffffu - bsize)
        return 1;
    return a < b + bsize && b < a + asize;
}

static u32 elf_vaddr_to_file_ptr(u32 elf, u32 elf_size, u32 vaddr)
{
    if (elf_size < sizeof(struct elf32_ehdr))
        return 0;

    struct elf32_ehdr *eh = (struct elf32_ehdr *)elf;
    if (eh->phentsize != sizeof(struct elf32_phdr) ||
        (u32)eh->phoff + (u32)eh->phnum * sizeof(struct elf32_phdr) > elf_size)
        return 0;

    struct elf32_phdr *ph = (struct elf32_phdr *)(elf + eh->phoff);
    for (u32 i = 0; i < eh->phnum; ++i) {
        if (ph[i].type != PT_LOAD || vaddr < ph[i].vaddr)
            continue;
        u32 delta = vaddr - ph[i].vaddr;
        if (delta >= ph[i].filesz)
            continue;
        if (ph[i].offset > elf_size || delta > elf_size - ph[i].offset)
            return 0;
        return elf + ph[i].offset + delta;
    }
    return 0;
}

#ifdef C2W_VC
struct patch { u32 va, old, now; };

// the bluetooth module of the vc image
static const struct patch s_patches[] = {
    // gamepad mode check, unknown images stop here
    { 0x138b571cu, 0x4b016818u, 0x20004770u },
    // who gets the gamepad, ours to set
    { 0x138b2548u, 0x4b016018u, 0x47704770u },
    // ReceiveMessage
    { 0x138b72d4u, 0x477846c0u, 0x4b004718u },
    { 0x138b72d8u, 0xeafffafeu, PRO2_RECV_HOOK_THUMB },
    // ResourceReply
    { 0x138b736cu, 0x477846c0u, 0x4b004718u },
    { 0x138b7370u, 0xeafffb10u, PRO2_REPLY_HOOK_THUMB },
    // register resource manager call
    { 0x138b2196u, 0xf005f8f9u, PRO2_BOOTSTRAP_BL },
    // kernel restart at a game start
    { 0xffff0844u, 0xffff1bc0u, PRO2_RELAUNCH_THUMB },
};
#define PATCHES (sizeof(s_patches) / sizeof(s_patches[0]))

// all stock (0) or all ours (1)
static int check_patches(u32 elf, u32 elf_size, int ours)
{
    for (u32 i = 0; i < PATCHES; ++i) {
        u32 at = elf_vaddr_to_file_ptr(elf, elf_size, s_patches[i].va);
        if (!at || get32((const volatile u8 *)at) !=
                       (ours ? s_patches[i].now : s_patches[i].old))
            return 0;
    }
    return 1;
}
#endif

// no room for it unpacked
static int unpack_seg0(void)
{
    if (!lzma_unpack((volatile u8 *)SEG0_UNPACKED, PRO2_SEG0_SIZE, driver_seg0,
                     (u32)(driver_seg0_end - driver_seg0), (volatile u16 *)UNPACK_PROBS))
        return 0;

    u32 sum = 0;
    for (u32 i = 0; i < PRO2_SEG0_SIZE; i += 4u)
        sum += get32((const volatile u8 *)(SEG0_UNPACKED + i));
    return sum == PRO2_SEG0_SUM;
}

static int merge_vwii_boot(u32 src, u32 src_size, u32 dst,
                           u32 dst_capacity, u32 *dst_size_out)
{
    u32 seg1_size = (u32)(driver_seg1_end - driver_seg1);
    const u8 *seg0 = (const u8 *)SEG0_UNPACKED;
    u32 seg0_size = PRO2_SEG0_SIZE;
#ifndef C2W_VC
    u32 hook_size = (u32)(kernel_hook_end - kernel_hook_start);

    if (!hook_size || hook_size > 0x1000u || get32(kernel_hook_start) != 0xe92d500fu)
        return 0;
#endif
    if (!seg1_size || src_size < 0x20u || !unpack_seg0())
        return 0;

    u32 loader_hdr = get32((const volatile u8 *)(src + 0x00));
    u32 loader_size = get32((const volatile u8 *)(src + 0x04));
    u32 old_elf_size = get32((const volatile u8 *)(src + 0x08));
    u32 elf_off = loader_hdr + loader_size;
    if (loader_hdr != 0x10u || elf_off < loader_hdr ||
        elf_off + old_elf_size != src_size || old_elf_size < sizeof(struct elf32_ehdr))
        return 0;

    struct elf32_ehdr *old_eh = (struct elf32_ehdr *)(src + elf_off);
    if (get32((const volatile u8 *)old_eh) != ELF_MAGIC ||
        old_eh->machine != 40u || old_eh->entry != 0xffff0000u ||
        old_eh->phentsize != sizeof(struct elf32_phdr) ||
        old_eh->phnum != STOCK_PHDRS ||
        (u32)old_eh->phoff + (u32)old_eh->phnum * sizeof(struct elf32_phdr) > old_elf_size)
        return 0;

    struct elf32_phdr *old_ph =
        (struct elf32_phdr *)((u8 *)old_eh + old_eh->phoff);
    int phdr_idx = -1, note_idx = -1, header_load_idx = -1;
    u32 old_data_off = 0xffffffffu;

    for (u32 i = 0; i < old_eh->phnum; ++i) {
        if (old_ph[i].type == PT_PHDR)
            phdr_idx = (int)i;
        else if (old_ph[i].type == PT_NOTE)
            note_idx = (int)i;

        if (old_ph[i].type != PT_LOAD)
            continue;
        if (old_ph[i].offset == old_eh->phoff) {
            header_load_idx = (int)i;
            continue;
        }
        if (old_ph[i].offset < old_data_off)
            old_data_off = old_ph[i].offset;

        if (
#ifndef C2W_VC
            range_overlap(KERNEL_HOOK_VA, hook_size,
                          old_ph[i].paddr, old_ph[i].memsz) ||
#endif
            range_overlap(PRO2_SEG0_PADDR, PRO2_SEG0_MEMSZ,
                          old_ph[i].paddr, old_ph[i].memsz) ||
            range_overlap(PRO2_SEG1_PADDR, PRO2_SEG1_MEMSZ,
                          old_ph[i].paddr, old_ph[i].memsz))
            return 0;
    }

    if (phdr_idx != 0 || note_idx != 1 || header_load_idx != 2 ||
        old_data_off == 0xffffffffu)
        return 0;
#ifdef C2W_VC
    if (!check_patches((u32)old_eh, old_elf_size, 0))
        return 0;
#endif

    struct elf32_phdr *old_note = &old_ph[note_idx];
    if (old_note->offset + old_note->filesz > old_elf_size || old_note->filesz < 12u)
        return 0;

    u32 new_phnum = old_eh->phnum + EXTRA_PHDRS;
    u32 new_ph_bytes = new_phnum * sizeof(struct elf32_phdr);
    u32 new_note_off = old_eh->phoff + new_ph_bytes;
    u32 new_data_off = align_up(new_note_off + old_note->filesz, 4u);
    if (new_data_off < old_data_off)
        return 0;

    u32 file_shift = new_data_off - old_data_off;
    u32 shifted_end = old_elf_size + file_shift;
    u32 seg0_off = align_up(shifted_end, 4u);
    u32 seg1_off = align_up(seg0_off + seg0_size, 4u);
    // bss as zeros
    u32 hook_off = align_up(seg1_off + PRO2_SEG1_MEMSZ, 4u);
#ifdef C2W_VC
    u32 new_elf_size = hook_off;
#else
    u32 new_elf_size = align_up(hook_off + hook_size, 4u);
#endif
    u32 new_outer_size = elf_off + new_elf_size;
    if (new_outer_size > dst_capacity)
        return 0;

    zero_bytes((volatile u8 *)dst, new_outer_size);
    copy_bytes((volatile u8 *)dst, (const u8 *)src, elf_off);

    struct elf32_ehdr *new_eh = (struct elf32_ehdr *)(dst + elf_off);
    copy_bytes((volatile u8 *)new_eh, (const u8 *)old_eh, sizeof(*new_eh));
    new_eh->phnum = (u16)new_phnum;
    struct elf32_phdr *new_ph =
        (struct elf32_phdr *)((u8 *)new_eh + new_eh->phoff);

    for (u32 i = 0; i < old_eh->phnum; ++i) {
        struct elf32_phdr p = old_ph[i];
        if ((int)i == phdr_idx) {
            p.offset = new_eh->phoff;
            p.filesz = new_ph_bytes;
            p.memsz = new_ph_bytes;
        } else if ((int)i == note_idx) {
            u32 shift = new_note_off - old_note->offset;
            p.offset = new_note_off;
            p.vaddr += shift;
            p.paddr += shift;
        } else if ((int)i == header_load_idx) {
            p.filesz += file_shift;
        } else if (p.offset >= old_data_off) {
            p.offset += file_shift;
        }
        new_ph[i] = p;
    }

    struct elf32_phdr code = { PT_LOAD, seg0_off, PRO2_SEG0_VADDR,
        PRO2_SEG0_PADDR, seg0_size, PRO2_SEG0_MEMSZ, PRO2_SEG0_FLAGS, 4u };
    struct elf32_phdr data = { PT_LOAD, seg1_off, PRO2_SEG1_VADDR,
        PRO2_SEG1_PADDR, PRO2_SEG1_MEMSZ, PRO2_SEG1_MEMSZ, PRO2_SEG1_FLAGS, 4u };
    new_ph[old_eh->phnum] = code;
    new_ph[old_eh->phnum + 1u] = data;
#ifndef C2W_VC
    struct elf32_phdr hook = { PT_LOAD, hook_off, KERNEL_HOOK_VA,
        KERNEL_HOOK_VA, hook_size, hook_size, 0x00000005u, 4u };
    new_ph[old_eh->phnum + 2u] = hook;

    // load segments by address, phdr + note first
    for (u32 i = 3; i < new_phnum; ++i) {
        struct elf32_phdr current = new_ph[i];
        u32 j = i;
        while (j > 2u && new_ph[j - 1u].vaddr > current.vaddr) {
            new_ph[j] = new_ph[j - 1u];
            --j;
        }
        new_ph[j] = current;
    }
#endif

    copy_bytes((volatile u8 *)new_eh + new_note_off,
               (const u8 *)old_eh + old_note->offset, old_note->filesz);
    copy_bytes((volatile u8 *)new_eh + new_data_off,
               (const u8 *)old_eh + old_data_off, old_elf_size - old_data_off);
    copy_bytes((volatile u8 *)new_eh + seg0_off, seg0, seg0_size);
    copy_bytes((volatile u8 *)new_eh + seg1_off, driver_seg1, seg1_size);
#ifdef C2W_VC
    for (u32 i = 0; i < PATCHES; ++i)
        put32((volatile u8 *)elf_vaddr_to_file_ptr((u32)new_eh, new_elf_size,
                                                     s_patches[i].va), s_patches[i].now);
#else
    copy_bytes((volatile u8 *)new_eh + hook_off, kernel_hook_start, hook_size);

    u32 literal = elf_vaddr_to_file_ptr((u32)new_eh, new_elf_size,
                                        LOADMODULE_LITERAL_VA);
    if (!literal || get32((const volatile u8 *)literal) != LOADMODULE_LITERAL_OLD)
        return 0;
    put32((volatile u8 *)literal, KERNEL_HOOK_VA);

    literal = elf_vaddr_to_file_ptr((u32)new_eh, new_elf_size, BOOT_LITERAL_VA);
    if (!literal || get32((const volatile u8 *)literal) != BOOT_LITERAL_OLD)
        return 0;
    put32((volatile u8 *)literal, PRO2_RELOAD);
#endif

    put32((volatile u8 *)(dst + 0x08), new_elf_size);
    *dst_size_out = new_outer_size;
    return 1;
}

static int already_patched(u32 src, u32 src_size)
{
    if (src_size < 0x20u || get32((const volatile u8 *)src) != 0x10u)
        return 0;

    u32 elf_off = get32((const volatile u8 *)(src + 0x00)) +
                  get32((const volatile u8 *)(src + 0x04));
    u32 elf_size = get32((const volatile u8 *)(src + 0x08));
    if (elf_off > src_size || elf_size > src_size - elf_off ||
        elf_size < sizeof(struct elf32_ehdr))
        return 0;

    struct elf32_ehdr *eh = (struct elf32_ehdr *)(src + elf_off);
    if (get32((const volatile u8 *)eh) != ELF_MAGIC || eh->phnum != STOCK_PHDRS + EXTRA_PHDRS ||
        eh->phentsize != sizeof(struct elf32_phdr))
        return 0;

#ifdef C2W_VC
    return check_patches((u32)eh, elf_size, 1);
#else
    u32 literal = elf_vaddr_to_file_ptr((u32)eh, elf_size, LOADMODULE_LITERAL_VA);
    if (!literal || get32((const volatile u8 *)literal) != KERNEL_HOOK_VA)
        return 0;

    struct elf32_phdr *ph = (struct elf32_phdr *)((u8 *)eh + eh->phoff);
    int code = 0, data = 0, hook = 0;
    for (u32 i = 0; i < eh->phnum; ++i) {
        if (ph[i].type != PT_LOAD)
            continue;
        if (ph[i].paddr == PRO2_SEG0_PADDR && ph[i].vaddr == PRO2_SEG0_VADDR)
            code = ph[i].flags == PRO2_SEG0_FLAGS;
        else if (ph[i].paddr == PRO2_SEG1_PADDR && ph[i].vaddr == PRO2_SEG1_VADDR)
            data = ph[i].flags == PRO2_SEG1_FLAGS;
        else if (ph[i].paddr == KERNEL_HOOK_VA && ph[i].vaddr == KERNEL_HOOK_VA)
            hook = ph[i].flags == 0x00000005u;
    }
    return code && data && hook;
#endif
}

// 1 = image changed, caller flushes the ahb side
int pro2vwii_inject(u32 ios)
{
    u32 loader_hdr = get32((const volatile u8 *)ios);
    u32 loader_size = get32((const volatile u8 *)(ios + 4u));
    u32 elf_size = get32((const volatile u8 *)(ios + 8u));
    u32 old_size, new_size = 0;

    if (loader_hdr != 0x10u || loader_size > 0x10000u ||
        elf_size > IOS_MAX_SIZE - 0x20000u)
        return 0;

    old_size = loader_hdr + loader_size + elf_size;
    if (old_size < 0x1000u || already_patched(ios, old_size))
        return 0;

    if (!merge_vwii_boot(ios, old_size, MERGE_SCRATCH, IOS_MAX_SIZE, &new_size))
        return 0;
    if ((new_size & 3u) || !already_patched(MERGE_SCRATCH, new_size))
        return 0;

    copy_words((volatile u32 *)ios, (const u32 *)MERGE_SCRATCH, new_size);
    clean_dcache(ios, align_up(new_size, 32u));
    return 1;
}
