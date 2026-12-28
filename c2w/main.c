// cafe2wii

#include "c2w.h"
#include "latte.h"
#include "libc.h"
#include "mcp_hw.h"
#ifdef PRO2VWII
#include "patch/pro2vwii.h"
#endif

#define BOOT_INFO 0x00001000
#define EEPROM_ADDR 0xfff07f00
#define MEM0_BASE 0x08000000
#define MEM0_LIMIT 0x082e0000
#define IOS_LOAD_ADDR 0x01800000
#define IOS_RUN_ADDR 0x01000000
#define BOOT_ADDR 0x01b30000
#define APP_ADDR 0x00b00000
#define APP_ADDR2 0x01400000
#define APP_SPLIT 0x00500000
#ifdef C2W_VC
#define MEM0_LINE 365
#else
#define MEM0_LINE 351
#endif
#define LOMEM_CLEAR 0x00003000
#define LOMEM_ADDR 0x00003100
#define DDR_TEST_ADDR 0x10000000

// virtual console games only
#define HAI_PARAMS 0x00402000
#define HAI_PARAMS_SRAM 0xfffff000
#define VC_BLOCK 0x00408000
#define VC_BLOCK_SRAM 0xfffe7d00

u8 _initStack[1024] __attribute__((section(".bss.stack")));

static MCP_RVAL C2W_AHBMemFlush(MEM_WB_CLIENTS client);
static MCP_RVAL C2W_AHBMemRBInvalidate(AHM_RB_CLIENTS client);
static void *C2W_Memcpy128(void *dst, const void *src, u32 n);
static void *C2W_Memmv128(void *dst, void *src, u32 n);
static void *C2W_Memset32(void *dst, u32 val, u32 n);
static void C2W_DdrWriteSeqMemReg(u32 addr, u16 val);
static u16 C2W_DdrReadSeqMemReg(u32 addr);
static MCP_RVAL C2W_DdrWiiInit(C2W_RAM_DDR_CFG *ddrCfg);
static MCP_RVAL C2W_DdrWiiReInit(C2W_RAM_DDR_CFG *ddrCfg);
static u32 C2W_ReadDdrCfg(C2W_RAM_DDR_CFG *pCfg);
static MCP_RVAL C2W_StartPPC(void);
static MCP_RVAL C2W_InitLomem(u32 iosVersion);
static MCP_RVAL C2W_LaunchWiiIOS(u32 addr);

