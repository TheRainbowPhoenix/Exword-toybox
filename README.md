# EX-word Toybox shell — initial implementation

A native **EXWord terminal shell** based on [Edelweiss](https://github.com/TheRainbowPhoenix/Edelweiss/tree/edelweiss).

## Files on the device

```text
TOYBX/_CONTENT/
    toybox.d01      native resident kernel + text terminal + command lookup
    base.edl        ls cat echo cp mv rm touch mkdir rmdir date true
    editors.edl     editable vi-lite and nano-lite modes (32 KiB max file)
    text.edl        wc head grep basename dirname uniq sort tail more hexdump
    utils.edl       rev tac nl cut tr strings comm paste fold expand
                    seq cmp cksum stat du find printf false
    sh4cc.edl       C compiler (SH4CC SON5H): C subset to .obj
    shlink.edl      linker: .obj files to a runnable .edl
    asmsh.edl       SH4AL-DSP assembler: source file to .obj or flat binary
    edlrt.obj       runtime linked into programs that have main()
```

A module declares an applet manifest as a **non-loaded** `.edl.cmd` ELF section,
with a fixed `CMD1` header and 24 fixed 16-byte command names. The D01 scans
adjacent EDLs, validates manifests without executing them, maps names to modules,
then loads exactly one EDL per invocation with the Edelweiss loader. Applets
return to the same D01 and persistent shell state. No recursive EDL loading.

## Build and run programs on the device

```text
EX> mkdir work
EX> cd work
EX> vi main.c
EX> cc main.c            (sh4cc main.c -o main.obj, then shlink -> main.edl)
EX> main one two
```

A command that no bundle declares is looked up as `NAME.edl` in the current
directory, then in the add-in folder, each time it is typed: no reboot and no
registration. Paths work too (`work/main`). See [docs/SH4CC.md](docs/SH4CC.md).

## EDL slots

The resident has **10 slots** for EDLs in the add-in folder. Command bundles
(with a manifest) take slots first, then plain programs; `modules` shows them and
`help` also lists programs in the current directory. Both re-read the folder.
A program beyond the tenth slot is not listed there but still runs by name.

## Controls

**Use the physical EX-word QWERTY keyboard by default.** Hold SHIFT for
capitals; hold ALPHA+Q..P for 1..0 (ALPHA+A makes a dot). Physical EXE is
Enter, DEL is Backspace, EXIT is Escape, arrows move the cursor/history,
and EX-word ZOOM (or the 0 key) is Space, JUMP (or SHIFT+0) is Tab. The
EX-word HISTORY key recalls the previous command. Hardware
punctuation keys provide / , . : ( ) + - * and more.

**AUDIO or LAYOUT button** toggles a small on-screen *symbol-only*
keyboard, hidden by default. It is a fallback for punctuation, Space, Tab,
Escape, Del and Enter; if a particular firmware does not report its volume
rocker, use the EX-word AUDIO/LAYOUT key instead. The previous path/title bar
is gone. **Page Up / Page Down** scroll terminal history at the prompt; output
scrollback is bounded and cannot retain an entire large file. Use `more FILE`
for long files. Physical ESC/EXIT remains vi's normal-mode/quit key; only
DEL backspaces.

Examples:

```text
EX> help
EX> ls
EX> cat notes.txt
EX> vi notes.txt
EX> cp notes.txt backup.txt
EX> nano backup.txt
EX> grep TODO notes.txt
EX> cd ..
EX> pwd
EX> exit
```

**vi-lite** supports `h/j/k/l`, arrows, `i` / `a` / `o` insert, `x` delete,
`0` / `$` line edges, `:w`, `:q`, `:q!`, `:wq`, with ESC returning to normal.
**nano-lite** immediately inserts text; ESC shows save/discard/cancel choices.
These are the initial small editors, **not** upstream BusyBox vi or GNU nano.
A proper BusyBox `vi.c` port will be an explicit later step after implementing
`termios`/TTY compatibility and testing on-device.

## asmsh and sh4cc

By default the package carries the SH4CC tools, so `asmsh.edl` is SH4CC's file
assembler and `sh4cc.edl` its compiler. Configure with `-DSH4CC_TOOLS=OFF` to
package the instruction codec ([docs/ASMSH.md](docs/ASMSH.md)) as `asmsh.edl`
instead; it is built either way as `build/asmsh.edl`.

## API

`include/shell_api.h` extends the upstream `struct edl_api` **by appending**
`command`, `argc`, `argv`, `cwd`, output, input and native FS callbacks; the
existing ABI v1 prefix stays untouched. EDL applets validate `size`, `SHL1` magic
and version before using the extension. Since one EDL replaces the previous
payload in the shared memory arena, no module pointers survive a return.

The default startup directory is the active add-in's `_CONTENT` folder.
Absolute paths can use `/drv0/...`, `/crd0/...` or `/crd1/...` (the host also
accepts native backslashes), while relative paths use the persistent `cwd`.

## Launch-time performance and profiling

Toybox's D01 locates its own add-in by targeted, case-restoring native directory
lookups instead of repeatedly rescanning every installed add-in. It reads each
ELF applet manifest in one native filesystem session instead of reopening the
file for every section-header access. Edelweiss's merged 8 KiB ELF read cache
has **eight 1 KiB slots**, retaining more separate relocation-data regions
without raising the EX-word resident RAM requirement.

The startup line reports `boot: profile ... locate ... modules ...`; after an
applet returns Toybox reports `time: cache ... ELF ... icache ... applet ...`.
`applet` includes **the script's entire execution time** (so use `js HELLO.JS`
for startup comparisons; `DEMO.JS` intentionally runs a timed display loop).
Real-device baseline after the cache change: `HELLO.JS` reported cache 7 ms,
ELF 7437 ms, icache 23 ms, applet 1343 ms; `DEMO.JS` reported cache 7 ms,
ELF 7445 ms, icache 23 ms, applet 11968 ms. These are user-observed timings,
not universal device speed guarantees.

