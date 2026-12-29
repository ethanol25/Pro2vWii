# pro2vwii.wps
#   make [IMAGES=folder] [WUPS_ROOT=...] [LIBS_ROOT=...]
#     IMAGES      c2w_wii.img, c2w_vc.img and remotes.img
#     LIBS_ROOT   more include/ and lib/ folders
# require wups wut wiiu-curl libfunctionpatcher libmocha libcurlwrapper libnotifications
.SUFFIXES:

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitpro")
endif

TOPDIR    ?= $(CURDIR)
WUPS_ROOT ?= $(DEVKITPRO)/wups
include $(WUPS_ROOT)/share/wups_rules

TARGET := pro2vwii
BUILD  := build
IMAGES ?= $(TOPDIR)/../build/images

CFLAGS   := -Ofast $(MACHDEP) -Wall -Wextra -ffunction-sections $(INCLUDE) -D__WIIU__ -D__WUT__
CXXFLAGS := $(CFLAGS) -std=gnu++20
ASFLAGS  := $(ARCH)
LDFLAGS  := $(ARCH) $(RPXSPECS) -Wl,-Map,$(notdir $*.map) $(WUPSSPECS)
LIBS     := -lfunctionpatcher -lcurlwrapper -lnotifications -lwups -lmocha -lwut
LIBDIRS  := $(LIBS_ROOT) $(PORTLIBS) $(WUPS_ROOT) $(WUT_ROOT) $(WUT_ROOT)/usr

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT  := $(CURDIR)/$(TARGET)
export TOPDIR  := $(CURDIR)
export IMAGES  := $(abspath $(IMAGES))
export VPATH   := $(CURDIR)/src $(IMAGES)
export DEPSDIR := $(CURDIR)/$(BUILD)
export LD      := $(CXX)
export OFILES_BIN := c2w_wii.img.o c2w_vc.img.o remotes.img.o
export HFILES_BIN := c2w_wii_img.h c2w_vc_img.h remotes_img.h
export OFILES_SRC := $(patsubst %.cpp,%.o,$(notdir $(wildcard src/*.cpp)))
export OFILES     := $(OFILES_BIN) $(OFILES_SRC)
export INCLUDE    := -I$(CURDIR)/src $(foreach dir,$(LIBDIRS),-I$(dir)/include) -I$(CURDIR)/$(BUILD)
export LIBPATHS   := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)

.PHONY: all
all:
	@mkdir -p $(BUILD)
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

else

.PHONY: all
all: $(OUTPUT).wps

$(OUTPUT).wps: $(OUTPUT).elf
$(OUTPUT).elf: $(OFILES)
$(OFILES_SRC): $(HFILES_BIN)

%.img.o %_img.h: %.img
	@echo $(notdir $<)
	@$(bin2o)

-include $(OFILES:.o=.d)

endif