int main(void)
{
    MCP_RVAL myErrno;
    C2WBootInfo boot;
    C2WBin *images;
    void *addrMem0;
    C2W_RAM_DDR_CFG ddrCfg;
    u32 offset;
    u32 dolsize;
    u32 i;

    C2W_FinalizeCafe();

    C2W_AHBMemFlush(IOS_WB_IOD);
    C2W_AHBMemRBInvalidate(IOS_RB_AES);
    MCP_InvalidateICache();
    MCP_DisableICache();

    C2W_Memmv128(&boot, (void *)BOOT_INFO, sizeof(boot));

    C2W_Memmv128((void *)EEPROM_ADDR, boot.eeprom.paddr, boot.eeprom.size);
    boot.eeprom.paddr = (void *)EEPROM_ADDR;

#ifdef C2W_VC
    C2W_Memmv128((void *)VC_BLOCK_SRAM, (void *)VC_BLOCK, 0x200);

    if (memcmp((void *)HAI_PARAMS, "Hai", 4) == 0) {
        C2W_Memmv128((void *)HAI_PARAMS_SRAM, (void *)HAI_PARAMS, 0x1000);
    } else {
        C2W_Memset32((void *)HAI_PARAMS, 0, 0x400);
        C2W_Memset32((void *)HAI_PARAMS_SRAM, 0, 0x400);
    }
#endif

    // park whatever sits in mem1
    offset = 4;
    images = (C2WBin *)((u32)&boot + offset);
    addrMem0 = (void *)MEM0_BASE;
    for (i = 0; i < 5; i++) {
        if ((u32)images[i].paddr >= 0x1000 && (u32)images[i].paddr < 0x01000000) {
            if ((u32)addrMem0 + images[i].size > MEM0_LIMIT) {
                while (1) {
                    printf("[C2W:%s:%d] MEM0 Overflow\n", "main.c", MEM0_LINE);
                    MCP_CompatUDelay(1000000);
                }
            }
            C2W_Memmv128(addrMem0, images[i].paddr, images[i].size);
            images[i].paddr = addrMem0;
            addrMem0 = (void *)(((u32)((u8 *)addrMem0 + images[i].size) + 0xffff) & ~0xffff);
        }
    }

    MCP_HWSetMEM1MapCompatMode();

    C2W_Memmv128((void *)IOS_LOAD_ADDR, boot.ios.paddr, boot.ios.size);

    // font is mirrored every 512k
    C2W_Memcpy128((void *)0x00000000, boot.romfont.paddr, boot.romfont.size);
    C2W_Memcpy128((void *)0x00080000, boot.romfont.paddr, boot.romfont.size);
    C2W_Memcpy128((void *)0x00100000, boot.romfont.paddr, boot.romfont.size);
    C2W_Memmv128((void *)0x00180000, boot.romfont.paddr, boot.romfont.size);

    C2W_Memmv128((void *)BOOT_ADDR, boot.boot.paddr, (boot.boot.size + 31) & ~31);

    // optional dol, 32 byte header with the size
    if (boot.app.paddr != NULL && boot.app.size != 0) {
        dolsize = *(u32 *)boot.app.paddr;
        dolsize = (dolsize + 31) & ~31;
        if (dolsize != 0) {
            if (dolsize > APP_SPLIT) {
                C2W_Memmv128((void *)APP_ADDR2, (u8 *)boot.app.paddr + APP_SPLIT + 32, dolsize - APP_SPLIT);
                dolsize = APP_SPLIT;
            }
            C2W_Memmv128((void *)APP_ADDR, (u8 *)boot.app.paddr + 32, dolsize);
        }
    }

    C2W_ReadDdrCfg(&ddrCfg);

    MCP_HWSetMEM2SelfRefreshMode(3);
    MCP_HWResetAssert();
    MCP_HWSetCompatMemoryController();
    MCP_HWResetAssertAHMN();
    MCP_HWClockGating();
    MCP_HWClockUngatingGFX_VI();
    MCP_HWSetCompatMode();
    MCP_HWResetDeassertDI2SATAandVI();
    MCP_HWDMCUResetDeassert();
    MCP_HWClockGating_BIF();
    MCP_HWSetSysProt();
    MCP_HWSetAHBCompatMode();
    MCP_HWResetDeassertAHB();
    C2W_DdrWiiInit(&ddrCfg);
    MCP_CompatFlaSetting();
    MCP_HWResetDeassert();

    myErrno = C2W_DdrWiiReInit(&ddrCfg);
    if (myErrno != MCP_OK)
        return 0;

    MCP_HWSetSATACompatSetting();

    myErrno = C2W_StartPPC();
    if (myErrno != MCP_OK)
        return 0;

    myErrno = C2W_InitLomem(boot.iosVer);
    if (myErrno != MCP_OK)
        return 0;

    C2W_AHBMemFlush(IOS_WB_IOD);
    C2W_AHBMemRBInvalidate(IOS_RB_IOD);

    C2W_LaunchWiiIOS(IOS_RUN_ADDR);

    return 0;
}

