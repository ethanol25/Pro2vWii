#ifndef TYPES_H
#define TYPES_H

typedef unsigned long long u64;
typedef long long s64;
typedef unsigned int u32;
typedef int s32;
typedef unsigned short u16;
typedef short s16;
typedef unsigned char u8;
typedef signed char s8;
typedef s32 BOOL;

#define TRUE 1
#define FALSE 0
#define NULL ((void *)0)

typedef s32 MCP_RVAL;

// names are ours, values are theirs
#define MCP_OK 0
#define MCP_ERROR_TIMEOUT ((s32)0xfffbfffe)
#define MCP_ERROR_INVALID ((s32)0xfffbfffb)

#define read32(a) (*(volatile u32 *)(a))
#define write32(a, v) (*(volatile u32 *)(a) = (v))
#define read16(a) (*(volatile u16 *)(a))
#define write16(a, v) (*(volatile u16 *)(a) = (v))

#endif
