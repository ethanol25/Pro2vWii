#ifndef MCP_HW_H
#define MCP_HW_H

#include "types.h"

// hw_config.c
void MCP_CompatUDelay(u32 us);
void MCP_HWResetAssert(void);
void MCP_HWResetAssertAHMN(void);
void MCP_HWClockGating(void);
void MCP_HWClockGating_BIF(void);
void MCP_HWSetCompatMemoryController(void);
void MCP_HWSetPLL(void);
void MCP_HWResetDeassertDI2SATAandVI(void);
MCP_RVAL MCP_HWResetDeassertAHB(void);
void MCP_HWSetCompatMode(void);
void MCP_HWSetAHBCompatMode(void);
void MCP_HWDMCUResetDeassert(void);
void MCP_HWSetSysProt(void);
void MCP_HWClockUngatingGFX_VI(void);
void MCP_CompatFlaSetting(void);
void MCP_HWResetDeassert(void);
void MCP_HWSetSATACompatSetting(void);
void MCP_HWSetMEM1MapCompatMode(void);
void MCP_HWSetMEM2SelfRefreshMode(u32 mode);

// hw_finalize_cafe.c
s32 C2W_FinalizeCafe(void);

// boot_stubs.c
void MCP_InvalidateICache(void);
void MCP_DisableICache(void);
u32 MCP_DisableInt(void);

int printf(const char *fmt, ...);

#endif
