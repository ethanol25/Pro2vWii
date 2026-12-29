# pro2vwii.wps from source
#   make           everything
#   make check     c2w without the patch = nintendo's file
#   make gcc | driver | images | plugin
#
# needs devkitARM, devkitPPC, wut, wups, wiiu-curl, openssl, xz
#   libmocha, libfunctionpatcher, libcurlwrapper, libnotifications
# in original/, from your own wii u
#   c2w-osv0.img   slc:/title/00050010/10004000/code/c2w.img
#   c2w-osv1.img   slc:/title/00050010/10004001/code/c2w.img
#   c2w.key        aes key, 32 hex digits
# paths for your pc go in config.mk

SHELL := /bin/bash
.SHELLFLAGS := -eo pipefail -c
.DELETE_ON_ERROR:
.SECONDARY:
-include config.mk

ORIGINAL ?= original
GCC411   ?= build/gcc411/obj/gcc
PREFIX   ?= $(DEVKITARM)/bin/arm-none-eabi-
O        := build

all: plugin

# nintendo's compiler
gcc: $(GCC411)/xgcc
$(GCC411)/xgcc:
	tools/build-gcc411.sh $(patsubst %/obj/gcc,%,$(GCC411))

driver:
	+@$(MAKE) --no-print-directory -C driver PREFIX=$(PREFIX) OUT=$(CURDIR)/$(O)/driver
$(O)/driver/%/driver.elf: driver ;

images: $(O)/images/c2w_wii.img $(O)/images/c2w_vc.img $(O)/images/remotes.img

plugin: images
	+@$(MAKE) --no-print-directory -C plugin IMAGES=$(CURDIR)/$(O)/images
	@cp plugin/pro2vwii.wps $(O)/ && echo "$(O)/pro2vwii.wps is done"

check: $(O)/stock/wii/c2w.img $(O)/stock/vc/c2w.img
	@cmp $(O)/stock/wii/c2w.img $(ORIGINAL)/$(wii_IMG).img && cmp $(O)/stock/vc/c2w.img $(ORIGINAL)/$(vc_IMG).img
	@echo "same as nintendo's"

.PHONY: all gcc driver images plugin check

# wii = wii mode, vc = virtual console

wii_IMG := c2w-osv0
wii_SUM := 19829882473d6aa06936b72aab947c340d58c3d23e2eb8b00ec5f3c04735d47d
wii_ELF := 0x5c4
wii_LD  := DRV_TEXT=0xffff1600 TEXT2=0xffff5574 RODATA=0xffff5cbc DRV_RODATA=0xffff5dc4 DRV_DATA=0xffff6860 \
           __bss_start=0xffff73a0 __bss_end=0xffff77bc FREE=0xffff77c0 FREE_END=0x100000000
# call that starts the bluetooth module
wii_CALL := 0x138b2378

vc_IMG := c2w-osv1
vc_SUM := 530bcd94f21f393038ac1d6f554a9747f442f8fdb4a3d502a719a1546afb4daf
vc_ELF := 0x604
# last 4 kb = game settings
vc_LD  := DRV_TEXT=0xffff1694 TEXT2=0xffff5718 RODATA=0xffff5e80 DRV_RODATA=0xffff5f8c DRV_DATA=0xffff6b08 \
          __bss_start=0xffff7678 __bss_end=0xffff7a94 FREE=0xffff7aa0 FREE_END=0xfffff000
vc_CALL := 0x138b2196
vc_DEFS := -DC2W_VC
vc_ASDEFS := --defsym C2W_VC=1

# address of a layout name
at = $(patsubst $(2)=%,%,$(filter $(2)=%,$($(1)_LD)))
KEY = $(shell cat $(ORIGINAL)/c2w.key)
CBC := openssl enc -aes-128-cbc -nopad -iv 00000000000000000000000000000000

# not decompiled, cut out of the original
CALLED := bspMinimalInstall bspDelay bspSMCInstall bspWrite bspRead
LIBC   := printf sys_lib_init memcpy memmove memset memcmp strncmp strnlen \
          __udivsi3 __umodsi3 __udivdi3 __umoddi3 __div0

$(O)/original/%.elf: $(ORIGINAL)/c2w.key
	@mkdir -p $(@D)
	@echo "$($*_SUM)  $(ORIGINAL)/$($*_IMG).img" | sha256sum -c --quiet
	@tail -c +513 $(ORIGINAL)/$($*_IMG).img | $(CBC) -d -K $(KEY) > $(@:.elf=.dec)
	@tail -c +$$(($($*_ELF) + 1)) $(@:.elf=.dec) > $@

