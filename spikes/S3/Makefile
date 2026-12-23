# Axiom - Phase S spike S3: TLS and C++ probe (host side).
#
# Builds the Orbis host probe (spike_s3.cpp) and packages it. The guest
# Android .so is NOT built here - it needs the NDK and is built by
# spikes/S3/CMakeLists.txt in CI (job s3-tls), then passed in:
#
#   make -C spikes/S3 GUEST_SO=/path/to/libaxiom_s3_guest.so
#
# The guest .so is embedded into the eboot as a byte array (tools/bin2c.py),
# so the resulting .pkg is self-contained - one file to install on the console.
#
# Derived from the OpenOrbis v0.5.4 samples/hello_world Makefile (compile
# flags, linker script, crt object, fself flags, packaging steps). Do not
# hand-edit those; re-diff against the sample if the toolchain changes.

# ---------------------------------------------------------------------------
# Package metadata
# ---------------------------------------------------------------------------
# TITLE_ID must match [A-Z]{4}[0-9]{5} (CE-32957-6 lesson, SPIKES S1):
# S1 = AXIS00001, S1v = AXIS00002, S3 = AXIS00003.
TITLE       := Axiom S3 TLS C++ Probe
VERSION     := 0.01
TITLE_ID    := AXIS00003
CONTENT_ID  := IV0000-AXIS00003_00-TLSANDCPP0000000

# Same non-GPU library set as the main app (S3 does no graphics).
LIBS        := -lc -lkernel -lc++

# Path to the NDK-built guest library (required).
GUEST_SO    ?= build/guest/libaxiom_s3_guest.so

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
GENDIR      := build/gen

# ---------------------------------------------------------------------------
# Sources
# ---------------------------------------------------------------------------
CPPFILES    := spike_s3.cpp
LOADER_SRC  := ../../src/loader.cpp
LOADER_OBJ  := $(INTDIR)/loader.o
OBJS        := $(patsubst %.cpp, $(INTDIR)/%.o, $(CPPFILES)) $(LOADER_OBJ)
GUEST_HDR   := $(GENDIR)/guest_blob.h

# ---------------------------------------------------------------------------
# Flags (hello_world sample) + repo include paths
# ---------------------------------------------------------------------------
SRCINC      := -I$(abspath ../../src) -I$(abspath $(GENDIR))
CFLAGS      := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -c -isysroot $(TOOLCHAIN) -isystem $(TOOLCHAIN)/include
CXXFLAGS    := $(CFLAGS) -DAXIOM_ORBIS=1 -isystem $(TOOLCHAIN)/include/c++/v1 $(SRCINC)
LDFLAGS     := -m elf_x86_64 -pie --script $(TOOLCHAIN)/link.x --eh-frame-hdr -L$(TOOLCHAIN)/lib $(LIBS) $(TOOLCHAIN)/lib/crt1.o

# ---------------------------------------------------------------------------
# Packaging inputs (copied from the toolchain sample at build time)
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

_unused     := $(shell mkdir -p $(INTDIR) $(OUTDIR) $(GENDIR))

# ---------------------------------------------------------------------------
# Build rules
# ---------------------------------------------------------------------------
all: $(OUTDIR)/eboot.bin $(OUTDIR)/$(CONTENT_ID).pkg

# The guest .so is a build input, never committed (it is an Android binary).
$(GUEST_SO):
	@echo "ERROR: guest library '$@' not found." >&2
	@echo "Build it with the NDK first (see spikes/S3/CMakeLists.txt), then:" >&2
	@echo "  make -C spikes/S3 GUEST_SO=<path>/libaxiom_s3_guest.so" >&2
	@exit 1

$(GUEST_HDR): $(GUEST_SO) ../../tools/bin2c.py
	python3 ../../tools/bin2c.py axiom_s3_guest_so $(GUEST_SO) $@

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
	$(LD) $(OBJS) -o $(INTDIR)/spike_s3.elf $(LDFLAGS)
	$(TOOLS)/create-fself -in=$(INTDIR)/spike_s3.elf -out=$(INTDIR)/spike_s3.oelf --eboot "eboot.bin" --paid 0x3800000000000011

$(OUTDIR)/eboot.bin: eboot.bin
	cp $< $@

$(INTDIR)/%.o: %.cpp $(GUEST_HDR)
	$(CCX) $(CXXFLAGS) -o $@ $<

$(LOADER_OBJ): $(LOADER_SRC) ../../src/loader.h
	$(CCX) $(CXXFLAGS) -o $@ $(LOADER_SRC)

clean:
	rm -rf $(OUTDIR) eboot.bin pkg.gp4 $(CONTENT_ID).pkg sce_sys/param.sfo
	rm -rf sce_sys/icon0.png sce_sys/about sce_module

.PHONY: all clean
