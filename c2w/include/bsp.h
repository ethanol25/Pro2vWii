#ifndef BSP_H
#define BSP_H

#include "types.h"

typedef struct {
    BOOL fastEn;
    BOOL dithEn;
    BOOL satEn;
    BOOL ssEn;
    BOOL bypOut;
    BOOL bypVco;
    BOOL operational;
    u16 clkR;
    u16 clkFMsb;
    u16 clkFLsb;
    u16 clkO0Div;
    u16 clkO1Div;
    u16 clkO2Div;
    u16 clkS;
    u16 clkVMsb;
    u16 clkVLsb;
    u32 bwAdj;
    u32 options;
} __attribute__((packed)) BSP_PLL_CFG;

typedef u32 BSP_GPIO_STATE;

typedef enum {
    BSP_SMC_OFF = 0,
    BSP_SMC_ON = 1,
    BSP_SMC_PULSE = 2,
    BSP_SMC_HIGH = 1,
    BSP_SMC_LOW = 0
} BSP_SMC_STATE;

typedef enum {
    BSP_RVAL_OK = 0,
    BSP_RVAL_UNKNOWN_ENTITY = 0x1,
    BSP_RVAL_UNKNOWN_ATTRIBUTE = 0x2,
    BSP_RVAL_INVALID_INSTANCE = 0x4,
    BSP_RVAL_CFG_CORRUPTED = 0x8,
    BSP_RVAL_DEVICE_ERROR = 0x10,
    BSP_RVAL_DEVICE_BUSY = 0x20,
    BSP_RVAL_OS_ERROR = 0x40,
    BSP_RVAL_SPECIFIED_SIZE_INVALID = 0x80,
    BSP_RVAL_HEAP_ERROR = 0x100,
    BSP_RVAL_ENTITY_LIST_FULL = 0x200,
    BSP_RVAL_UNSUPPORTED_METHOD = 0x400,
    BSP_RVAL_UNKNOWN_HARDWARE_VERSION = 0x800,
    BSP_RVAL_QUERY_UNAVAILABLE = 0x1000,
    BSP_RVAL_UNKNOWN_DEVICE = 0x2000,
    BSP_RVAL_INVALID_PARAMETER = 0x4000,
    BSP_RVAL_DEVICE_NOT_FOUND = 0x8000,
    BSP_RVAL_REQUEST_DENIED = 0x10000,
    BSP_RVAL_UNSUPPORTED_PARAMETER = 0x20000,
    BSP_RVAL_BOARD_CONFIG_INVALID = 0x40000
} BSP_RVAL;

// thumb library
BSP_RVAL bspMinimalInstall(void);
BSP_RVAL bspSMCInstall(void);
BSP_RVAL bspWrite(const char *entity, u32 instance, const char *attribute, u32 size, const void *data);
void bspDelay(u32 us);

#endif