# flat code starts at 0x8000 in the elf
cut = tail -c +$$(($(2) - 0xffff0000 + 0x8001)) $< | head -c $$(($(3) - $(2))) > $(@D)/$(1)
$(O)/original/%/drv.ok: $(O)/original/%.elf
	@mkdir -p $(@D)
	@$(call cut,drv_text.bin,$(call at,$*,DRV_TEXT),$(call at,$*,TEXT2)) || [ $$? = 141 ]
	@$(call cut,drv_names.bin,$(call at,$*,RODATA),$(call at,$*,RODATA) + 0x60) || [ $$? = 141 ]
	@$(call cut,drv_rodata.bin,$(call at,$*,DRV_RODATA),$(call at,$*,DRV_DATA)) || [ $$? = 141 ]
	@$(call cut,drv_data.bin,$(call at,$*,DRV_DATA),$(call at,$*,__bss_start)) || [ $$? = 141 ]
	@$(PREFIX)nm $< | awk -v want="$(CALLED:%=__%_from_arm) $(LIBC)" 'BEGIN { n = split(want, w); for (i in w) k[w[i]] = 1 } \
	    $$3 in k { s = $$3; if (sub(/_from_arm$$/, "", s)) sub(/^__/, "", s); print s " = 0x" $$1 ";"; c++ } \
	    END { if (c != n) exit 1 }' > $(@D)/names.ld
	@touch $@

# packed driver

XZ := xz --format=raw --lzma1=preset=9e,lc=1,lp=1,pb=1,dict=64KiB,nice=273
sym = $$(printf '0x%x' $$((0x$$($(PREFIX)nm $< | awk '$$3 == "$(1)" { print $$1 }') $(2))))

$(O)/patched/%/gen/pro2vwii_cfg.h: $(O)/driver/%/driver.elf
	@mkdir -p $(@D)
	@$(PREFIX)objcopy -O binary -j .text -j .rodata $< $(@D)/seg0.bin
	@$(PREFIX)objcopy -O binary -j .data $< $(@D)/seg1.bin
	@# clean .data behind the code
	@cat $(@D)/seg1.bin >> $(@D)/seg0.bin
	@size=$$(stat -c %s $(@D)/seg0.bin); [ $$size -le $$(($(call sym,DRIVER_DATA,) - $(call sym,DRIVER_CODE,))) -a $$((size % 4)) = 0 ] || { echo "driver is too big"; exit 1; }
	@$(XZ) -c $(@D)/seg0.bin > $(@D)/seg0.lzma
	@# thumb bl to our start
	@set -e; size=$$(stat -c %s $(@D)/seg0.bin); boot=$(call sym,pro2vwii_oh1_bootstrap,& ~1); \
	off=$$(((boot - ($($*_CALL) + 4)) & 0x1ffffff)); s=$$((off >> 24)); \
	{ echo "SEG0_SIZE $$size"; echo "SEG0_MEMSZ $$size"; \
	  echo "SEG0_SUM $$(od -An -v -tu4 --endian=big -w4 $(@D)/seg0.bin | awk '{ s = (s + $$1) % 4294967296 } END { printf "%.0f", s }')"; \
	  echo "LZMA_LC 1"; echo "LZMA_LP 1"; echo "LZMA_PB 1"; \
	  echo "RECV_HOOK_THUMB $(call sym,OH1_IOS_ReceiveMessage_hook,| 1)"; \
	  echo "REPLY_HOOK_THUMB $(call sym,OH1_IOS_ResourceReply_hook,| 1)"; \
	  if [ $* = wii ]; then echo "RELOAD $(call sym,pro2vwii_reload,)"; else echo "RELAUNCH_THUMB $(call sym,pro2vwii_vc_relaunch,| 1)"; fi; \
	  echo "BOOTSTRAP_BL $$(((0xf000 | s << 10 | (off >> 12 & 0x3ff)) << 16 | 0xd000 | ((off >> 23 & 1) ^ s ^ 1) << 13 | ((off >> 22 & 1) ^ s ^ 1) << 11 | (off >> 1 & 0x7ff)))"; \
	  echo "SEG0_VADDR $(call sym,DRIVER_CODE,)"; echo "SEG0_PADDR $(call sym,DRIVER_CODE,)"; echo "SEG0_FLAGS 0xf00005"; \
	  echo "SEG1_VADDR $(call sym,DRIVER_DATA,)"; echo "SEG1_PADDR $(call sym,DRIVER_DATA,)"; echo "SEG1_FLAGS 0xf00006"; \
	  echo "SEG1_MEMSZ $$(($(call sym,__bss_end,) - $(call sym,DRIVER_DATA,)))"; } > $(@D)/cfg
	@awk '{ print "#define PRO2_" $$1 " " $$2 ($$1 ~ /LZMA/ ? "" : "u") }' $(@D)/cfg > $@
	@awk '{ print ".equ PRO2_" $$1 ", " $$2 }' $(@D)/cfg > $(@D)/pro2vwii_cfg.inc

# c2w, stock = nintendo's, patched = ours

CFLAGS  := -O2 -mbig-endian -mcpu=arm1026ej-s -mthumb-interwork -msoft-float -fno-builtin -std=gnu99 -ffunction-sections
ASFLAGS := -mbig-endian -mcpu=arm926ej-s -mthumb-interwork
OBJS    := start boot_stubs drivers hw_config hw_finalize_cafe main
patched_OBJS   := kernel_hook patch payload
patched_DEFS   := -DPRO2VWII
patched_ASDEFS := --defsym SMALL=1