static u32 C2W_ReadDdrCfg(C2W_RAM_DDR_CFG *pCfg)
{
    pCfg->ddr_seq_bl4 = C2W_DdrReadSeqMemReg(SEQ_BL4);
    pCfg->ddr_seq_trcdr = C2W_DdrReadSeqMemReg(SEQ_TRCDR);
    pCfg->ddr_seq_trcdw = C2W_DdrReadSeqMemReg(SEQ_TRCDW);
    pCfg->ddr_seq_trc = C2W_DdrReadSeqMemReg(SEQ_TRC);
    pCfg->ddr_seq_tcl = C2W_DdrReadSeqMemReg(SEQ_TCL);
    pCfg->ddr_seq_twl = C2W_DdrReadSeqMemReg(SEQ_TWL);
    pCfg->ddr_seq_rrl = C2W_DdrReadSeqMemReg(SEQ_RRL);
    pCfg->ddr_seq_trrd = C2W_DdrReadSeqMemReg(SEQ_TRRD);
    pCfg->ddr_seq_tfaw = C2W_DdrReadSeqMemReg(SEQ_TFAW);
    pCfg->ddr_seq_trfc = C2W_DdrReadSeqMemReg(SEQ_TRFC);
    pCfg->ddr_seq_trdwr = C2W_DdrReadSeqMemReg(SEQ_TRDWR);
    pCfg->ddr_seq_twrrd = C2W_DdrReadSeqMemReg(SEQ_TWRRD);
    pCfg->ddr_seq_tr2r = C2W_DdrReadSeqMemReg(SEQ_TR2R);
    pCfg->ddr_seq_rdpr = C2W_DdrReadSeqMemReg(SEQ_RDPR);
    pCfg->ddr_seq_wrpr = C2W_DdrReadSeqMemReg(SEQ_WRPR);
    pCfg->ddr_seq_bank4 = C2W_DdrReadSeqMemReg(SEQ_BANK4);
    pCfg->ddr_seq_qsoe0 = C2W_DdrReadSeqMemReg(SEQ_QSOE0);
    pCfg->ddr_seq_qsoe1 = C2W_DdrReadSeqMemReg(SEQ_QSOE1);
    pCfg->ddr_seq_qsoe2 = C2W_DdrReadSeqMemReg(SEQ_QSOE2);
    pCfg->ddr_seq_qsoe3 = C2W_DdrReadSeqMemReg(SEQ_QSOE3);
    pCfg->ddr_seq_ddr2 = C2W_DdrReadSeqMemReg(SEQ_DDR2);

    pCfg->ddr_seq_odton = C2W_DdrReadSeqMemReg(SEQ_ODTON);
    pCfg->ddr_seq_odtdyn = C2W_DdrReadSeqMemReg(SEQ_ODTDYN);
    pCfg->ddr_seq_odt0 = C2W_DdrReadSeqMemReg(SEQ_ODT0);
    pCfg->ddr_seq_odt1 = C2W_DdrReadSeqMemReg(SEQ_ODT1);
    pCfg->ddr_seq_recen0 = C2W_DdrReadSeqMemReg(SEQ_RECEN0);
    pCfg->ddr_seq_recen1 = C2W_DdrReadSeqMemReg(SEQ_RECEN1);
    pCfg->ddr_seq_idlest = C2W_DdrReadSeqMemReg(SEQ_IDLEST);
    pCfg->ddr_seq_nplrd = C2W_DdrReadSeqMemReg(SEQ_NPLRD);
    pCfg->ddr_seq_nplconf = C2W_DdrReadSeqMemReg(SEQ_NPLCONF);
    pCfg->ddr_seq_qsdef = C2W_DdrReadSeqMemReg(SEQ_QSDEF);

    pCfg->ddr_seq_str0 = C2W_DdrReadSeqMemReg(SEQ_STR0);
    pCfg->ddr_seq_str1 = C2W_DdrReadSeqMemReg(SEQ_STR1);
    pCfg->ddr_seq_str2 = C2W_DdrReadSeqMemReg(SEQ_STR2);
    pCfg->ddr_seq_str3 = C2W_DdrReadSeqMemReg(SEQ_STR3);
    pCfg->ddr_seq_apad0 = C2W_DdrReadSeqMemReg(SEQ_APAD0);
    pCfg->ddr_seq_apad1 = C2W_DdrReadSeqMemReg(SEQ_APAD1);
    pCfg->ddr_seq_ckpad0 = C2W_DdrReadSeqMemReg(SEQ_CKPAD0);
    pCfg->ddr_seq_ckpad1 = C2W_DdrReadSeqMemReg(SEQ_CKPAD1);
    pCfg->ddr_seq_cmdpad0 = C2W_DdrReadSeqMemReg(SEQ_CMDPAD0);
    pCfg->ddr_seq_cmdpad1 = C2W_DdrReadSeqMemReg(SEQ_CMDPAD1);
    pCfg->ddr_seq_dqpad0 = C2W_DdrReadSeqMemReg(SEQ_DQPAD0);
    pCfg->ddr_seq_dqpad1 = C2W_DdrReadSeqMemReg(SEQ_DQPAD1);
    pCfg->ddr_seq_qspad0 = C2W_DdrReadSeqMemReg(SEQ_QSPAD0);
    pCfg->ddr_seq_qspad1 = C2W_DdrReadSeqMemReg(SEQ_QSPAD1);

    pCfg->ddr_seq_madjl = C2W_DdrReadSeqMemReg(SEQ_MADJL);
    pCfg->ddr_seq_madjh = C2W_DdrReadSeqMemReg(SEQ_MADJH);
    pCfg->ddr_seq_sadj0l = C2W_DdrReadSeqMemReg(SEQ_SADJ0L);
    pCfg->ddr_seq_sadj0h = C2W_DdrReadSeqMemReg(SEQ_SADJ0H);
    pCfg->ddr_seq_sadj1l = C2W_DdrReadSeqMemReg(SEQ_SADJ1L);
    pCfg->ddr_seq_sadj1h = C2W_DdrReadSeqMemReg(SEQ_SADJ1H);

    pCfg->ddr_seq_pad0 = C2W_DdrReadSeqMemReg(SEQ_PAD0);
    pCfg->ddr_seq_pad1 = C2W_DdrReadSeqMemReg(SEQ_PAD1);

    return 0;
}

