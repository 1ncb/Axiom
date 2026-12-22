# Axiom — Phase S spike S1: Piglet probe build.
#
# Derived from the OpenOrbis PS4 Toolchain v0.5.4 sample:
#   samples/piglet/Makefile (libs, EXTRAFLAGS, fself paid/authinfo)
#   samples/hello_world/Makefile (packaging steps, same as the root Makefile)
# The target triple, compile flags, linker script, crt object, fself flags and
# the packaging steps below are copied from those samples. Do not hand-edit.
#
# The PAID and AUTHINFO pair is the piglet sample's verbatim pair (a GPU-using
# app); hello_world's paid value is kept only for the non-GPU main app.

# ---------------------------------------------------------------------------
# Package metadata
# ---------------------------------------------------------------------------
# TITLE_ID must match [A-Z]{4}[0-9]{5} (CUSA00000-style): BGFT rejects any
# pkg whose content-id title segment breaks that pattern with
# CE-32957-6 / SCE_BGFT_ERROR_INVALID_CONTENTID (verified attempt 3, 2026-12-22:
# AXIM00S01 was refused three times; AXIM00001 and the sample's BREW00083
# install fine). Spike IDs therefore use AXIS0nnnn: S1 = AXIS00001.
TITLE       := Axiom S1 Piglet Probe
VERSION     := 0.01
TITLE_ID    := AXIS00001
CONTENT_ID  := IV0000-AXIS00001_00-SPIKES1000000000

# Libraries linked into the ELF.
LIBS        := -lc -lkernel -lc++ -lSceSysmodule -lSceSystemService -lScePigletv2VSH -lScePrecompiledShaders

# Additional compile flags (piglet sample).
EXTRAFLAGS  := -fexceptions -fcxx-exceptions

AUTHINFO    := "000000000000000000000000001C004000FF000000000080000000000000000000000000000000000000008000400040000000000000008000000000000000080040FFFF000000F000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"

# ---------------------------------------------------------------------------
# Toolchain root and host tools
# ---------------------------------------------------------------------------
TOOLCHAIN   := $(OO_PS4_TOOLCHAIN)
SCESYS_SRC  := $(TOOLCHAIN)/samples/hello_world

UNAME_S     := $(shell uname -s)

ifeq ($(UNAME_S),Linux)
	CC      := clang
	CCX     := clang++
	LD      := ld.lld
	CDIR    := linux
endif
ifeq ($(UNAME_S),Darwin)
	CC      := /usr/local/opt/llvm/bin/clang
	CCX     := /usr/local/opt/llvm/bin/clang++
	LD      := /usr/local/opt/llvm/bin/ld.lld
	CDIR    := macos
endif

TOOLS       = $(TOOLCHAIN)/bin/$(CDIR)

# Same PkgTool.Core workaround as the root Makefile (SPIKES S6).
PKGTOOL     = DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 $(TOOLS)/PkgTool.Core

# ---------------------------------------------------------------------------
# Output directories
# ---------------------------------------------------------------------------
INTDIR      := build/obj
OUTDIR      := build

# ---------------------------------------------------------------------------
# Sources (the probe's .cpp lives in this directory next to the Makefile)
# ---------------------------------------------------------------------------
CPPFILES    := $(wildcard *.cpp)
OBJS        := $(patsubst %.cpp, $(INTDIR)/%.o, $(CPPFILES))

# ---------------------------------------------------------------------------
# Flags copied verbatim from the piglet/hello_world samples. The one addition
# is -I../../src so the probe can include the shared logging header
# src/axiom_log.h from the repo root (project logging rules).
# ---------------------------------------------------------------------------
SRCINC      := -I$(abspath ../../src)
CFLAGS      := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -c $(EXTRAFLAGS) -isysroot $(TOOLCHAIN) -isystem $(TOOLCHAIN)/include
CXXFLAGS    := $(CFLAGS) -isystem $(TOOLCHAIN)/include/c++/v1 $(SRCINC)
LDFLAGS     := -m elf_x86_64 -pie --script $(TOOLCHAIN)/link.x --eh-frame-hdr -L$(TOOLCHAIN)/lib $(LIBS) $(TOOLCHAIN)/lib/crt1.o

