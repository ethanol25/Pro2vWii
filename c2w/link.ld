OUTPUT_FORMAT("elf32-bigarm")
OUTPUT_ARCH(arm)
ENTRY(_start)

/* nintendo's layout, overflow goes to free */
MEMORY {
	init(rx)       : ORIGIN = 0xffff0000, LENGTH = 0x100
	text1(rx)      : ORIGIN = 0xffff0100, LENGTH = DRV_TEXT - 0xffff0100
	drv_text(rx)   : ORIGIN = DRV_TEXT, LENGTH = TEXT2 - DRV_TEXT
	text2(rx)      : ORIGIN = TEXT2, LENGTH = RODATA - TEXT2
	rodata(r)      : ORIGIN = RODATA, LENGTH = DRV_RODATA - RODATA
	drv_rodata(r)  : ORIGIN = DRV_RODATA, LENGTH = DRV_DATA - DRV_RODATA
	drv_data(rw)   : ORIGIN = DRV_DATA, LENGTH = __bss_start - DRV_DATA
	bss(rw)        : ORIGIN = __bss_start, LENGTH = __bss_end - __bss_start
	free(rwx)      : ORIGIN = FREE, LENGTH = FREE_END - FREE
}
__stack_top = __bss_end;

SECTIONS {
	.init : { *(.init) } > init
	.text1 : {
		*hw_config.o(.text.writeSeqMemReg) *hw_config.o(.text.writeSeq0MemReg)
		*hw_finalize_cafe.o(.text.*)
		*main.o(.text.*)
		*boot_stubs.o(.text)
	} > text1
	.drv.text : { *(.drv.text) } > drv_text
	.text2 : {
		*hw_config.o(.text.*)
		*boot_stubs.o(.text.lowpower)
	} > text2
	/* device names first */
	.rodata1 : { *hw_finalize_cafe.o(.rodata) *main.o(.rodata) } > rodata
	.drv.rodata : { *(.drv.rodata) } > drv_rodata
	.drv.data : { *(.drv.data) } > drv_data
	.stack __bss_end - 1024 (NOLOAD) : { *(.bss.stack) } > bss
	.free : {
		*(.text .text.* .rodata .rodata.* .data .data.* .bss .bss.pro2vwii COMMON)
		. = ALIGN(4);
	} > free

	/DISCARD/ : { *(.drv.names) *(.comment) *(.ARM.attributes) *(.note*) }
}