static MCP_RVAL C2W_InitLomem(u32 iosVersion)
{
    OSLoMem *m = (OSLoMem *)LOMEM_ADDR;

    C2W_Memset32((void *)LOMEM_CLEAR, 0, 0x100);

    m->napaSize = 0x01800000;
    m->napaSimSize = 0x01800000;
    m->napaSecureBoundary = 0x81800000;
    m->napaArenaLo = 0;
    m->napaArenaHi = 0x81800000;
    m->pad0 = 0xdeadbeef;
    m->ddrSize = 0x08000000;
    m->ddrSimSize = 0x08000000;
    m->ddrSecureBoundary = 0x97600000;
    m->ddrArenaLo = 0x90000800;
    m->ddrArenaHi = 0x975e0000;
    m->pad1 = 0xdeadbeef;
    m->ipcArenaLo = 0x975e0000;
    m->ipcArenaHi = 0x97600000;
    m->hollywoodRev = 0;
    m->pad2 = 0xdeadbeef;
    m->iosVersion = iosVersion;
    m->iosBuild = 0;
    m->diBufferLo = 0x97600000;
    m->diBufferHi = 0x97620000;
    m->pad3 = 0xdeadbeef;
    m->pad4 = 0xdeadbeef;
    m->ddrVendorId = 0;
    m->pad5 = 0xdeadbeef;
    m->syncAHBPI = 0;
    m->shutdown = 0;

    C2W_AHBMemFlush(IOS_WB_IOD);
    C2W_AHBMemRBInvalidate(IOS_RB_IOD);

    return MCP_OK;
}

static MCP_RVAL C2W_LaunchWiiIOS(u32 addr)
{
    BootOSImageHeader *hdr = (BootOSImageHeader *)addr;
    ExecFncType wiiIOS;

#ifdef PRO2VWII
    if (pro2vwii_patch(addr)) {
        // image changed, flush again
        C2W_AHBMemFlush(IOS_WB_IOD);
        C2W_AHBMemRBInvalidate(IOS_RB_IOD);
        C2W_AHBMemFlush(IOS_WB_IOD);
        C2W_AHBMemRBInvalidate(IOS_RB_IOD);
    }
#endif

    // ram is already up
    wiiIOS = (ExecFncType)(addr + hdr->hdrSize);
    hdr->ddrInit = 0;
    wiiIOS();
    while (1)
        ;

    return MCP_OK;
}

static void C2W_SetEspressoPLLConfigGPIO(BOOL state)
{
    u32 regval;

    regval = read32(LT_GPIO_OWNER);
    regval &= ~0x20;
    write32(LT_GPIO_OWNER, regval);
    regval = read32(LT_GPIO_ENABLE);
    regval |= 0x20;
    write32(LT_GPIO_ENABLE, regval);
    regval = read32(LT_GPIO_OUT);
    regval |= 0x20;
    write32(LT_GPIO_OUT, regval);

    regval = read32(LT_COMPAT_5B0);
    regval &= ~0x20;
    if (state)
        regval |= 0x20;
    write32(LT_COMPAT_5B0, regval);
}

static MCP_RVAL C2W_StartPPC(void)
{
    u32 regVal, ipcReg;
    MCP_RVAL myErrno = MCP_OK;

    regVal = read32(LT_COMPAT_640);
    regVal = (regVal & ~0x8) | 0x8;
    write32(LT_COMPAT_640, regVal);

    regVal = read32(LT_RESETS);
    regVal = (regVal & ~0x200) | 0x200;
    write32(LT_RESETS, regVal);

    C2W_SetEspressoPLLConfigGPIO(TRUE);
    MCP_CompatUDelay(20000);

    // release the ppc
    regVal = read32(LT_RESETS);
    regVal = (regVal & ~0x30) | 0x30;
    write32(LT_RESETS, regVal);
    MCP_CompatUDelay(20000);

    ipcReg = read32(LT_IPC_PPCCTRL);
    ipcReg &= ~0x30;
    write32(LT_IPC_PPCCTRL, ipcReg);

    return myErrno;
}

static void *C2W_Memcpy128(void *dst, const void *src, u32 n)
{
    const u32 *p;
    u32 *q;

    n /= 4;
    if (src > dst) {
        for (p = src, q = dst; n; n--)
            *q++ = *p++;
    } else {
        for (p = (const u32 *)src + n, q = (u32 *)dst + n; n; n--)
            *--q = *--p;
    }

    C2W_AHBMemFlush(IOS_WB_IOD);
    C2W_AHBMemRBInvalidate(IOS_RB_IOD);

    return dst;
}