# ---------------------------------------------------------------------------
# Packaging inputs (copied from the toolchain sample at build time; never
# committed — same policy as the root Makefile).
# ---------------------------------------------------------------------------
ifeq ($(wildcard $(SCESYS_SRC)/sce_sys/icon0.png),)
$(error hello_world sample packaging assets not found under $(SCESYS_SRC); is OO_PS4_TOOLCHAIN set to the extracted toolchain root?)
endif

$(shell test -d sce_sys/about || mkdir -p sce_sys/about)
$(shell test -d sce_module || mkdir -p sce_module)
$(shell test -f sce_sys/icon0.png || cp $(SCESYS_SRC)/sce_sys/icon0.png sce_sys/icon0.png)
$(shell test -f sce_sys/about/right.sprx || cp $(SCESYS_SRC)/sce_sys/about/right.sprx sce_sys/about/right.sprx)
$(shell for f in $(SCESYS_SRC)/sce_module/*.prx; do test -f sce_module/$$(basename $$f) || cp $$f sce_module/; done)

LIBMODULES  := $(wildcard sce_module/*)

_unused     := $(shell mkdir -p $(INTDIR) $(OUTDIR))

# ---------------------------------------------------------------------------
# Build rules
# ---------------------------------------------------------------------------
all: $(OUTDIR)/eboot.bin $(OUTDIR)/$(CONTENT_ID).pkg

$(OUTDIR)/$(CONTENT_ID).pkg: $(CONTENT_ID).pkg
	mv $< $@

$(CONTENT_ID).pkg: pkg.gp4
	$(PKGTOOL) pkg_build $< .

pkg.gp4: eboot.bin sce_sys/param.sfo sce_sys/icon0.png sce_sys/about/right.sprx $(LIBMODULES)
	$(TOOLS)/create-gp4 -out $@ --content-id=$(CONTENT_ID) --files "$^"

sce_sys/param.sfo: Makefile
	$(PKGTOOL) sfo_new $@
	$(PKGTOOL) sfo_setentry $@ APP_TYPE --type Integer --maxsize 4 --value 1
	$(PKGTOOL) sfo_setentry $@ APP_VER --type Utf8 --maxsize 8 --value '$(VERSION)'
	$(PKGTOOL) sfo_setentry $@ ATTRIBUTE --type Integer --maxsize 4 --value 0
	$(PKGTOOL) sfo_setentry $@ CATEGORY --type Utf8 --maxsize 4 --value 'gd'
	$(PKGTOOL) sfo_setentry $@ CONTENT_ID --type Utf8 --maxsize 48 --value '$(CONTENT_ID)'
	$(PKGTOOL) sfo_setentry $@ DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
	$(PKGTOOL) sfo_setentry $@ SYSTEM_VER --type Integer --maxsize 4 --value 0
	$(PKGTOOL) sfo_setentry $@ TITLE --type Utf8 --maxsize 128 --value '$(TITLE)'
	$(PKGTOOL) sfo_setentry $@ TITLE_ID --type Utf8 --maxsize 12 --value '$(TITLE_ID)'
	$(PKGTOOL) sfo_setentry $@ VERSION --type Utf8 --maxsize 8 --value '$(VERSION)'

eboot.bin: $(OBJS)
	$(LD) $(OBJS) -o $(INTDIR)/spike_s1.elf $(LDFLAGS)
	$(TOOLS)/create-fself -in=$(INTDIR)/spike_s1.elf -out=$(INTDIR)/spike_s1.oelf --eboot "eboot.bin" --paid 0x3800000000000035 --authinfo $(AUTHINFO)

$(OUTDIR)/eboot.bin: eboot.bin
	cp $< $@

$(INTDIR)/%.o: %.cpp
	$(CCX) $(CXXFLAGS) -o $@ $<

clean:
	rm -rf $(OUTDIR) eboot.bin pkg.gp4 $(CONTENT_ID).pkg sce_sys/param.sfo
	rm -rf sce_sys/icon0.png sce_sys/about sce_module

.PHONY: all clean
