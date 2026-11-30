/* Toybox/native front end to the oracle-derived SH4AL-DSP instruction codec. */
#ifdef ASMSH_NATIVE
#include <stdio.h>
#else
#include "shell_api.h"
#endif
#include "asmsh/core.inc"

#ifdef ASMSH_SELFTEST
#include "asmsh/vectors.inc"
#endif

typedef int (*asmsh_write)(void *, const char *, unsigned);
static int emit(asmsh_write write, void *ctx, const char *s) {
    unsigned n = (unsigned)slen(s);
    return write(ctx, s, n) == (int)n ? 0 : 1;
}
static int word_arg(const char *s, u16 *word) {
    unsigned v = 0, n = 0;
    if (s[0] == '0' && upperc(s[1]) == 'X') s += 2;
    while (*s) {
        int d = hexval(*s++);
        if (d < 0 || ++n > 4) return 0;
        v = (v << 4) | (unsigned)d;
    }
    if (!n) return 0;
    *word = (u16)v;
    return 1;
}
#ifdef ASMSH_SELFTEST
static int selftest(asmsh_write write, void *ctx) {
    unsigned a = 0, r = 0, artifacts = 0;
    char line[128];
    for (unsigned i = 0; i < V_COUNT; ++i) {
        u16 w[MAX_WORDS] = {0}, rt[MAX_WORDS] = {0};
        char text[64];
        int n = asm_encode(V_TEXT + V_OFF[i], w);
        if (n <= 0 || w[0] != V_W0[i] ||
            (n != V_NW[i] && !(n == 1 && V_NW[i] == 2)) ||
            (n == 2 && w[1] != V_W1[i])) {
            int k = 0; puts_s(line,&k,"ASM-FAIL #"); put_num(line,&k,(int)i);
            puts_s(line,&k,"\n"); if (emit(write,ctx,line)) return 1;
            continue;
        }
        if (n != V_NW[i]) ++artifacts;
        ++a;
        if (dis_decode(w[0], n == 2 ? w[1] : 0, text) &&
            asm_encode(text, rt) == n && rt[0] == w[0] && (n != 2 || rt[1] == w[1])) ++r;
        else {
            int k = 0; puts_s(line,&k,"RT-FAIL #"); put_num(line,&k,(int)i);
            puts_s(line,&k,"\n"); if (emit(write,ctx,line)) return 1;
        }
    }
    int k = 0;
    puts_s(line,&k,"vectors="); put_num(line,&k,V_COUNT);
    puts_s(line,&k,"\nassemble ok="); put_num(line,&k,(int)a);
    puts_s(line,&k," bad="); put_num(line,&k,(int)(V_COUNT-a));
    puts_s(line,&k,"\nroundtrip ok="); put_num(line,&k,(int)r);
    puts_s(line,&k," bad="); put_num(line,&k,(int)(V_COUNT-r));
    puts_s(line,&k,"\npool artifacts="); put_num(line,&k,(int)artifacts);
    puts_s(line,&k,"\n");
    return emit(write,ctx,line) || a != V_COUNT || r != V_COUNT;
}
#endif
static int asmsh_run(int argc, const char *const *argv, asmsh_write write, void *ctx) {
    if (argc == 2 && seq(argv[1], "--help")) {
        return emit(write,ctx,"asmsh asm INSTRUCTION\nasmsh dis HEXWORD [HEXWORD]\n"
                    "SH4AL-DSP instruction codec; no labels, sections or relocation.\n");
    }
#ifdef ASMSH_SELFTEST
    if (argc == 2 && seq(argv[1], "--self-test")) return selftest(write, ctx);
#endif
    if (argc >= 3 && seq(argv[1], "asm")) {
        char input[96], output[24]; int k = 0, j = 0;
        u16 words[MAX_WORDS] = {0};
        for (int i = 2; i < argc; ++i) {
            if (i > 2) { if (k >= 94) goto too_long; input[k++] = ' '; }
            for (const char *s = argv[i]; *s; ++s) {
                if (k >= 94) goto too_long;
                input[k++] = *s;
            }
        }
        input[k] = 0;
        int n = asm_encode(input, words);
        if (n <= 0 || n > MAX_WORDS) {
            emit(write,ctx,"asmsh: unsupported or invalid instruction\n"); return 1;
        }
        for (int i = 0; i < n; ++i) {
            if (i) puts_s(output,&j," ");
            put_hex4(output,&j,words[i]);
        }
        puts_s(output,&j,"\n");
        return emit(write,ctx,output);
    too_long:
        emit(write,ctx,"asmsh: instruction too long\n"); return 2;
    }
    if ((argc == 3 || argc == 4) && seq(argv[1], "dis")) {
        u16 a, b = 0, words[MAX_WORDS] = {0}; char output[64];
        if (!word_arg(argv[2], &a) || (argc == 4 && !word_arg(argv[3], &b))) {
            emit(write,ctx,"asmsh: expected 16-bit hexadecimal words\n"); return 2;
        }
        /* The supplied decoder canonicalizes some PC-relative encodings to
           the oracle skeleton. Reject any non-roundtrippable result. */
        if (!dis_decode(a,b,output) || asm_encode(output,words) != argc-2 ||
            words[0] != a || (argc == 4 && words[1] != b)) {
            emit(write,ctx,"asmsh: unsupported encoding\n"); return 1;
        }
        return emit(write,ctx,output) || emit(write,ctx,"\n");
    }
    emit(write,ctx,"usage: asmsh asm INSTRUCTION | asmsh dis WORD [WORD] | asmsh --help\n");
    return 2;
}

#ifdef ASMSH_NATIVE
static int host_write(void *ctx, const char *s, unsigned n) {
    (void)ctx; return (int)fwrite(s,1,n,stdout);
}
int main(int argc, char **argv) { return asmsh_run(argc,(const char *const *)argv,host_write,0); }
#else
__attribute__((used, section(".edl.cmd"), aligned(4)))
const struct shell_manifest shell_commands = {
    .magic = SHELL_MANIFEST_MAGIC, .version = SHELL_MANIFEST_VERSION,
    .count = 1, .names = {"asmsh"}
};
static int shell_write(void *ctx, const char *s, unsigned n) {
    return ((const struct shell_api *)ctx)->console_write(s,n);
}
int edl_main(const struct edl_api *api) {
    const struct shell_api *sh = shell_from_edl(api);
    if (!sh || !sh->console_write || !sh->argv || sh->argc < 1) return -1;
    return asmsh_run(sh->argc,sh->argv,shell_write,(void *)sh);
}
#endif