# kind, version
define c2w
$(1)/$(2)_DIR := $(O)/$(1)/$(2)
$(1)/$(2)_GEN := $(if $(filter patched,$(1)),$(O)/$(1)/$(2)/gen/pro2vwii_cfg.h)
$(1)/$(2)_OBJ := $(addprefix $(O)/$(1)/$(2)/,$(addsuffix .o,$(OBJS) $($(1)_OBJS)))

$(O)/$(1)/$(2)/%.s: c2w/%.c $(wildcard c2w/*.h c2w/include/*.h c2w/patch/*.h) $(GCC411)/xgcc $$($(1)/$(2)_GEN)
	@mkdir -p $$(@D)
	@echo "  $(1) $(2) $$(<F)"
	@$(GCC411)/xgcc -B$(GCC411)/ -nostdinc -Ic2w/include -Ic2w -I$$(@D)/gen $(CFLAGS) $($(1)_DEFS) $($(2)_DEFS) -S -o $$@ $$<
$(O)/$(1)/$(2)/%.s: c2w/patch/%.c $(wildcard c2w/include/*.h c2w/patch/*.h) $(GCC411)/xgcc $$($(1)/$(2)_GEN)
	@mkdir -p $$(@D)
	@echo "  $(1) $(2) $$(<F)"
	@$(GCC411)/xgcc -B$(GCC411)/ -nostdinc -Ic2w/include -Ic2w -I$$(@D)/gen $(CFLAGS) -Os -mthumb $($(1)_DEFS) $($(2)_DEFS) -S -o $$@ $$<
$(O)/$(1)/$(2)/%.o: $(O)/$(1)/$(2)/%.s
	@$(PREFIX)as $(ASFLAGS) -o $$@ $$<
$(O)/$(1)/$(2)/%.o: c2w/%.S $(O)/original/$(2)/drv.ok
	@mkdir -p $$(@D)
	@$(PREFIX)as $(ASFLAGS) $($(1)_ASDEFS) $($(2)_ASDEFS) -I$(O)/original/$(2) -o $$@ $$<
$(O)/$(1)/$(2)/%.o: c2w/patch/%.S $$($(1)/$(2)_GEN)
	@$(PREFIX)as $(ASFLAGS) $($(1)_ASDEFS) $($(2)_ASDEFS) -I$$(@D)/gen -o $$@ $$<

$(O)/$(1)/$(2)/linked.elf: $$($(1)/$(2)_OBJ) c2w/link.ld $(O)/original/$(2)/drv.ok
	@$(PREFIX)ld -EB --no-warn-rwx-segments --no-warn-mismatch --enable-non-contiguous-regions -T c2w/link.ld \
	    $(addprefix --defsym=,$($(2)_LD)) $(O)/original/$(2)/names.ld -Map $$(@D)/c2w.map -o $$@ $$($(1)/$(2)_OBJ)
endef
$(foreach k,stock patched,$(foreach v,wii vc,$(eval $(call c2w,$(k),$(v)))))

# into the original elf, then encrypted
v = $(notdir $*)
be32 = printf "$$(printf '\\x%02x' $$(($(1) >> 24 & 255)) $$(($(1) >> 16 & 255)) $$(($(1) >> 8 & 255)) $$(($(1) & 255)))"
$(O)/%/c2w.elf: $(O)/%/linked.elf
	@$(PREFIX)objcopy -O binary $< $(@D)/code.bin
	@cmp -n 0x60 -i $$(($(call at,$v,RODATA) - 0xffff0000)):0 $(@D)/code.bin $(O)/original/$v/drv_names.bin \
	    || { echo "device names moved"; exit 1; }
	@old=$(O)/original/$v.elf; size=$$(stat -c %s $(@D)/code.bin); bss=$$(($(call at,$v,__bss_end) - 0xffff0000)); \
	{ head -c 68 $$old; $(call be32,size); $(call be32,(size > bss ? size : bss)); head -c 32768 $$old | tail -c +77; \
	  cat $(@D)/code.bin; tail -c +$$((32768 + size + 1)) $$old; } > $@; \
	[ $$(stat -c %s $@) = $$(stat -c %s $$old) ]; \
	echo "$*: $$(($(call at,$v,FREE_END) - 0xffff0000 - (size > bss ? size : bss))) bytes left"

$(O)/%/c2w.img: $(O)/%/c2w.elf
	@{ head -c 512 $(ORIGINAL)/$($v_IMG).img; { head -c $$(($($v_ELF))) $(O)/original/$v.dec; cat $<; } | $(CBC) -K $(KEY); } > $@

$(O)/images/c2w_%.img: $(O)/patched/%/c2w.img
	@mkdir -p $(@D)
	@cp $< $@

# fake remotes, runs in mcp
$(O)/images/remotes.img: plugin/iosu/remotes.S
	@mkdir -p $(@D)
	@$(PREFIX)as -mbig-endian -mcpu=arm926ej-s -o $(@D)/remotes.o $<
	@$(PREFIX)ld -EB -e 0 -Ttext=0x05052c4c -o $(@D)/remotes.elf $(@D)/remotes.o
	@$(PREFIX)objcopy -O binary $(@D)/remotes.elf $@
