#ifndef C2W_H
#define C2W_H

#include "types.h"

// ahb write buffer clients
typedef enum {
    IOS_WB_IOD, IOS_WB_AIM, IOS_WB_FLA, IOS_WB_AES, IOS_WB_SHA, IOS_WB_EHCI,
    IOS_WB_OHCI0, IOS_WB_OHCI1, IOS_WB_SD0, IOS_WB_SD1, IOS_WB_SD2, IOS_WB_SD3,
    IOS_WB_EHC1, IOS_WB_OHCI10, IOS_WB_EHC2, IOS_WB_OHCI20, IOS_WB_SATA,
    IOS_WB_AESS, IOS_WB_SHAS, IOS_WB_DMAA, IOS_WB_DMAB, IOS_WB_DMAC,
    IOS_WB_ALL
} MEM_WB_CLIENTS;

// ahb read buffer clients
typedef enum {
    IOS_RB_IOD, IOS_RB_IOI, IOS_RB_AIM, IOS_RB_FLA, IOS_RB_AES, IOS_RB_SHA,
    IOS_RB_EHCI, IOS_RB_OHCI0, IOS_RB_OHCI1, IOS_RB_SD0, IOS_RB_SD1, IOS_RB_SD2,
    IOS_RB_SD3, IOS_RB_EHC1, IOS_RB_OHCI10, IOS_RB_EHC2, IOS_RB_OHCI20,
    IOS_RB_SATA, IOS_RB_AESS, IOS_RB_SHAS
} AHM_RB_CLIENTS;

typedef struct {
    u32 hdrSize;
    u32 loaderSize;
    u32 imageSize;
    u32 ddrInit;
    u8 pad[240];
} BootOSImageHeader;

typedef struct {
    u32 size;
    void *paddr;
} C2WBin;

// left at 0x1000 by mcp
typedef struct {
    u32 iosVer;
    C2WBin eeprom;
    C2WBin romfont;
    C2WBin ios;
    C2WBin boot;
    C2WBin app;
} C2WBootInfo;

// wii low memory at 0x3100
typedef struct {
    u32 napaSize;
    u32 napaSimSize;
    u32 napaSecureBoundary;
    u32 napaArenaLo;
    u32 napaArenaHi;
    u32 pad0;
    u32 ddrSize;
    u32 ddrSimSize;
    u32 ddrSecureBoundary;
    u32 ddrArenaLo;
    u32 ddrArenaHi;
    u32 pad1;
    u32 ipcArenaLo;
    u32 ipcArenaHi;
    u32 hollywoodRev;
    u32 pad2;
    u32 iosVersion;
    u32 iosBuild;
    u32 diBufferLo;
    u32 diBufferHi;
    u32 pad3;
    u32 pad4;
    u32 ddrVendorId;
    u32 pad5;
    u32 syncAHBPI;
    u32 shutdown;
} OSLoMem;

typedef void (*ExecFncType)(void);

typedef struct {
    u16 ddr_seq_bl4;
    u16 ddr_seq_trcdr;
    u16 ddr_seq_trcdw;
    u16 ddr_seq_trc;
    u16 ddr_seq_tcl;
    u16 ddr_seq_twl;
    u16 ddr_seq_rrl;
    u16 ddr_seq_trrd;
    u16 ddr_seq_tfaw;
    u16 ddr_seq_trfc;
    u16 ddr_seq_trdwr;
    u16 ddr_seq_twrrd;
    u16 ddr_seq_tr2r;
    u16 ddr_seq_rdpr;
    u16 ddr_seq_wrpr;
    u16 ddr_seq_bank4;
    u16 ddr_seq_qsoe0;
    u16 ddr_seq_qsoe1;
    u16 ddr_seq_qsoe2;
    u16 ddr_seq_qsoe3;
    u16 ddr_seq_ddr2;
    u16 ddr_seq_odton;
    u16 ddr_seq_odtdyn;
    u16 ddr_seq_odt0;
    u16 ddr_seq_odt1;
    u16 ddr_seq_recen0;
    u16 ddr_seq_recen1;
    u16 ddr_seq_idlest;
    u16 ddr_seq_nplrd;
    u16 ddr_seq_nplconf;
    u16 ddr_seq_qsdef;
    u16 ddr_seq_str0;
    u16 ddr_seq_str1;
    u16 ddr_seq_str2;
    u16 ddr_seq_str3;
    u16 ddr_seq_apad0;
    u16 ddr_seq_apad1;
    u16 ddr_seq_ckpad0;
    u16 ddr_seq_ckpad1;
    u16 ddr_seq_cmdpad0;
    u16 ddr_seq_cmdpad1;
    u16 ddr_seq_dqpad0;
    u16 ddr_seq_dqpad1;
    u16 ddr_seq_qspad0;
    u16 ddr_seq_qspad1;
    u16 ddr_seq_madjl;
    u16 ddr_seq_madjh;
    u16 ddr_seq_sadj0l;
    u16 ddr_seq_sadj0h;
    u16 ddr_seq_sadj1l;
    u16 ddr_seq_sadj1h;
    u16 ddr_seq_pad0;
    u16 ddr_seq_pad1;
} __attribute__((packed)) C2W_RAM_DDR_CFG;

#endif
