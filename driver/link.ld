OUTPUT_FORMAT("elf32-bigarm")
OUTPUT_ARCH(arm)
ENTRY(pro2vwii_oh1_bootstrap)

/* room inside the ios */
MEMORY {
	exe(rx)  : ORIGIN = DRIVER_CODE, LENGTH = DRIVER_DATA - DRIVER_CODE
	data(rw) : ORIGIN = DRIVER_DATA, LENGTH = 0xE000
}

SECTIONS {
	.text : {
		*(.text .text.*)
		*(.glue_7 .glue_7t)
		. = ALIGN(4);
	} > exe

	.rodata : {
		*(.rodata .rodata.*)
		. = ALIGN(4);
		__code_end = .;
	} > exe

	.data : {
		__data_start = .;
		*(.data .data.*)
		. = ALIGN(4);
		__data_end = .;
	} > data

	.bss (NOLOAD) : {
		*(.bss .bss.*)
		*(COMMON)
		. = ALIGN(4);
		__bss_end = .;
	} > data
}
