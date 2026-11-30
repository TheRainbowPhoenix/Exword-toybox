# asmsh for Toybox

> The default install package now ships SH4CC's file assembler as `asmsh.edl`
> (see [SH4CC.md](SH4CC.md)). This instruction codec is still built as
> `build/asmsh.edl`; configure with `-DSH4CC_TOOLS=OFF` to package it.

This integration uses the supplied asmsh-c C oracle snapshot, not the Python
assembler or a Renesas executable. The shared frontend is an instruction codec,
not a complete assembler for files with symbols, labels, sections or relocations.
The original corpus uses synthetic PC-relative targets/literal pools; do not
assume those encodings are suitable for arbitrary program addresses.

## Import and build

The oracle snapshot is vendored in src/asmsh/*.inc. No source ZIP or proprietary
assembler is needed to build. To regenerate from the original supplied archive:

    python3 tools/import_asmsh.py /path/to/clemu-sh4cc_scripts-asmsh-c.zip
    git add src/asmsh/
    git commit -m "Vendor asmsh oracle snapshot"

Build with the usual EX-word CMake/toolchain invocation. ASMSH_BUILD defaults to ON with the vendored snapshot; the Japanese and Chinese install packages then
contain asmsh.edl. Explicitly enable with -DASMSH_BUILD=ON. Alternatively pass
-DASMSH_ARCHIVE=/path/to/archive.zip at configure time. The resident D01 is
unchanged: its manifest scanner already supports five modules and 48 commands.
asmsh uses the fifth slot, so an optional qjs.edl cannot coexist with all five
standard bundles without increasing the resident registry.

Native Linux or Windows (use a native or MinGW compiler, not the SH toolchain):

    cmake -S . -B native -DASMSH_NATIVE=ON -DCMAKE_BUILD_TYPE=Release
    cmake --build native
    ctest --test-dir native --output-on-failure

Linux produces asmsh.elf; Windows produces asmsh.exe. The separate
asmsh-selftest target includes all 18479 vectors. Native builds have no
dependency on Edelweiss or gint.

Inside Toybox:

    asmsh asm "MOV #42,R0"
    asmsh asm "PADD X0,Y0,A0"
    asmsh dis F800 B107

Quote instructions containing spaces and punctuation. The decoder rejects
encodings that do not round-trip through the supplied codec. This is not a
general-purpose disassembler for every possible 16-bit word.

## RuK gate

Use TheRainbowPhoenix/RuK at branch ewxord. Build Toybox with
-DASMSH_BUILD_TEST_EDL=ON for a separate, unpackaged asmtest.edl, then:

    python3 tools/test_asmsh_ruk.py ../RuK build/asmsh.edl --full build/asmtest.edl

The runner uses --script as argv[1] because RuK's current shell HLE hardcodes
argv[0] to "js". The actual module only needs the SHL1 ABI and its arguments.
It checks production PT_LOAD span (default cap 128 KiB; configurable),
runs integer and DSP commands, error handling, and optionally the full corpus.
Do not install asmtest.edl next to the standard modules: it is test-only and
declares the same command. The full oracle run can be slow in an interpreter.
RuK execution and target size remain unverified in the current environment.

## RAM representation

The production EDL never links the 18479-vector corpus. Its DSP table uses
60 dictionary tokens, NUL-terminated token-ID sequences, 16-bit offsets,
packed instruction-word count, and one shared forward table indexed by
a sorted reverse array. Binary search needs at most one 64-byte decoded
candidate, not a fully decompressed table. No dynamic allocation.

Estimated 32-bit DSP tables: 100173 -> 37530 bytes (62.5% smaller, excluding
alignment/code); native production text+data+bss: 293223 -> 62391 bytes with
the same wrapper and -Os. These are native measurements and target data-layout
estimates, NOT measured SH ELF load sizes or a physical-device RAM guarantee.
The original and compressed native tests passed 18479 assemble and roundtrip
vectors, including 2 oracle literal-pool artifacts. Address/UB sanitizer
tests passed. The next step is running the target gates above.

If the payload arena is much smaller than the SDK's nominal 960 KiB,
consider storing DSP tables in an external read-only sidecar and reading
one indexed 256/512-byte page through edl.read. Keep code resident; do not
inflate a compressed whole image in RAM. A file-backed table needs actual
device I/O latency measurements before choosing a cache size.