// zeroes the source on the way
static void *C2W_Memmv128(void *dst, void *src, u32 n)
{
    u32 *p;
    u32 *q;

    n /= 4;
    if (src > dst) {
        for (p = src, q = dst; n; n--) {
            *q++ = *p;
            *p++ = 0;
        }
    } else {
        for (p = (u32 *)src + n, q = (u32 *)dst + n; n; n--) {
            *--q = *--p;
            *p = 0;
        }
    }

    C2W_AHBMemFlush(IOS_WB_IOD);
    C2W_AHBMemRBInvalidate(IOS_RB_IOD);

    return dst;
}

// n in words
static void *C2W_Memset32(void *dst, u32 val, u32 n)
{
    u32 *p = dst;

    for (; n; n--)
        *p++ = val;

    return dst;
}

static MCP_RVAL C2W_AHBMemFlush(MEM_WB_CLIENTS client)
{
    u16 ahmFlushMask;
    MCP_RVAL rval = MCP_OK;
    BOOL gotAck = FALSE;

    switch (client) {
    case IOS_WB_IOD:
        ahmFlushMask = 0x1;
        break;
    case IOS_WB_AIM:
    case IOS_WB_EHCI:
    case IOS_WB_EHC1:
    case IOS_WB_EHC2:
    case IOS_WB_SATA:
    case IOS_WB_DMAB:
        ahmFlushMask = 0x4;
        break;
    case IOS_WB_FLA:
    case IOS_WB_OHCI0:
    case IOS_WB_OHCI1:
    case IOS_WB_SD0:
    case IOS_WB_SD1:
    case IOS_WB_SD2:
    case IOS_WB_SD3:
    case IOS_WB_OHCI10:
    case IOS_WB_OHCI20:
    case IOS_WB_DMAC:
        ahmFlushMask = 0x8;
        break;
    case IOS_WB_AES:
    case IOS_WB_SHA:
    case IOS_WB_AESS:
    case IOS_WB_SHAS:
    case IOS_WB_DMAA:
        ahmFlushMask = 0x2;
        break;
    case IOS_WB_ALL:
        ahmFlushMask = 0xf;
        break;
    default:
        rval = MCP_ERROR_INVALID;
        goto out;
    }

    write16(MEM_FLUSH_MASK, ahmFlushMask);

    {
        s32 i;
        u16 ahmFlushAck;

        for (i = 0; i < 1000000; i++) {
            ahmFlushAck = read16(MEM_FLUSH_MASK);
            if ((ahmFlushAck & ahmFlushMask) == 0) {
                gotAck = TRUE;
                break;
            }
            MCP_CompatUDelay(1);
        }
    }

    if (!gotAck)
        rval = MCP_ERROR_TIMEOUT;

out:
    return rval;
}

static MCP_RVAL C2W_AHBMemRBInvalidate(AHM_RB_CLIENTS client)
{
    u32 amnRdbiMask;
    MCP_RVAL rval = MCP_OK;

    switch (client) {
    case IOS_RB_IOD:
        amnRdbiMask = 0x8000;
        break;
    case IOS_RB_IOI:
        amnRdbiMask = 0x4000;
        break;
    case IOS_RB_AIM:
        amnRdbiMask = 0x1;
        break;
    case IOS_RB_FLA:
        amnRdbiMask = 0x2;
        break;
    case IOS_RB_AES:
        amnRdbiMask = 0x4;
        break;
    case IOS_RB_SHA:
        amnRdbiMask = 0x8;
        break;
    case IOS_RB_EHCI:
        amnRdbiMask = 0x10;
        break;
    case IOS_RB_OHCI0:
        amnRdbiMask = 0x20;
        break;
    case IOS_RB_OHCI1:
        amnRdbiMask = 0x40;
        break;
    case IOS_RB_SD0:
        amnRdbiMask = 0x80;
        break;
    case IOS_RB_SD1:
        amnRdbiMask = 0x100;
        break;
    case IOS_RB_SD2:
        amnRdbiMask = 0x10000;
        break;
    case IOS_RB_SD3:
        amnRdbiMask = 0x20000;
        break;
    case IOS_RB_EHC1:
        amnRdbiMask = 0x40000;
        break;
    case IOS_RB_OHCI10:
        amnRdbiMask = 0x80000;
        break;
    case IOS_RB_EHC2:
        amnRdbiMask = 0x100000;
        break;
    case IOS_RB_OHCI20:
        amnRdbiMask = 0x200000;
        break;
    case IOS_RB_SATA:
        amnRdbiMask = 0x400000;
        break;
    case IOS_RB_AESS:
        amnRdbiMask = 0x800000;
        break;
    case IOS_RB_SHAS:
        amnRdbiMask = 0x1000000;
        break;
    default:
        rval = MCP_ERROR_INVALID;
        goto out;
    }

    write32(AHMN_RDBI_MASK, amnRdbiMask);

out:
    return rval;
}

