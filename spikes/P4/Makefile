# Axiom - Phase 4 spike P4: fake JavaVM/JNIEnv bring-up (host side).
#
# Builds the Orbis harness (spike_p4.cpp + loader + shims + fake JNI + CPU
# audit + signal guard) and packages it. The Roblox libraries are NOT part of
# the pkg: the harness reads them from /data/axiom/lib/ on the console.
#
#   make -C spikes/P4
#
# Derived from the OpenOrbis v0.5.4 samples/hello_world Makefile.

TITLE       := Axiom P4 JNI Bringup
VERSION     := 0.01
TITLE_ID    := AXIS00005
CONTENT_ID  := IV0000-AXIS00005_00-JNIBRINGUP000000

LIBS        := -lc -lkernel -lc++ -lSceNet -lSceSysmodule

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
PKGTOOL     = DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 $(TOOLS)/PkgTool.Core

INTDIR      := build/obj
OUTDIR      := build
GENDIR      := build/gen

CPPFILES    := spike_p4.cpp
CORE_SRCS   := ../../src/loader.cpp ../../src/cpu_features.cpp ../../src/signal_guard.cpp ../../src/android/fake_jni.cpp
SHIM_SRCS   := $(wildcard ../../src/shims/*.cpp)

CORE_OBJS   := $(INTDIR)/loader.o $(INTDIR)/cpu_features.o $(INTDIR)/signal_guard.o $(INTDIR)/fake_jni.o
SHIM_OBJS   := $(patsubst ../../src/shims/%.cpp, $(INTDIR)/shim_%.o, $(SHIM_SRCS))
OBJS        := $(patsubst %.cpp, $(INTDIR)/%.o, $(CPPFILES)) $(CORE_OBJS) $(SHIM_OBJS)

SRCINC      := -I$(abspath ../../src) -I$(abspath ../../src/shims) -I$(abspath ../../src/android) -I$(abspath $(GENDIR))
CFLAGS      := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -c -isysroot $(TOOLCHAIN) -isystem $(TOOLCHAIN)/include
CXXFLAGS    := $(CFLAGS) -std=c++17 -D_GNU_SOURCE -DAXIOM_ORBIS=1 -isystem $(TOOLCHAIN)/include/c++/v1 $(SRCINC)
LDFLAGS     := -m elf_x86_64 -pie --script $(TOOLCHAIN)/link.x --eh-frame-hdr -L$(TOOLCHAIN)/lib $(LIBS) $(TOOLCHAIN)/lib/crt1.o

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
	$(LD) $(OBJS) -o $(INTDIR)/spike_p4.elf $(LDFLAGS)
	$(TOOLS)/create-fself -in=$(INTDIR)/spike_p4.elf -out=$(INTDIR)/spike_p4.oelf --eboot "eboot.bin" --paid 0x3800000000000011

$(OUTDIR)/eboot.bin: eboot.bin
	cp $< $@

$(INTDIR)/%.o: %.cpp
	$(CCX) $(CXXFLAGS) -o $@ $<

$(INTDIR)/loader.o: ../../src/loader.cpp ../../src/loader.h
	$(CCX) $(CXXFLAGS) -o $@ $<
$(INTDIR)/cpu_features.o: ../../src/cpu_features.cpp ../../src/cpu_features.h
	$(CCX) $(CXXFLAGS) -o $@ $<
$(INTDIR)/signal_guard.o: ../../src/signal_guard.cpp ../../src/signal_guard.h
	$(CCX) $(CXXFLAGS) -o $@ $<
$(INTDIR)/fake_jni.o: ../../src/android/fake_jni.cpp ../../src/android/fake_jni.h ../../src/android/jni.h
	$(CCX) $(CXXFLAGS) -o $@ $<

$(INTDIR)/shim_%.o: ../../src/shims/%.cpp
	$(CCX) $(CXXFLAGS) -o $@ $<

clean:
	rm -rf $(OUTDIR) eboot.bin pkg.gp4 $(CONTENT_ID).pkg sce_sys/param.sfo
	rm -rf sce_sys/icon0.png sce_sys/about sce_module

.PHONY: all clean
