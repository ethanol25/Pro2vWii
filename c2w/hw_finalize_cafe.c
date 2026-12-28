// shuts the wii u side down before the switch

#include "bsp.h"
#include "latte.h"
#include "mcp_hw.h"

void sys_lib_init(void);
void MCPLowPowerCommand(void);

static void compatMaskAndClearInterrupts(void)
{
    write32(LT_ALARM, 0);

    // ack everything
    write32(LT_INTSR_AHBALL_ARM, 0xffffbdff);
    write32(LT_INTSR_AHBLT_ARM, 0xffffffff);

    write32(LT_INTMR_AHBALL_ARM, 0);
    write32(LT_INTMR_AHBALL_ARM2, 0);
    write32(LT_INTMR_AHBLT_ARM, 0);
    write32(LT_INTMR_AHBLT_ARM2, 0);
}

#define DISABLE_BUS(reg)            \
    val = read32(reg);              \
    val = (val & ~0x400) | 0x400;   \
    write32(reg, val)

static void compatDisableBusRequest(void)
{
    u32 val;

    DISABLE_BUS(LT_BUSREQ_4C8);
    DISABLE_BUS(LT_BUSREQ_4CC);
    DISABLE_BUS(LT_BUSREQ_4D0);
    DISABLE_BUS(LT_BUSREQ_4D4);
    DISABLE_BUS(LT_BUSREQ_4DC);
    DISABLE_BUS(LT_BUSREQ_4E0);
    DISABLE_BUS(LT_BUSREQ_4E4);
}

static BSP_RVAL compatWifiReset(void)
{
    BSP_RVAL rval;
    BSP_GPIO_STATE gp_st;
    BSP_SMC_STATE wifi_st;
    BSP_SMC_STATE wifiReset;

    gp_st = 1;
    rval = bspWrite("GPIO", 0, "WiFiMode", sizeof(gp_st), &gp_st);

    wifi_st = BSP_SMC_HIGH;
    rval |= bspWrite("SMC", 0, "WIFIResetPin", sizeof(wifi_st), &wifi_st);

    wifiReset = BSP_SMC_PULSE;
    rval |= bspWrite("SMC", 0, "WIFIRSTPulse", sizeof(wifiReset), &wifiReset);

    return rval;
}

static BSP_RVAL compatBlueToothReset(void)
{
    BSP_RVAL rval;
    BSP_GPIO_STATE gp_st;
    BSP_SMC_STATE blueToothReset;

    gp_st = 0;
    rval = bspWrite("GPIO", 0, "BlueToothMode", sizeof(gp_st), &gp_st);

    blueToothReset = BSP_SMC_PULSE;
    rval |= bspWrite("SMC", 0, "BTRSTPulse", sizeof(blueToothReset), &blueToothReset);

    gp_st = 1;
    rval |= bspWrite("GPIO", 0, "BlueToothMode", sizeof(gp_st), &gp_st);

    return rval;
}

static void switchIopClockTo1x(void)
{
    u32 reg;

    reg = read32(LT_IOP2X);
    if (reg & 0x4) {
        write32(LT_INTSR_AHBLT_ARM, 0x1000);
        write32(LT_INTMR_AHBLT_ARM, 0x1000);
        write32(LT_IOP2X, 1);

        // sleep until the clock change is done
        MCPLowPowerCommand();
        write32(LT_INTMR_AHBLT_ARM, 0);
    }
}

void mcpEdramCafeEnableRefresh(u32 refreshVal, u32 *currentVal)
{
    u32 regVal;

    write16(MEM_EDRAM_REG_ADDR, 13);
    regVal = read16(MEM_EDRAM_REG_VAL);
    write16(MEM_EDRAM_REG_VAL, refreshVal);
    read16(MEM_EDRAM_REG_VAL);
    *currentVal = regVal;
}

static BSP_RVAL compatConfigSysPllForCompat(void)
{
    BSP_RVAL bspVal;
    u32 refresh;
    // 243 mhz
    static const BSP_PLL_CFG mcpSysPllCfg243 = {
        0, 1, 1, 0, 0, 0, 0,
        0, 0x36, 0, 0xc, 0x18, 0, 0x1c2, 0, 9,
        5, 0
    };

    mcpEdramCafeEnableRefresh(2, &refresh);

    bspVal = bspWrite("Sys", 0, "SYSPLL", sizeof(mcpSysPllCfg243), &mcpSysPllCfg243);
    if (bspVal != BSP_RVAL_OK)
        goto out;

    mcpEdramCafeEnableRefresh(refresh, &refresh);

out:
    while (bspVal != BSP_RVAL_OK) {
        printf("<< C2W_ConfigSysPllForCompat Failed!! >>\n");
        bspDelay(1000000);
    }
    return bspVal;
}

s32 C2W_FinalizeCafe(void)
{
    BSP_RVAL rval;

    write32(LT_DEBUG_510, 0xf);

    rval = bspMinimalInstall();
    if (rval != BSP_RVAL_OK)
        goto out;

    sys_lib_init();

    rval = bspSMCInstall();
    if (rval != BSP_RVAL_OK)
        goto out;

    rval = compatWifiReset();
    if (rval != BSP_RVAL_OK)
        goto out;

    rval = compatBlueToothReset();
    if (rval != BSP_RVAL_OK)
        goto out;

    MCP_DisableInt();
    compatMaskAndClearInterrupts();
    compatDisableBusRequest();
    write32(LT_COMPAT_224, 0);
    switchIopClockTo1x();

    rval = compatConfigSysPllForCompat();

out:
    while (rval != BSP_RVAL_OK) {
        printf("<< C2W_FinalizeCafe Failed!! >>\n");
        bspDelay(1000000);
    }
    return rval;
}
