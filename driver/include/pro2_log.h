#pragma once

#include "types.h"

void p2log(const char *s);
void p2log_hex(u32 value, int digits);
void p2log_bytes(const u8 *p, u32 n);
void p2log_flush(void);
bool p2log_dirty(void);
void p2log_boot(u32 n);
// the real write
void p2log_write(void);
