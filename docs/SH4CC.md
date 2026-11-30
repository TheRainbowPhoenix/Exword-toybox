# On-device C toolchain (SH4CC SON5H)

The install package carries four files, built from `src/sh4cc/`:

| file | does |
|---|---|
| `sh4cc.edl` | C subset to SH ELF object |
| `shlink.edl` | objects to a runnable `.edl` |
| `asmsh.edl` | SH4AL-DSP assembler (source file to object or flat binary) |
| `edlrt.obj` | runtime for programs with `main()` |

They need only a host C compiler and `make` to build (`make -C src/sh4cc`, or the
normal CMake build). **Tested in emulation and on a PC, not on a calculator.**

## From source to command

    EX> cd work
    EX> cc main.c                     main.c -> main.obj -> main.edl
    EX> main one two

`cc [-o out.edl] a.c b.c c.obj` handles up to 6 inputs. The same by hand:

    EX> sh4cc main.c -o main.obj
    EX> shlink -o main.edl edlrt.obj main.obj
    EX> asmsh part.src -object part.obj
    EX> shlink -o main.edl edlrt.obj main.obj part.obj

`edlrt.obj` is found from any directory: a bare input name that does not exist in
the current directory is also looked up next to the tool. Object and output names
must be 8.3 (stem of 8 characters at most).

## Writing programs

There is no libc. `edlrt.obj` provides these; declare the ones you use:

    int open(char *path, int flags, int mode);   /* flags 0 read, 577 write new */
    int read(int fd, char *buffer, int count);
    int write(int fd, char *buffer, int count);  /* fd 1: the terminal */
    int close(int fd);
    int unlink(char *path);
    void exit(int status);

    int main(int argc, char **argv) {
      write(1, "hello\n", 6);
      return 0;
    }

A non-zero return from `main` is shown as `applet exit status`.

C subset: integers, pointers, arrays, structs, enum, typedef, function pointers,
static locals, switch, initializers, `#include`, object-like `#define`,
`#ifdef/#ifndef/#else`, `__asm__` functions. Not supported: float, long long,
union, bitfields, goto, varargs, struct pass or return by value, function-like
macros, `#if/#elif`, declarations inside `for()`, structs or enums declared inside
a function.

## Limits

sh4cc uses about 895 KB of the 960 KB payload arena, shlink about 805 KB. Per
function: 3600 syntax nodes, 2000 IR instructions, 1100 values, 400 basic blocks.
Per object: 64 KB of code, 1100 live symbols, 24 KB of names, 600 macros. Large
initialized data passes through temporary files next to the output
(`NAME.td/.ts/.tr`, left behind after an error). shlink: 768 KB of input, 32
objects, 2048 global symbols.

Under Toybox all file access goes through the shell services, which move 128
bytes per native call. Small programs are unaffected; large sources or objects may
be slow, and this has not been timed on a device.

## If `edlrt.obj` did not transfer

If your upload tool refuses `.obj` files, copy `src/sh4cc/rt/edlrt.c` to the
device and build it there: `sh4cc edlrt.c -o edlrt.obj`.

## The previous shecc compiler

`-DSH4CC_TOOLS=OFF -DSH4CC_EDL=... -DSH4CC_LICENSE=...` still packages the
prebuilt shecc-superh `sh4cc.edl` (CI job `sh4cc-build`) instead of these tools.
