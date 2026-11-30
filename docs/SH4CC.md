# Resident C compiler

The CI package contains the 960 KiB compatibility-profile compiler built from
[shecc-superh P13](https://github.com/TheRainbowPhoenix/shecc-superh/commit/3e1858bf6f95a440ed53b5f0682e98fbf94b0181).
The source revision passed 163 resident RuK tests. Toybox adds a small argv
adapter; native SH4 output is the default.

Install the entire localized TOYBX folder. In Toybox, use a writable work
directory (installed executable files are deliberately write-protected):

```
mkdir work
cd work
sh4cc hello.c hello.edl
sh4cc -O0 hello.c hello.edl
sh4cc --memory-stats hello.c hello.edl
sh4cc --rv32-out hello.c hello.elf
```

The input is a supported subset of C with no target libc. Output is a standalone
native EDL or RV32 ELF, not an automatically registered Toybox applet. The
existing loader's firmware fingerprints and memory guards remain unchanged.
The extended 2/4 MiB emulator profiles are not shipped. The production package
is tested with the pinned Edelweiss loader at both firmware arena bases and
with RuK using Toybox's exact argv layout; physical calculator execution remains
experimental. The compiler license is included as SH4CC.TXT. For local builds,
set CMake SH4CC_EDL and SH4CC_LICENSE to the prebuilt files.
