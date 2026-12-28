// register pokes for the switch to wii mode

#include "latte.h"
#include "mcp_hw.h"

// virtual console version keeps a few more things running
#ifdef C2W_VC
#define AHMN_RESET_BITS 0x403e
#define CLOCKGATE_BITS 0xe7e
#else
#define AHMN_RESET_BITS 0x4c3f
#define CLOCKGATE_BITS 0xf7f
#endif

// read, modify, write
#define RMW(addr, mask, bits)       \
    reg = read32(addr);             \
    reg = (reg & ~(mask)) | (bits); \
    write32(addr, reg)

#define CLR(addr, mask) \
    reg = read32(addr); \
    reg &= ~(mask);     \
    write32(addr, reg)

#define SET(addr, bits) \
    reg = read32(addr); \
    reg |= (bits);      \
    write32(addr, reg)

static MCP_RVAL reg_indir_access(u32 reg_sp_sel, u32 tileid, u32 offset)
{
    write32(LT_ABIF_ADDR, offset | (tileid << 30));
    return MCP_OK;
}

// gpu register access through abif
static MCP_RVAL reg_indir_rd_modif_wr(u32 addr, u32 wr_data, u32 size_val, u32 shift_val, u32 post_wr_read, u32 tile_id)
{
    u32 rd_data;
    u32 valid_bits;
    u32 valid_bit_positions;
    u32 rd_data_valid;
    u32 modif_write;
    MCP_RVAL ret_value = MCP_OK;

    valid_bits = (1 << size_val) - 1;
    valid_bit_positions = valid_bits << shift_val;

    reg_indir_access(0, tile_id, addr);

    rd_data = read32(LT_ABIF_DATA);
    rd_data_valid = (size_val == 32) ? 0 : (rd_data & ~valid_bit_positions);
    modif_write = rd_data_valid | (wr_data << shift_val);
    write32(LT_ABIF_DATA, modif_write);

    if (post_wr_read == 1)
        read32(LT_ABIF_DATA);

    return ret_value;
}

static MCP_RVAL set_reset_gpu7_blocks(void)
{
    // grbm, srbm
    reg_indir_rd_modif_wr(0x8020, 0xffffffff, 32, 0, 1, 3);
    reg_indir_rd_modif_wr(0x0e60, 0xffffffdb, 32, 0, 0, 3);
    return MCP_OK;
}

static MCP_RVAL MCP_AssertResetAHBSubsystem(BOOL assert)
{
    s32 reg;

    reg = read32(LT_AHB_RESETS);
    reg = (reg & ~0x2) | (assert == 0 ? 0x2 : 0);
    reg = (reg & ~0x4) | (assert == 0 ? 0x4 : 0);
    reg = (reg & ~0x8) | (assert == 0 ? 0x8 : 0);
    reg = (reg & ~0x20) | (assert == 0 ? 0x20 : 0);
    reg = (reg & ~0x80u) | (assert == 0 ? 0x80u : 0);
    reg = (reg & ~0x200) | (assert == 0 ? 0x200 : 0);
    reg = (reg & ~0x4000) | (assert == 0 ? 0x4000 : 0);
    write32(LT_AHB_RESETS, reg);
    return MCP_OK;
}

static MCP_RVAL MCP_AssertResetAHM(BOOL assert)
{
    s32 reg;

    reg = read32(LT_AHB_RESETS);
    reg = (reg & ~0x40) | (assert == 0 ? 0x40 : 0);
    write32(LT_AHB_RESETS, reg);
    return MCP_OK;
}

static MCP_RVAL MCP_AssertResetSupportBlocks(BOOL assert)
{
    s32 reg;

    reg = read32(LT_AHB_RESETS);
    reg = (reg & ~0x8000) | (assert == 0 ? 0x8000 : 0);
    reg = (reg & ~0x2000) | (assert == 0 ? 0x2000 : 0);
    reg = (reg & ~0x1000) | (assert == 0 ? 0x1000 : 0);
    write32(LT_AHB_RESETS, reg);
    return MCP_OK;
}

