# SH4CC SON5H on-device tools for Toybox: sh4cc.edl, shlink.edl, asmsh.edl and edlrt.obj.
# The compiler and linker are first built for the PC, then the compiler builds the tools.
#   make [OUT=directory] [HOSTCC=gcc]
OUT ?= build
HOSTCC ?= cc
HOSTFLAGS = -O2 -w -fsigned-char
HOSTDIR = $(OUT)/host
SOURCES = sh4cc.c $(wildcard src/*) asm/sh4enc.c asm/elf.c rt/host.h
TOOLS = $(OUT)/sh4cc.edl $(OUT)/shlink.edl $(OUT)/asmsh.edl $(OUT)/edlrt.obj

all: $(TOOLS)

$(HOSTDIR)/sh4cc: $(SOURCES)
	@mkdir -p $(HOSTDIR)
	$(HOSTCC) $(HOSTFLAGS) sh4cc.c -o $@
$(HOSTDIR)/shlink: shlink.c asm/elf.c rt/host.h
	@mkdir -p $(HOSTDIR)
	$(HOSTCC) $(HOSTFLAGS) shlink.c -o $@

$(OUT)/edlrt.obj: rt/edlrt.c $(HOSTDIR)/sh4cc
	$(HOSTDIR)/sh4cc rt/edlrt.c -o $@
$(HOSTDIR)/sh4cc.obj: $(SOURCES) $(HOSTDIR)/sh4cc
	$(HOSTDIR)/sh4cc sh4cc.c -o $@
$(HOSTDIR)/shlink.obj: shlink.c asm/elf.c rt/host.h $(HOSTDIR)/sh4cc
	$(HOSTDIR)/sh4cc shlink.c -o $@
$(HOSTDIR)/asmsh.obj: asm/asmsh_lite.c asm/sh4enc.c asm/elf.c rt/host.h $(HOSTDIR)/sh4cc
	$(HOSTDIR)/sh4cc asm/asmsh_lite.c -o $@

$(OUT)/%.edl: $(HOSTDIR)/%.obj $(OUT)/edlrt.obj $(HOSTDIR)/shlink
	$(HOSTDIR)/shlink -o $@ $(OUT)/edlrt.obj $<

clean:
	rm -rf $(OUT)
.PHONY: all clean
