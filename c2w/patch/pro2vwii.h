#ifndef PRO2VWII_H
#define PRO2VWII_H

#include "types.h"

// payload.S, own stack around pro2vwii_inject
int pro2vwii_patch(u32 ios);
int pro2vwii_inject(u32 ios);
void clean_dcache(u32 addr, u32 size);

// packed driver code, driver data, ios kernel patch
extern const u8 driver_seg0[], driver_seg0_end[];
extern const u8 driver_seg1[], driver_seg1_end[];
extern const u8 kernel_hook_start[], kernel_hook_end[];

#endif
