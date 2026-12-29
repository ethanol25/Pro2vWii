#include "reload.h"

#include "utils.h"

// puts the driver into the next ios
// we're still in ram, only the lists need us
// mmu off, irqs off

#define PT_LOAD      1
#define PHDRS        15
#define OURS         3
#define NOTE_SIZE    0x5c
#define TABLE_VA     0x138f0000u
#define KERNEL_VA    0xffff0000u
// c2w/patch/kernel_hook.S
#define KERNEL_HOOK  0x13a7c000u
#define HOOK_SIZE    0x1000
#define HOOK_NEXT    0x13a7c008u
// end of the game's mem2
#define GAME_END     0xffff01b8u
#define GAME_END_OK  0x935e0000u

struct phdr {
    u32 type, offset, vaddr, paddr, filesz, memsz, flags, align;
};

// called after a module load, and to turn the mmu off
static const struct kernel {
    u32 load_at, load, boot_at, boot;
} s_kernels[] = {
    // ios 56 to 80
    {0xffff17d4, 0xffff24a8, 0xffff131c, 0xffff2584},
    // ios 37, 41 to 55
    {0xffff1788, 0xffff22e8, 0xffff12e8, 0xffff23c4},
    // ios 28 to 36, 38
    {0xffff1778, 0xffff2298, 0xffff12e4, 0xffff2368},
};

extern u32 DRIVER_CODE[], __code_end[], __data_start[], __data_end[], __bss_end[];
extern void pro2vwii_reload(void);

static u32 s_count;

u32 reload_count(void)
{
    return s_count;
}

// clean .data sits behind the code
static void reset_variables(void)
{
    const u32 count = s_count + 1;
    volatile u32 *to = __data_start;

    for (const u32 *from = __code_end; to < __data_end;)
        *to++ = *from++;
    while (to < __bss_end)
        *to++ = 0;
    s_count = count;
}

static bool overlaps(const struct phdr *a, const struct phdr *b)
{
    return a->paddr < b->paddr + b->memsz && b->paddr < a->paddr + a->memsz;
}

__attribute__((used)) void reload_image(u32 *image)
{
    const u32 code_size = (u32)__code_end - (u32)DRIVER_CODE + ((u32)__data_end - (u32)__data_start);
    const u32 data_size = (u32)__bss_end - (u32)__data_start;
    // smaller filesz gets cleared by the kernel
    const struct phdr ours[OURS] = {
        {PT_LOAD, 0, (u32)DRIVER_CODE, (u32)DRIVER_CODE, code_size, code_size, 0x00f00005, 4},
        {PT_LOAD, 0, (u32)__data_start, (u32)__data_start, data_size, data_size, 0x00f00006, 4},
        {PT_LOAD, 0, KERNEL_HOOK, KERNEL_HOOK, HOOK_SIZE, HOOK_SIZE, 0x00000005, 4},
    };

    // header, loader, elf
    if (image[0] != 0x10 || image[1] > 0x10000 || image[2] > 0x100000 || (image[1] | image[2]) & 3)
        return;
    u32 *elf = image + (0x10 + image[1]) / 4;
    const u32 size = image[2];
    struct phdr *ph = (struct phdr *)(elf + 13);
    if (elf[0] != 0x7f454c46 || elf[6] != KERNEL_VA || elf[7] != 0x34 || elf[11] >> 16 != PHDRS ||
        ph[0].type != 6 || ph[1].type != 4 || ph[1].filesz != NOTE_SIZE ||
        ph[2].type != PT_LOAD || ph[2].vaddr != TABLE_VA || ph[2].offset != 0x34)
        return;

    u32 *kernel = NULL;
    for (int i = 2; i < PHDRS; ++i) {
        if (ph[i].type != PT_LOAD)
            return;
        if (ph[i].vaddr == KERNEL_VA && ph[i].filesz > 0x2000)
            kernel = elf + ph[i].offset / 4;
        for (int k = 0; k < OURS; ++k) {
            if (overlaps(&ph[i], &ours[k]) && i != 2)
                return;
        }
    }
    // ios 28 gives our ram to the game
    if (!kernel || kernel[(GAME_END - KERNEL_VA) / 4] != GAME_END_OK)
        return;

    const struct kernel *known = NULL;
    for (u32 i = 0; i < ARRAY_SIZE(s_kernels); ++i) {
        const struct kernel *k = &s_kernels[i];
        if (kernel[(k->load_at - KERNEL_VA) / 4] == k->load && kernel[(k->boot_at - KERNEL_VA) / 4] == k->boot)
            known = k;
    }
    if (!known)
        return;

    // new list behind the file, the loader still uses the old one
    struct phdr *list = (struct phdr *)(elf + size / 4);
    int n = 0;
    for (; n < PHDRS; ++n)
        list[n] = ph[n];
    // the kernel wants them by address
    for (int k = 0; k < OURS; ++k, ++n) {
        int at = n;
        for (; at > 2 && list[at - 1].vaddr > ours[k].vaddr; --at)
            list[at] = list[at - 1];
        list[at] = ours[k];
    }
    const u32 grown = n * sizeof(struct phdr);
    u32 *note = (u32 *)&list[n];
    for (u32 i = 0; i < NOTE_SIZE / 4; ++i)
        note[i] = elf[ph[1].offset / 4 + i];

    list[0].offset = size;
    list[0].filesz = list[0].memsz = grown;
    list[1].offset = size + grown;
    list[1].vaddr = list[1].paddr = TABLE_VA + grown;
    for (int i = 2; i < n; ++i) {
        if (list[i].vaddr == TABLE_VA) {
            list[i].offset = size;
            list[i].filesz = grown + NOTE_SIZE;
        }
    }
    ph[2].offset = size;
    ph[2].filesz = grown + NOTE_SIZE;
    image[2] = size + grown + NOTE_SIZE;

    kernel[(known->load_at - KERNEL_VA) / 4] = KERNEL_HOOK;
    kernel[(known->boot_at - KERNEL_VA) / 4] = (u32)pro2vwii_reload;
    *(volatile u32 *)HOOK_NEXT = known->load;

    reset_variables();
}
