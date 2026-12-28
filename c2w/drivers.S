@ board drivers and libc

    .section .drv.text, "ax"
    .incbin "drv_text.bin"
    .section .drv.rodata, "a"
    .incbin "drv_rodata.bin"
    .section .drv.data, "aw"
    .incbin "drv_data.bin"
    @ shared strings, big layout only
    .section .drv.names, "a"
    .incbin "drv_names.bin"