static void C2W_DdrWriteSeqMemReg(u32 addr, u16 val)
{
    write16(MEM_SEQ_REG_ADDR, addr);
    write16(MEM_SEQ_REG_VAL, val);
}

static u16 C2W_DdrReadSeqMemReg(u32 addr)
{
    write16(MEM_SEQ_REG_ADDR, addr);
    return read16(MEM_SEQ_REG_VAL);
}

// up to 16 tries until the test pattern sticks
static MCP_RVAL C2W_DdrWiiReInit(C2W_RAM_DDR_CFG *ddrCfg)
{
    MCP_RVAL rval = MCP_OK;
    u32 *ptr;
    u32 rest;
    u32 counter = 0;

    while (counter < 16) {
        if (counter != 0) {
            MCP_HWSetMEM2SelfRefreshMode(2);
            C2W_DdrWiiInit(ddrCfg);
        }

        for (ptr = (u32 *)DDR_TEST_ADDR, rest = 256; rest; rest -= 2) {
            *ptr++ = 0x12345678;
            *ptr++ = 0x9abcdef0;
        }

        ptr = (u32 *)DDR_TEST_ADDR;
        rest = 256;
        while (rest) {
            if (*ptr++ != 0x12345678)
                break;
            rest--;
            if (*ptr++ != 0x9abcdef0)
                break;
            rest--;
        }

        if (rest == 0)
            break;
        counter++;
    }

    if (counter >= 16)
        rval = MCP_ERROR_TIMEOUT;
    return rval;
}

#define EXCMD(cmd, a, b, c)          \
    write16(MEM_ARB_EXCMD, cmd);     \
    write16(MEM_ARB_EXCTL, a);       \
    write16(MEM_ARB_EXCTL, b);       \
    write16(MEM_ARB_EXCTL, c)