static MCP_RVAL flaControllerReset(void)
{
    MCP_RVAL myErrno = MCP_OK;
    s32 flampIndex;

    write32(NAND_CFG, 0xcb3e0e7f);
    write32(NAND_DMA_CTRL, 0);
    while ((s32)read32(NAND_DMA_CTRL) < 0)
        ;
    write32(NAND_DMA_CTRL, 0);

    for (flampIndex = 0; flampIndex < 8; flampIndex++) {
        u32 mpOffset = flampIndex * 24;

        write32(NAND_BANKS + 0x00 + mpOffset, 0);
        write32(NAND_BANKS + 0x04 + mpOffset, 0);
        write32(NAND_BANKS + 0x08 + mpOffset, 0);
        write32(NAND_BANKS + 0x0c + mpOffset, 0);
        write32(NAND_BANKS + 0x10 + mpOffset, 0);
        write32(NAND_BANKS + 0x14 + mpOffset, 0);
    }

    write32(NAND_CTRL, 0);
    while ((s32)read32(NAND_CTRL) < 0)
        ;
    write32(NAND_CTRL, 0);

    write32(NAND_CFG, 0x743e3eff);
    write32(NAND_BANK_CTRL, 1);

    return myErrno;
}

static void writeDDRMemReg(u32 index, u16 data)
{
    ((volatile u16 *)MEM_COMPAT)[index] = data;
}

void writeSeqMemReg(u32 index, u16 data)
{
    write16(MEM_SEQ_REG_ADDR, index);
    write16(MEM_SEQ_REG_VAL, data);
}

void writeSeq0MemReg(u32 index, u16 data)
{
    write16(MEM_SEQ0_REG_ADDR, index);
    write16(MEM_SEQ0_REG_VAL, data);
}

void MCP_CompatUDelay(u32 us)
{
    u32 uticks;
    u32 start, end;
    s32 sticks;

    // about 1.94 ticks per us
    uticks = us + (us >> 1) + (us >> 2) + (us >> 3) + (us >> 4);
    sticks = uticks;
    if (sticks < 0)
        sticks = 0x7fffffff;
    start = read32(LT_TIMER);

    do {
        end = read32(LT_TIMER);
        if (end >= start)
            sticks -= end - start;
        else
            sticks -= 0xffffffff - start + end;
        start = end;
    } while (sticks > 0);
}

void MCP_HWResetAssert(void)
{
    u32 reg;

    CLR(LT_RESETS, 0x200);
    set_reset_gpu7_blocks();
    CLR(LT_RESETS, 0x3000);
    CLR(LT_RESETS, 0x400000);
    CLR(VI2_RESET_404, 0x80000002);
    CLR(LT_RESETS_AHMN, 0x100);
    CLR(LT_RESETS, 0x400);
    CLR(LT_RESETS, 0xdc000);
    CLR(LT_RESETS_AHMN, AHMN_RESET_BITS);

    MCP_AssertResetAHM(TRUE);
    MCP_AssertResetAHBSubsystem(TRUE);
    MCP_AssertResetSupportBlocks(TRUE);
}

void MCP_HWResetAssertAHMN(void)
{
    u32 reg;

    CLR(LT_RESETS_AHMN, 0x40);
}

void MCP_HWClockGating(void)
{
    u32 reg;

    reg_indir_rd_modif_wr(0x898, 0xffff0041, 32, 0, 0, 0);
    reg_indir_rd_modif_wr(0x7d8, 0x70000000, 32, 0, 0, 0);
    reg_indir_rd_modif_wr(0x700, 0x80000000, 32, 0, 0, 0);
    reg_indir_rd_modif_wr(0x644, 0x00000200, 32, 0, 0, 0);
    MCP_CompatUDelay(10000);

    CLR(LT_CLOCKGATE_COMPAT, CLOCKGATE_BITS);
}

void MCP_HWClockGating_BIF(void)
{
    reg_indir_rd_modif_wr(0x898, 0x1, 32, 0, 0, 0);
}

void MCP_HWSetCompatMemoryController(void)
{
    u32 reg;
    u16 val;

    write32(LT_COMPAT_188, 0);

    write16(MEM_EDRAM_REG_ADDR, 13);
    val = read16(MEM_EDRAM_REG_VAL);
    val = (val & 0xff00) | 0x2;
    write16(MEM_EDRAM_REG_VAL, val);
    MCP_CompatUDelay(350);

    // memory reset pulse
    CLR(LT_RESETS, 0x800);
    RMW(LT_COMPAT_5B0, 0xc00, 0x400);
    RMW(LT_RESETS, 0x800, 0x800);
    MCP_CompatUDelay(1);

    write32(LT_COMPAT_188, 0);
    write16(MEM_GDDR_026, 0x2);
    MCP_CompatUDelay(350);
    write16(MEM_GDDR_026, 0x40);
}

void MCP_HWSetPLL(void)
{
}

void MCP_HWResetDeassertDI2SATAandVI(void)
{
    u32 reg;

    RMW(LT_RESETS_AHMN, 0x100, 0x100);
    RMW(LT_RESETS, 0x100000, 0x100000);
}