## CI build and hardware safety

GitHub Actions has **successfully cross-compiled** the native D01 and all three
EDL modules, verified the D01 is at most 128 KiB, and validated the Japanese
and Chinese installation packages. Download the appropriate `Toybox-ja` or
`Toybox-cn` package from [GitHub Actions](https://github.com/TheRainbowPhoenix/Exword-toybox/actions).

**Partial hardware validation:** MicroQuickJS has launched and executed
`HELLO.JS` and `DEMO.JS` on a user's EX-word device. Toybox and the Edelweiss
runtime remain experimental across hardware and firmware variants.
Edelweiss's firmware fingerprints and executable RAM assumptions remain experimental. Do not use
an unknown firmware or a device you cannot recover, and back up device data.
See the [read-only device smoke-test checklist](docs/SMOKE_TEST.md) before
trying filesystem modifications. Destructive writes, including editor saves,
are not yet validated on physical hardware.

The bounded resident registry has **ten EDL slots and 48 manifest applet
names**. The default package uses seven slots, leaving room for the optional
`qjs.edl` JavaScript interpreter (`js FILE.JS [args...]`) and your programs. The next milestone is read-only device verification (boot,
keyboard, `help`, `pwd`, `modules`, `ls`, `cat`, module return), followed
by controlled tests of disposable files and further BusyBox applet ports.

## Native filesystem operations and name limits

Toybox uses the same native EX-word filesystem syscall pattern as
[EXWord-Explorer](https://github.com/TheRainbowPhoenix/EXWord-Explorer):
`exword_sys_create(path,1)` for files, `exword_sys_create(path,5)` for folders,
`exword_sys_open(path,3)` for read/write, and OS-world switching for native
calls. All modifying operations are checked at the resident service boundary
**and** in the low-level native filesystem adapter.

New/modified **file** names must use ASCII **8.3** (`NAME1234.TXT`, maximum
8-byte stem and 3-byte extension). Folder names must be at most **12 ASCII
characters** without a dot. Supported name characters are letters, digits,
underscore, hyphen, dollar sign, and tilde. Invalid names are **rejected**, not
silently truncated to a possibly colliding destination.

`mkdir -p` creates missing parent directories; `rmdir` only removes an empty
directory; `rm` refuses to delete a directory. File writes and editor saves
are backed by the native API, but overwrite/truncate still deletes and
recreates the file and is **not atomic**. Never edit important or sole-copy data
before validating on your exact EX-word firmware. In Toybox's installed
directory, `.d01` files, command bundles and the packaged tools are
write-protected; other `.edl` files (programs you build) are not.

## BusyBox source-level ports

`src/busybox_text.c` adapts algorithms from **BusyBox 0.60.5** for `basename`,
`dirname`, `uniq`, `sort`, and `tail` to the EDL API; copyright notices are
retained there, and `COPYING.BUSYBOX` supplies the GNU GPL version 2 terms.
These are adaptations, not drop-in unmodified binaries. The source code and
building scripts are included in this repository.

The first port deliberately uses bounded memory and explicit input filenames:
`sort` supports `-nru` and `-o OUTPUT` but is limited to **128 lines of at
most 255 bytes**; `uniq` supports `-cdu` and `[INPUT [OUTPUT]]`; `tail`
supports `-n N` and `-c N`. There is no stdin or pipe support, so commands
like `sort` without a filename are not yet available. `vi` and `nano` remain
the separate lightweight editors, not upstream BusyBox vi or GNU nano.

**This is a partial BusyBox port.** A complete BusyBox userspace would require
more POSIX compatibility, terminal handling and substantial additional applet
porting; commands involving processes, fork/exec, network facilities,
permissions, pipes, or signals are not currently supported.

## Experimental POSIX/TTY compatibility layer

The resident shell now understands a bounded subset of ANSI/ECMA-48 terminal
sequences (cursor motion, carriage return, clear screen/line, and SGR ignored
cleanly). The touch keyboard is optional; terminal rows expand when hidden.

EDL applets can use \`include/shell_posix.h\` + \`src/posix.c\` for **0/1/2 TTY
descriptors** and four additional file descriptors: \`sp_open\`, \`sp_read\`,
\`sp_write\`, \`sp_close\`, \`sp_lseek\`, \`sp_stat\`, \`sp_fstat\`, \`sp_getcwd\`,
\`sp_tcgetattr\`, \`sp_tcsetattr\`, \`sp_winsize\` and \`sp_isatty\`.
Termios-like \`SP_ICANON\` and \`SP_ECHO\` modes support basic canonical line
input and raw bytes, with arrow keys returned as ANSI sequences. This is a
source-level POSIX *portability layer*, not a complete POSIX libc. BusyBox
sources still need targeted adaptation, especially for stdio, dynamic
allocation, signals, pipes, fork, exec, and terminal details.

The \`cat\` applet now reads using the descriptor API, while both file reads
and writes cross the EX-word OS-world boundary through **resident staging
buffers** rather than passing EDL arena buffers to native syscalls. This
addresses one plausible cause of corrupted plain-ASCII reads. Device-side
confirmation is required. \`hexdump FILE\` inspects raw file bytes and
\`more FILE\` pauses between pages so the original text can be compared.

The display font only renders ASCII directly; UTF-8, Shift-JIS, and arbitrary
binary bytes are not yet decoded. ANSI support is partial, and a genuine
BusyBox vi port is still future work; vi-lite/nano-lite remain in editors.edl.

### Porting further BusyBox applets

Opt in to \`include/shell_posix_compat.h\` in a small C applet source to map
common POSIX names such as \`open/read/write/lseek/close/stat/fstat/isatty\`,
\`opendir/readdir/closedir\`, \`rename/unlink/mkdir/rmdir\` and a subset of
\`termios\` to the EDL descriptors. The code is **not ABI-compatible with
glibc/libbb**; upstream BusyBox build files and libbb still need adaptation,
and \`errno\` is not implemented. This is for portable file-oriented applets,
not process- or network-related BusyBox programs.

The resident stores only module basenames instead of four redundant 320-byte
full paths, leaving RAM for the staged I/O and 32-row bounded terminal history.
Left/Right edit the command line; Up recalls the last line, Down clears the
entry, and Tab works as a shell argument separator.

### Volume-rocker key identification

gint-exword exposes the EX-word AUDIO and LAYOUT keycodes but does not name a
separate volume-up/down rocker in \`keycodes.h\`. If the physical volume control
does not toggle the touch-symbol panel, run \`keyscan\`, press the rocker,
note the displayed hexadecimal code (if any), then press EXIT. This helps add
the precise mapping for that device/firmware; unseen keys cannot be mapped.


## Input, editor and text-command improvements

The resident keeps **up to eight recent commands** in a compact 512-byte RAM pool (oldest entries are evicted sooner if commands are long). Use Up to
rewind, Down to advance toward the newest command, and Down once more to
restore the unfinished input you had before browsing. Run \`history\` to list
the retained commands. Consecutive duplicate commands are not added twice.

In \`vi\` / \`nano\` lite, AUDIO/LAYOUT now immediately triggers a **full editor
repaint**, resizing the editor to 22 text rows when the touch-symbol keyboard
is hidden or 13 rows while it is visible. This avoids the shell being painted
over the editor when toggling the touch keyboard.

\`head\` supports \`-n N\`, \`-nN\`, \`-c N\`, \`-cN\` and the default first ten lines
(for example \`head -n 2 README.TXT\`). \`tail\` accepts the same numeric options
for the last N lines/bytes, including \`tail -n2\`. \`wc\` supports \`-l\`, \`-w\`,
\`-c\`, and combined flags such as \`wc -lw file.txt\`, plus multiple files
with totals. The shell does not currently support Unix stdin pipes.

\`hexdump\` prints **12 bytes per line** (offset, hexadecimal values, printable
ASCII), with no trailing vertical bar, so each displayed row fits the EX-word
terminal's 64-column width.

### Add-in file contents and encoding

If \`cat\` and \`hexdump\` work on normal user files but display scrambled bytes
for some files *inside an add-in*, those particular files may be
compressed, encrypted, transformed, or stored in an application-specific
container. **Do not assume Shift-JIS or automatically decrypt an unknown file**:
first compare the same file's raw bytes with EXWord-Explorer's hex viewer.
The shell intentionally treats \`cat\` / \`hexdump\` as byte-oriented and does
not decode encrypted or compressed dictionary content. ASCII text outside the
add-in is the appropriate regression test for the native I/O implementation.

### Resident RAM budget

To preserve the EX-word linker's 4 KiB minimum heap, the applet dispatcher
packs NUL-terminated command names into a shared 256-byte pool (up to
48 routes), and the native-world I/O bridge copies data through a 128-byte
resident staging buffer. The command-history pool is 512 bytes. These limits
are independent of the maximum 128 KiB \`.d01\` file size.


## Expanded EX-word utility applets

The optional \`utils.edl\` package contains **18 BusyBox-style commands**:
\`rev\`, \`tac\`, \`nl\`, \`cut\`, \`tr\`, \`strings\`, \`comm\`, \`paste\`, \`fold\`,
\`expand\`, \`seq\`, \`cmp\`, \`cksum\`, \`stat\`, \`du\`, \`find\`, \`printf\`, and
\`false\`. These implementations were written for the EX-word/Edelweiss ABI
and are **not copied source code from BusyBox**. The earlier five source-level
BusyBox-derived ports and their GPL-2 terms are still present.

Examples (use filenames with the device's actual 8.3 conventions):

\`\`\`text
cut -d : -f 1,3 data.txt
cut -c1-8 data.txt
tr a-z A-Z data.txt
tr -d X data.txt
rev notes.txt
tac notes.txt
nl -ba notes.txt
strings -n 5 blob.dat
comm -12 sorted1.txt sorted2.txt
paste -d , left.txt right.txt
fold -w 48 notes.txt
expand -t 4 notes.txt
seq 1 2 9
cmp -s first.txt second.txt
cksum notes.txt
stat notes.txt
du -a .
find . -name *.txt -type f
printf '%s %d\n' page 12
false
\`\`\`

They do **not** yet accept standard Unix stdin pipes or process features.
\`cut\` accepts explicit lists of columns/fields 1–255; \`tr\` supports simple
sets and ranges such as \`a-z\` (not locale or Unicode character classes);
\`nl\`, \`rev\`, \`comm\`, \`paste\`, and \`cut\` have a maximum input line
length of 255 bytes. \`seq\` limits output to 1000 numbers. \`find\` and
\`du\` use **bounded native directory traversal** (8 levels / 1024 entries),
and \`du\` counts logical file bytes, not allocated filesystem blocks.
\`printf\` supports \`%s\`, \`%d\`, \`%u\`, \`%x\`, \`%X\`, \`%c\`, and \`%%\` without
width/precision specifiers. These restrictions are intentional until a more
complete POSIX/libbb compatibility layer is available.

The physical EX-word keyboard supports SHIFT+ALPHA+Q..P for \`!@#$%^&*()\`;
SHIFT with calculator punctuation keys adds symbols such as \`{}\`, \`_\`,
\`|\`, \`?\`, \`<\`, and \`>\`. When the touch-symbol keyboard is shown, tap
\`SYM\` to switch between two pages of three 10-key rows, exposing digits,
quotes, brackets, and other ASCII punctuation. The on-screen keyboard stays
hidden by default unless explicitly toggled with AUDIO/LAYOUT.


### Quoting and escape handling

The command parser preserves backslash sequences inside single quotes and
preserves normal format escapes (\`\\n\`, \`\\t\`) inside double quotes so
\`printf '%s\n' value\` and \`tr -d '\n' text.txt\` can work. Unquoted
backslashes before ordinary filename letters remain intact for EX-word
native paths; unquoted backslashes before spaces or quotes escape them.

## Takeover branch

Derived from `asmsh-toybox`; both CMake and CI use Edelweiss's
`takeover` branch. Exiting the shell triggers its shared ROM reboot;
returning from individual applets still returns to the shell. The shell's native filesystem and resident API still require the OS RAM.
The upstream loader uses fixed borrowed 1 MiB SDRAM arenas selected by
RAM size, regardless of ROM identity. No empty-memory scan or bulk wipe;
resident overlap and physical alias checks remain. Reboot is not a storage rollback. It does not run in the standalone full-SDRAM
loader yet. See [the upstream takeover contract](https://github.com/TheRainbowPhoenix/Edelweiss/blob/takeover/docs/TAKEOVER.md).