static MCP_RVAL C2W_DdrWiiInit(C2W_RAM_DDR_CFG *ddrCfg)
{
    u32 MR0 = 0x1d70;
    u32 MR1 = 0x4040;
    u32 MR2 = 0x8018;
    u32 MR3 = 0xc000;

    write16(MEM_COMPAT, 4);
    read16(MEM_COMPAT);
    write16(MEM_COMPAT, 0);
    read16(MEM_COMPAT);

    C2W_DdrWriteSeqMemReg(SEQ_UNK4B, 0);
    C2W_DdrWriteSeqMemReg(SEQ_RSTB, 1);
    C2W_DdrWriteSeqMemReg(SEQ_CKEEN, 0);

    write16(MEM_REFRESH_FLAG, 0);

    // dll
    C2W_DdrWriteSeqMemReg(SEQ_MADJL, ddrCfg->ddr_seq_madjl);
    C2W_DdrWriteSeqMemReg(SEQ_MADJH, ddrCfg->ddr_seq_madjh);
    C2W_DdrWriteSeqMemReg(SEQ_SADJ0L, ddrCfg->ddr_seq_sadj0l);
    C2W_DdrWriteSeqMemReg(SEQ_SADJ0H, ddrCfg->ddr_seq_sadj0h);
    C2W_DdrWriteSeqMemReg(SEQ_SADJ1L, ddrCfg->ddr_seq_sadj1l);
    C2W_DdrWriteSeqMemReg(SEQ_SADJ1H, ddrCfg->ddr_seq_sadj1h);

    // pads
    C2W_DdrWriteSeqMemReg(SEQ_PAD1, ddrCfg->ddr_seq_pad1 | 0xc00);
    MCP_CompatUDelay(2);
    C2W_DdrWriteSeqMemReg(SEQ_PAD1, ddrCfg->ddr_seq_pad1 | 0x400);
    MCP_CompatUDelay(2);
    C2W_DdrWriteSeqMemReg(SEQ_PAD1, ddrCfg->ddr_seq_pad1);
    C2W_DdrWriteSeqMemReg(SEQ_PAD0, ddrCfg->ddr_seq_pad0);

    read16(MEM_SEQ_REG_VAL);
    read16(MEM_SEQ0_REG_VAL);
    MCP_CompatUDelay(2);

    C2W_DdrWriteSeqMemReg(SEQ_UNK4B, 0);

    // arbiter
    write16(MEM_SEQRD_HWM, 6);
    write16(MEM_SEQWR_HWM, 12);
    write16(MEM_SEQCMD_HWM, 24);
    write16(MEM_ARB_MAXWR, 6);
    write16(MEM_ARB_MINRD, 0);
    write16(MEM_ARB_MISC, 5);
    write16(MEM_ARB_EXADDR, 0);

    write16(MEM_CPUAHM_WR_T, 5);
    write16(MEM_DMAAHM_WR_T, 5);
    write16(MEM_DMAAHM0_WR_T, 5);
    write16(MEM_DMAAHM1_WR_T, 5);
    write16(MEM_PI_WR_T, 4);
    write16(MEM_PE_WR_T, 5);
    write16(MEM_IO_WR_T, 5);
    write16(MEM_DSP_WR_T, 5);
    write16(MEM_ACC_WR_T, 5);

    write16(MEM_RDPR_PI, 16);

    // 128 mb layout
    write16(MEM_ROWSEL, 0x01ff);
    write16(MEM_BANKSEL, 0x0fff);
    write16(MEM_RANKSEL, 7);
    C2W_DdrWriteSeqMemReg(SEQ_RANK2, 0);

    write16(MEM_COLSEL, 7);
    write16(MEM_ARB_210, 3);
    write16(MEM_ARB_212, 4);
    write16(MEM_ARB_214, 2);

    // timings
    C2W_DdrWriteSeqMemReg(SEQ_TCL, ddrCfg->ddr_seq_tcl);
    C2W_DdrWriteSeqMemReg(SEQ_TWL, ddrCfg->ddr_seq_twl);
    C2W_DdrWriteSeqMemReg(SEQ_TRFC, ddrCfg->ddr_seq_trfc);
    C2W_DdrWriteSeqMemReg(SEQ_TRCDW, ddrCfg->ddr_seq_trcdw);
    C2W_DdrWriteSeqMemReg(SEQ_TRCDR, ddrCfg->ddr_seq_trcdr);
    C2W_DdrWriteSeqMemReg(SEQ_QSOE0, ddrCfg->ddr_seq_qsoe0);
    C2W_DdrWriteSeqMemReg(SEQ_QSOE1, ddrCfg->ddr_seq_qsoe1);
    C2W_DdrWriteSeqMemReg(SEQ_ODT0, ddrCfg->ddr_seq_odt0);
    C2W_DdrWriteSeqMemReg(SEQ_ODT1, ddrCfg->ddr_seq_odt1);
    C2W_DdrWriteSeqMemReg(SEQ_RRL, ddrCfg->ddr_seq_rrl);
    C2W_DdrWriteSeqMemReg(SEQ_NPLRD, ddrCfg->ddr_seq_nplrd);
    C2W_DdrWriteSeqMemReg(SEQ_TRDWR, ddrCfg->ddr_seq_trdwr);
    C2W_DdrWriteSeqMemReg(SEQ_TWRRD, ddrCfg->ddr_seq_twrrd);
    C2W_DdrWriteSeqMemReg(SEQ_TRC, ddrCfg->ddr_seq_trc);
    C2W_DdrWriteSeqMemReg(SEQ_RDPR, ddrCfg->ddr_seq_rdpr);
    C2W_DdrWriteSeqMemReg(SEQ_WRPR, ddrCfg->ddr_seq_wrpr);
    C2W_DdrWriteSeqMemReg(SEQ_TRRD, ddrCfg->ddr_seq_trrd);
    C2W_DdrWriteSeqMemReg(SEQ_TFAW, ddrCfg->ddr_seq_tfaw);
    C2W_DdrWriteSeqMemReg(SEQ_TR2R, ddrCfg->ddr_seq_tr2r);

    C2W_DdrWriteSeqMemReg(SEQ_RECEN0, ddrCfg->ddr_seq_recen0);
    C2W_DdrWriteSeqMemReg(SEQ_RECEN1, ddrCfg->ddr_seq_recen1);
    C2W_DdrWriteSeqMemReg(SEQ_IDLEST, ddrCfg->ddr_seq_idlest);
    C2W_DdrWriteSeqMemReg(SEQ_QSOE2, ddrCfg->ddr_seq_qsoe2);
    C2W_DdrWriteSeqMemReg(SEQ_QSOE3, ddrCfg->ddr_seq_qsoe3);

    C2W_DdrWriteSeqMemReg(SEQ_ODTDYN, ddrCfg->ddr_seq_odtdyn);
    C2W_DdrWriteSeqMemReg(SEQ_ODTON, ddrCfg->ddr_seq_odton);

    C2W_DdrWriteSeqMemReg(SEQ_NPLCONF, ddrCfg->ddr_seq_nplconf);
    C2W_DdrWriteSeqMemReg(SEQ_BANK4, ddrCfg->ddr_seq_bank4);

    C2W_DdrWriteSeqMemReg(SEQ_QSDEF, ddrCfg->ddr_seq_qsdef);
    C2W_DdrWriteSeqMemReg(SEQ_STR0, ddrCfg->ddr_seq_str0);
    C2W_DdrWriteSeqMemReg(SEQ_STR1, ddrCfg->ddr_seq_str1);
    C2W_DdrWriteSeqMemReg(SEQ_STR2, ddrCfg->ddr_seq_str2);
    C2W_DdrWriteSeqMemReg(SEQ_STR3, ddrCfg->ddr_seq_str3);

    C2W_DdrWriteSeqMemReg(SEQ_APAD0, ddrCfg->ddr_seq_apad0);
    C2W_DdrWriteSeqMemReg(SEQ_APAD1, ddrCfg->ddr_seq_apad1);
    C2W_DdrWriteSeqMemReg(SEQ_CKPAD0, ddrCfg->ddr_seq_ckpad0);
    C2W_DdrWriteSeqMemReg(SEQ_CKPAD1, ddrCfg->ddr_seq_ckpad1);
    C2W_DdrWriteSeqMemReg(SEQ_CMDPAD0, ddrCfg->ddr_seq_cmdpad0);
    C2W_DdrWriteSeqMemReg(SEQ_CMDPAD1, ddrCfg->ddr_seq_cmdpad1);
    C2W_DdrWriteSeqMemReg(SEQ_DQPAD0, ddrCfg->ddr_seq_dqpad0);
    C2W_DdrWriteSeqMemReg(SEQ_DQPAD1, ddrCfg->ddr_seq_dqpad1);
    C2W_DdrWriteSeqMemReg(SEQ_QSPAD0, ddrCfg->ddr_seq_qspad0);
    C2W_DdrWriteSeqMemReg(SEQ_QSPAD1, ddrCfg->ddr_seq_qspad1);

    C2W_DdrWriteSeqMemReg(SEQ_BL4, ddrCfg->ddr_seq_bl4);
    C2W_DdrWriteSeqMemReg(SEQ_DDR2, ddrCfg->ddr_seq_ddr2);

    C2W_DdrWriteSeqMemReg(SEQ_UNK4B, 0);
    C2W_DdrWriteSeqMemReg(SEQ_CKEEN, 1);
    MCP_CompatUDelay(2);

    // mode registers, both ranks
    EXCMD(MR2, 0x22, 0x23, 0x22);
    write16(MEM_ARB_EXCTL, 0x24);
    write16(MEM_ARB_EXCTL, 0x25);
    write16(MEM_ARB_EXCTL, 0x24);
    MCP_CompatUDelay(10);

    EXCMD(MR3, 0x22, 0x23, 0x22);
    write16(MEM_ARB_EXCTL, 0x24);
    write16(MEM_ARB_EXCTL, 0x25);
    write16(MEM_ARB_EXCTL, 0x24);
    MCP_CompatUDelay(10);

    EXCMD(MR1, 0x22, 0x23, 0x22);
    write16(MEM_ARB_EXCTL, 0x24);
    write16(MEM_ARB_EXCTL, 0x25);
    write16(MEM_ARB_EXCTL, 0x24);
    MCP_CompatUDelay(10);

    EXCMD(MR0, 0x22, 0x23, 0x22);
    write16(MEM_ARB_EXCTL, 0x24);
    write16(MEM_ARB_EXCTL, 0x25);
    write16(MEM_ARB_EXCTL, 0x24);
    MCP_CompatUDelay(10);

    // zq calibration
    EXCMD(0xffff, 0x10, 0x11, 0x10);
    MCP_CompatUDelay(2);

    // precharge, then refresh twice
    EXCMD(0xffff, 0x20, 0x21, 0x20);
    EXCMD(0xffff, 2, 3, 2);
    EXCMD(0xffff, 2, 3, 2);

    write16(MEM_REFRESH_FLAG, 0x3b2);
    write16(MEM_WRMUX, 0x0eff);

    return MCP_OK;
}