MCP_RVAL MCP_HWResetDeassertAHB(void)
{
    MCP_AssertResetSupportBlocks(FALSE);
    MCP_AssertResetAHBSubsystem(FALSE);
    return MCP_AssertResetAHM(FALSE);
}

void MCP_HWSetCompatMode(void)
{
    u32 reg;

#ifdef C2W_VC
    RMW(LT_COMPAT_664, 0x3, 0x1);
#endif

    reg = read32(LT_COMPAT_5B0);
    reg = (reg & ~0xf) | 0xc;
    reg = (reg & ~0x200) | 0x200;
    reg = (reg & ~0x1d0) | 0x40;
    reg = (reg & ~0x20) | 0x20;
    write32(LT_COMPAT_5B0, reg);

    CLR(LT_COMPAT_250, 0x1);

    SET(LT_GPIO_ENABLE, 0x20000000);
    SET(LT_GPIO_DIR, 0x20000000);
    SET(LT_GPIO_OUT, 0x20000000);
#ifdef C2W_VC
    CLR(LT_GPIOE_DIR, 0xc000);
    SET(LT_GPIOE_OUT, 0xc000);
#endif
    SET(LT_GPIO_OWNER, 0xc000);
    SET(LT_GPIOE_DIR, 0xc000);

    RMW(LT_COMPAT_5C0, 0x8000000f, 0x8000000c);
    RMW(LT_COMPAT_5B0, 0x200, 0x200);

    reg = read32(LT_COMPAT_5B4);
#ifdef C2W_VC
    reg &= ~0x1000;
    reg = (reg & ~0x3c) | 0xc;
#else
    reg = (reg & ~0x2c) | 0x2c;
    reg = (reg & ~0x1000) | 0x1000;
    reg &= ~0x10;
#endif
    write32(LT_COMPAT_5B4, reg);

    RMW(LT_COMPAT_5B8, 0xe0, 0xe0);
    RMW(LT_COMPAT_180, 0x180, 0x100);
    RMW(LT_COMPAT_5B8, 0x18, 0x18);
}

void MCP_HWSetAHBCompatMode(void)
{
    u32 reg;

    RMW(LT_COMPAT_5B4, 0x3, 0x1);
}

void MCP_HWDMCUResetDeassert(void)
{
    u32 reg;

    write32(LT_ABIF_ADDR, 0xc0005800);
    CLR(LT_ABIF_DATA, 0x1);
}

void MCP_HWSetSysProt(void)
{
    u32 reg;

    reg = read32(LT_SYSPROT);
    reg = (reg & 0x7fe00000) | 0x99;
    write32(LT_SYSPROT, reg);
}

void MCP_HWClockUngatingGFX_VI(void)
{
    u32 reg;

    reg = read32(LT_CLOCKGATE);
    reg = (reg & ~0x400000) | 0x400000;
    reg = (reg & ~0x4000) | 0x4000;
    write32(LT_CLOCKGATE, reg);
}

void MCP_CompatFlaSetting(void)
{
    flaControllerReset();
}

void MCP_HWResetDeassert(void)
{
    u32 reg;

    RMW(LT_RESETS, 0xdc000, 0xdc000);
    RMW(LT_RESETS, 0x400000, 0x400000);
    RMW(LT_RESETS, 0x3000, 0x3000);
}

void MCP_HWSetSATACompatSetting(void)
{
    u32 reg;

    CLR(LT_RESETS, 0x400);
    RMW(LT_RESETS, 0x400, 0x400);
    SET(SATA_COMPAT_28, 0x2000);
}

void MCP_HWSetMEM1MapCompatMode(void)
{
    u16 val;

    val = read16(MEM_MEM1_MAP);
    val = (val & ~0x3) | 0x3;
    write16(MEM_MEM1_MAP, val);
}

// bit 0 = first sequencer, bit 1 = second
void MCP_HWSetMEM2SelfRefreshMode(u32 mode)
{
    writeDDRMemReg(0x13, 0);
    MCP_CompatUDelay(50);

    if (mode & 1) {
        writeSeqMemReg(SEQ_CKEEN, 1);
        writeSeqMemReg(SEQ_CKEDYN, 0);
        writeSeqMemReg(SEQ_CKESR, 1);
    }
    if (mode & 2) {
        writeSeq0MemReg(SEQ_CKEEN, 1);
        writeSeq0MemReg(SEQ_CKEDYN, 0);
        writeSeq0MemReg(SEQ_CKESR, 1);
    }
}
