/* Load the actual packaged EDL with Edelweiss's production ELF loader. */
#include "elf.h"
#include "shell_format.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define ARENA 0xf0000u
static unsigned char ram[ARENA];
static unsigned char *file;
static size_t file_size;
static uint32_t base;
static int read_file(void *ctx, uint32_t at, void *out, size_t n)
{
    (void)ctx;
    if (at > file_size || n > file_size - at) return -1;
    memcpy(out, file + at, n);
    return 0;
}
static int write_mem(void *ctx, uint32_t at, const void *data, size_t n)
{
    (void)ctx;
    if (at < base || at - base > ARENA || n > ARENA - (at - base)) return -1;
    memcpy(ram + at - base, data, n);
    return 0;
}
int main(int argc, char **argv)
{
    assert(argc == 2);
    FILE *f = fopen(argv[1], "rb");
    assert(f && !fseek(f, 0, SEEK_END));
    long len = ftell(f);
    assert(len > 0 && !fseek(f, 0, SEEK_SET));
    file_size = (size_t)len;
    file = malloc(file_size);
    assert(file && fread(file, 1, file_size, f) == file_size);
    fclose(f);
    struct shell_manifest manifest;
    assert(!shell_manifest_read(read_file, NULL, (uint32_t)file_size, &manifest));
    assert(manifest.count == 1 && !strcmp(manifest.names[0], "sh4cc"));
    for (base = 0x8c700000u; base <= 0x8c800000u; base += 0x100000u) {
        memset(ram, 0xa5, sizeof ram);
        struct edl_image image;
        assert(!edl_elf_load_auto(read_file, NULL, (uint32_t)file_size,
            base, base + ARENA, write_mem, NULL, NULL, NULL, &image));
        uint32_t high = base;
        for (unsigned i = 0; i < image.count; ++i) {
            uint32_t end = image.segments[i].address + image.segments[i].memory_size;
            if (end > high) high = end;
        }
        assert(high <= base + ARENA - 32768);
        printf("PASS Edelweiss sh4cc load at %08x, headroom %u bytes\n",
               base, base + ARENA - high);
    }
    free(file);
    return 0;
}
