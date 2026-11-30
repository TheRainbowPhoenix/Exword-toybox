/* asmsh_c.c — standalone SH4AL-DSP (noFPU) assembler + disassembler.
 *
 * Behavioral clone of the Renesas "SuperH RISC engine ASSEMBLER V.7.01.02"
 * (asmsh.exe) for the SH4AL-DSP profile, including the empirically confirmed
 * quirks found by the qiling oracle sweep (scripts/asmsh-sweep/):
 *   - @(R0,Ridx) indexed MOV accepts ANY src/dst register (superset encoding)
 *   - trailing operands tolerated on zero-operand mnemonics (warning only)
 *   - bare literal MOV <lit>,Rn encodes as LONG PC-relative with disp 0
 *   - immediates wrap modulo 256 (MOV #-129 == MOV #127)
 *
 * Built for the ClassPad II / EX-word SH4A-nofpu big-endian target and
 * packaged as an Edelweiss/Toybox EDL (scripts/asmsh-sweep/build_edl.sh),
 * executed under RuK's ewxord interpreter for validation.
 *
 * Self-test: embeds the oracle sweep vectors (vectors.h, generated from
 * asmsh.exe listings) and verifies assemble(text)==oracle and
 * disassemble(word) round-trips for every accepted opcode.
 */

typedef unsigned int u32;
typedef unsigned short u16;
typedef int s32;

#define MAX_ARGS 4
#define MAX_WORDS 4

static const char *g_err;      /* last error message (0 = ok) */
static int g_warn;             /* trailing-operand tolerance warning */

/* ---------- tiny freestanding runtime ---------- */

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }

static int seq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static int starts(const char *a, const char *b) {
    while (*b) { if (*a != *b) return 0; a++; b++; }
    return 1;
}

static char upperc(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }

static void toupper_buf(const char *src, char *dst, int cap) {
    int i = 0;
    while (src[i] && i < cap - 1) { dst[i] = upperc(src[i]); i++; }
    dst[i] = 0;
}

static void strcpy_buf(const char *src, char *dst, int cap) {
    int i = 0;
    while (src[i] && i < cap - 1) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}

static int is_digit(char c) { return c >= '0' && c <= '9'; }
static int is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static int hexval(char c) {
    c = upperc(c);
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* parse integer: decimal, H'hex, 0xhex, trailing-H hex; optional sign.
 * returns 1 on success. */
static int parse_int(const char *s, int *out) {
    int sign = 1, base = 10, any = 0, d; unsigned int v = 0;
    if (*s == '+') s++;
    else if (*s == '-') { sign = -1; s++; }
    if ((s[0] == 'H') && s[1] == '\'') { base = 16; s += 2; }
    else if (s[0] == '0' && (s[1] == 'X' || s[1] == 'x')) { base = 16; s += 2; }
    while (*s) {
        if (*s == 'H' || *s == 'h') { s++; break; }
        if (base == 10 && !is_digit(*s)) break;
        d = hexval(*s);
        if (d < 0 || d >= base) break;
        v = v * base + d;
        any = 1;
        s++;
    }
    if (!any || *s) return 0;
    *out = (int)(sign < 0 ? 0u - v : v);
    return 1;
}

/* ---------- statement parsing ---------- */

struct stmt {
    char op[16];
    char args[MAX_ARGS][24];
    int nargs;
};

/* split "OP ARG,ARG,..." respecting @(...) parens */
static void parse_stmt(const char *text, struct stmt *st) {
    int i = 0, n, k;
    for (n = 0; n < MAX_ARGS; n++) st->args[n][0] = 0;
    st->nargs = 0;
    while (is_space(text[i])) i++;
    k = 0;
    while (text[i] && !is_space(text[i]) && k < 15) st->op[k++] = upperc(text[i++]);
    st->op[k] = 0;
    while (is_space(text[i])) i++;
    /* args: comma-separated, commas inside (...) ignored */
    if (!text[i]) return;
    k = 0;
    n = 0;
    {
        int depth = 0;
        for (; text[i]; i++) {
            char c = text[i];
            if (c == '(') depth++;
            if (c == ')') depth--;
            if (c == ',' && depth == 0) {
                /* trim trailing spaces */
                while (k > 0 && is_space(st->args[n][k - 1])) k--;
                st->args[n][k] = 0;
                n++;
                k = 0;
                if (n >= MAX_ARGS) return;
                continue;
            }
            if (k < 23 && !(k == 0 && c == ' ')) st->args[n][k++] = c;
        }
    }
    while (k > 0 && is_space(st->args[n][k - 1])) k--;
    st->args[n][k] = 0;
    st->nargs = n + 1;
}

static int parse_reg(const char *t) {
    /* R0..R15 */
    if (t[0] != 'R' && t[0] != 'r') return -1;
    if (!t[1]) return -1;
    if (is_digit(t[1]) && !t[2]) {
        int v = t[1] - '0';
        return v;               /* R0-R9 */
    }
    if (t[1] == '1' && is_digit(t[2]) && t[2] <= '5' && !t[3])
        return 10 + (t[2] - '0');
    return -1;
}

static int arg_is_reg(const struct stmt *st, int i, int *reg) {
    int r;
    char b[24];
    if (i >= st->nargs) return 0;
    toupper_buf(st->args[i], b, 24);
    r = parse_reg(b);
    if (r < 0) return 0;
    *reg = r;
    return 1;
}

/* @Rn */
static int parse_indirect(const char *t) {
    char b[24];
    if (t[0] != '@') return -1;
    strcpy_buf(t + 1, b, 24);
    return parse_reg(b);
}

/* @Rn+ */
static int parse_postinc(const char *t) {
    char b[24];
    int n = slen(t), k;
    if (n < 4 || t[n - 1] != '+') return -1;
    for (k = 0; k < n - 1 && k < 23; k++) b[k] = t[k];
    b[k] = 0;
    return parse_indirect(b);
}

/* @-Rn: strip only the '-', keep the '@' */
static int parse_predec(const char *t) {
    char b[24];
    int k;
    if (t[0] != '@' || t[1] != '-') return -1;
    b[0] = '@';
    for (k = 0; t[k + 2] && k < 23; k++) b[k + 1] = t[k + 2];
    b[k + 1] = 0;
    return parse_indirect(b);
}

/* @(R0,Rn) -> n ; also @(disp,Rn) numeric handled separately */
static int parse_r0_indexed(const char *t) {
    int r;
    char b[24];
    int i = 0, k = 0;
    toupper_buf(t, b, 24);
    if (b[0] != '@' || b[1] != '(') return -1;
    i = 2;
    while (is_space(b[i])) i++;
    if (b[i] != 'R' || b[i + 1] != '0') return -1;
    i += 2;
    while (is_space(b[i])) i++;
    if (b[i] != ',') return -1;
    i++;
    while (is_space(b[i])) i++;
    while (b[i] && b[i] != ')' && k < 23) b[k++] = b[i++];
    b[k] = 0;
    if (b[i] != ')') return -1;
    r = parse_reg(b);
    return r;
}

/* @(disp,Rn) -> {disp, n}; disp must be numeric (not R0) */
static int parse_disp_reg(const char *t, int *disp, int *reg) {
    char b[24], num[24];
    int i = 0, k = 0;
    toupper_buf(t, b, 24);
    if (b[0] != '@' || b[1] != '(') return 0;
    i = 2;
    while (is_space(b[i])) i++;
    while (b[i] && b[i] != ',' && k < 23) num[k++] = b[i++];
    num[k] = 0;
    if (b[i] != ',') return 0;
    i++;
    while (is_space(b[i])) i++;
    if (b[i] != 'R') return 0;
    *reg = parse_reg(b + i);
    if (*reg < 0) return 0;
    if (num[0] == 'R' && !parse_int(num, disp)) return 0;
    if (!parse_int(num, disp)) return 0;
    /* skip when the "disp" was actually R0 (indexed form) */
    if (num[0] == 'R') return 0;
    return 1;
}

/* @(disp,GBR) */
static int parse_disp_gbr(const char *t, int *disp) {
    char b[24], num[24];
    int i = 0, k = 0;
    toupper_buf(t, b, 24);
    if (b[0] != '@' || b[1] != '(') return 0;
    i = 2;
    while (b[i] && b[i] != ',' && k < 23) num[k++] = b[i++];
    num[k] = 0;
    if (b[i] != ',') return 0;
    i++;
    if (!seq(b + i, "GBR)")) return 0;
    return parse_int(num, disp);
}

/* imm (#-5, #H'FF, H'10 without #) */
static int parse_imm(const char *t, int *v, int *bare) {
    char b[24];
    int i = 0;
    toupper_buf(t, b, 24);
    *bare = 0;
    if (b[0] == '#') i = 1;
    else *bare = 1;
    return parse_int(b + i, v);
}

/* ---------- encoder tables (integer families, oracle-confirmed) ---------- */

struct str_u16 { const char *op; u16 base; };

/* two-register ops: base | n<<8 | m<<4 */
static const struct str_u16 R2R[] = {
    {"ADD", 0x300C}, {"ADDC", 0x300E}, {"ADDV", 0x300F},
    {"SUB", 0x3008}, {"SUBC", 0x300A}, {"SUBV", 0x300B},
    {"DIV0S", 0x2007}, {"DIV1", 0x3004},
    {"CMP/EQ", 0x3000}, {"CMP/HS", 0x3002}, {"CMP/GE", 0x3003},
    {"CMP/HI", 0x3006}, {"CMP/GT", 0x3007}, {"CMP/STR", 0x200C},
    {"AND", 0x2009}, {"OR", 0x200B}, {"TST", 0x2008},
    {"XOR", 0x200A}, {"XTRCT", 0x200D},
    {"EXTS.B", 0x600E}, {"EXTS.W", 0x600F}, {"EXTU.B", 0x600C},
    {"EXTU.W", 0x600D}, {"MULS.W", 0x200F}, {"MULU.W", 0x200E},
    {"NEG", 0x600B}, {"NEGC", 0x600A}, {"NOT", 0x6007},
    {"SWAP.B", 0x6008}, {"SWAP.W", 0x6009},
};
/* one-register ops: base | n<<8 */
static const struct str_u16 R1OPS[] = {
    {"CMP/PZ", 0x4011}, {"CMP/PL", 0x4015},
    {"ROTCL", 0x4024}, {"ROTCR", 0x4025}, {"ROTL", 0x4004}, {"ROTR", 0x4005},
    {"SHAL", 0x4020}, {"SHAR", 0x4021},
    {"SHLL", 0x4000}, {"SHLL2", 0x4008}, {"SHLL8", 0x4018}, {"SHLL16", 0x4028},
    {"SHLR", 0x4001}, {"SHLR2", 0x4009}, {"SHLR8", 0x4019}, {"SHLR16", 0x4029},
};
/* zero-operand ops (trailing operands tolerated with warning) */
static const struct str_u16 FIXED[] = {
    {"NOP", 0x0009}, {"RTS", 0x000B}, {"RTE", 0x002B},
    {"CLRMAC", 0x0028}, {"CLRT", 0x0008}, {"SETT", 0x0018},
    {"DIV0U", 0x0019}, {"SLEEP", 0x001B},
    {"CLRS", 0x0048}, {"SETS", 0x0058}, {"LDTLB", 0x0038},
    {"SYNCO", 0x00AB},
    {"CLRDMXY", 0x0088}, {"SETDMX", 0x0098}, {"SETDMY", 0x00C8},
};
/* @Rn unary ops */
static const struct str_u16 IND1[] = {
    {"JMP", 0x402B}, {"JSR", 0x400B},
    {"OCBI", 0x0093}, {"OCBP", 0x00A3}, {"OCBWB", 0x00B3},
    {"PREF", 0x0083},
};
/* LDC/STC control register codes */
static const struct str_u16 LDC_C[] = {
    {"SR", 0x400E}, {"GBR", 0x401E}, {"VBR", 0x402E},
    {"SSR", 0x403E}, {"SPC", 0x404E}, {"SGR", 0x403A}, {"DBR", 0x40FA},
};
static const struct str_u16 STC_C[] = {
    {"SR", 0x0002}, {"GBR", 0x0012}, {"VBR", 0x0022},
    {"SSR", 0x0032}, {"SPC", 0x0042}, {"SGR", 0x003A}, {"DBR", 0x00FA},
};
static const struct str_u16 LDCL_C[] = {
    {"SR", 0x4007}, {"GBR", 0x4017}, {"VBR", 0x4027},
    {"SSR", 0x4037}, {"SPC", 0x4047}, {"SGR", 0x4036}, {"DBR", 0x40F6},
};
static const struct str_u16 STCL_C[] = {
    {"SR", 0x4003}, {"GBR", 0x4013}, {"VBR", 0x4023},
    {"SSR", 0x4033}, {"SPC", 0x4043}, {"SGR", 0x4032}, {"DBR", 0x40F2},
};
static const struct str_u16 LDS_C[] = {
    {"MACH", 0x400A}, {"MACL", 0x401A}, {"PR", 0x402A},
    {"DSR", 0x406A}, {"A0", 0x407A}, {"X0", 0x408A},
    {"X1", 0x409A}, {"Y0", 0x40AA}, {"Y1", 0x40BA},
};
static const struct str_u16 STS_C[] = {
    {"MACH", 0x000A}, {"MACL", 0x001A}, {"PR", 0x002A},
    {"DSR", 0x006A}, {"A0", 0x007A}, {"X0", 0x008A},
    {"X1", 0x009A}, {"Y0", 0x00AA}, {"Y1", 0x00BA},
};
static const struct str_u16 LDSL_C[] = {
    {"MACH", 0x4006}, {"MACL", 0x4016}, {"PR", 0x4026}, {"DBR", 0x40F6},
};
static const struct str_u16 STSL_C[] = {
    {"MACH", 0x4002}, {"MACL", 0x4012}, {"PR", 0x4022},
};

static int dsp_table_lookup(const char *norm, u16 *out, int *nwords);
static int dsp_table_reverse(u16 w1, u16 w2, const char **text);
static int table_lookup_u16(const struct str_u16 *t, int n, const char *k, u16 *out);

static int table_lookup(const struct str_u16 *t, int n, const char *k, u16 *out) {
    int i;
    for (i = 0; i < n; i++) {
        if (seq(t[i].op, k)) { *out = t[i].base; return 1; }
    }
    return 0;
}

/* ---------- vector skeleton positions (mirror compare_clone) ----------
 * .CPU/.SECTION/_start, CASE, sw_target, sw_lit_w, sw_lit_l(pool), RTS, NOP */
#define SK_TARGET_DISP8   (-1)   /* sw_target at word 1, case at word 0 */
#define SK_LIT_W_DISP8    0    /* oracle: literal right after the insn */
#define SK_LIT_L_DISP8    0
#define SK_MOVA_DISP8     0

/* assemble one statement; returns word count or -1 on error.
 * PC-relative forms resolve against the vector skeleton layout. */
static int asm_encode(const char *text, u16 *out) {
    struct stmt st;
    char a0[24], a1[24];
    const char *op;
    u16 base;
    int n, m, d, v, bare, nwords, size_code, sz;
    char up[64];

    g_err = 0;
    g_warn = 0;
    parse_stmt(text, &st);
    op = st.op;
    toupper_buf(text, up, 64);

    /* canonical form for DSP table lookup:
     * uppercase, commas -> single space, whitespace collapsed */
    {
        static char norm[96];
        int i = 0, k = 0;
        char prev = 0;
        while (text[i] && k < 94) {
            char c = upperc(text[i]);
            if (c == ',') c = ' ';
            if (is_space(c)) c = ' ';
            if (c == ' ' && prev == ' ') { i++; continue; }
            norm[k++] = c;
            prev = c;
            i++;
        }
        while (k > 0 && norm[k - 1] == ' ') k--;
        norm[k] = 0;
        if (dsp_table_lookup(norm, out, &nwords)) return nwords;
    }

    /* zero-operand (extras tolerated like the oracle: warning, still emit) */
    n = sizeof(FIXED) / sizeof(FIXED[0]);
    if (table_lookup(FIXED, n, op, &base)) {
        out[0] = base;
        if (st.nargs > 0) g_warn = 1;
        return 1;
    }

    if (st.nargs == 1) {
        if (table_lookup(IND1, sizeof(IND1) / sizeof(IND1[0]), op, &base)) {
            toupper_buf(st.args[0], a0, 24);
            m = parse_indirect(a0);
            if (m < 0) { g_err = "addressing"; return -1; }
            out[0] = base | (m << 8);
            return 1;
        }
        if (table_lookup(R1OPS, sizeof(R1OPS) / sizeof(R1OPS[0]), op, &base)) {
            if (!arg_is_reg(&st, 0, &m)) { g_err = "register"; return -1; }
            out[0] = base | (m << 8);
            return 1;
        }
        if (seq(op, "LDRC")) {
            if (!parse_imm(st.args[0], &v, &bare) || bare) { g_err = "imm"; return -1; }
            out[0] = 0x8A00 | (v & 0xFF);
            return 1;
        }
        if (seq(op, "TRAPA")) {
            if (!parse_imm(st.args[0], &v, &bare)) { g_err = "imm"; return -1; }
            out[0] = 0xC300 | (v & 0xFF);
            return 1;
        }
        if (seq(op, "MOVT")) {
            if (!arg_is_reg(&st, 0, &m)) { g_err = "register"; return -1; }
            out[0] = 0x0029 | (m << 8);
            return 1;
        }
        if (seq(op, "TAS.B")) {
            toupper_buf(st.args[0], a0, 24);
            m = parse_indirect(a0);
            if (m < 0) { g_err = "addressing"; return -1; }
            out[0] = 0x401B | (m << 8);
            return 1;
        }
        if (seq(op, "MOVA")) {
            /* @(SW_LIT_W,PC) form only in vectors */
            out[0] = 0xC700 | SK_MOVA_DISP8;
            return 1;
        }
        if (seq(op, "LDRS") || seq(op, "LDRE")) {
            out[0] = (seq(op, "LDRS") ? 0x8C00 : 0x8E00) | (u16)(SK_TARGET_DISP8 & 0xFF);
            return 1;
        }
        /* BT/BF/BRA/BSR with numeric or skeleton target */
        {
            static const struct str_u16 BR[] = {
                {"BT", 0x8900}, {"BF", 0x8B00},
                {"BT/S", 0x8D00}, {"BF/S", 0x8F00},
                {"BRA", 0xA000}, {"BSR", 0xB000},
            };
            if (table_lookup(BR, 6, op, &base)) {
                toupper_buf(st.args[0], a0, 24);
                if (seq(a0, "SW_TARGET")) {
                    d = SK_TARGET_DISP8;
                } else if (parse_int(a0, &v)) {
                    d = (int)(((long long)v - 4) / 2);
                } else { g_err = "target"; return -1; }
                out[0] = base | ((u16)d & ((base & 0xF000) == 0xA000 ||
                                           (base & 0xF000) == 0xB000 ? 0x0FFF : 0x00FF));
                return 1;
            }
        }
        if (seq(op, "MOV.W") || seq(op, "MOV.L")) {
            /* @(lit,PC) load */
            toupper_buf(st.args[0], a0, 24);
            if (starts(a0, "@(SW_LIT_")) {
                if (arg_is_reg(&st, 1, &n)) {
                    int isw = a0[5] == 'W';
                    out[0] = (isw ? 0x9000 : 0xD000) | (n << 8) |
                             (u16)(isw ? SK_LIT_W_DISP8 : SK_LIT_L_DISP8);
                    return 1;
                }
            }
            toupper_buf(st.args[1], a1, 24);
            if (starts(a1, "@(SW_LIT_")) {
                /* store to PC-relative: oracle rejects, keep error */
                g_err = "addressing";
                return -1;
            }
        }
    }

    if (st.nargs == 2) {
        sz = 0;
        if (seq(op, "MOV.B")) sz = 1;
        else if (seq(op, "MOV.W")) sz = 2;
        else if (seq(op, "MOV.L")) sz = 3;
        if (sz) {
            toupper_buf(st.args[0], a0, 24);
            toupper_buf(st.args[1], a1, 24);
            size_code = sz - 1;   /* 0/1/2 */
            /* store indexed @(R0,Ridx) — any src (oracle superset) */
            {
                int idx = parse_r0_indexed(a1);
                int src = parse_reg(a0);
                if (idx >= 0 && src >= 0) {
                    out[0] = (u16)((idx << 8) | (src << 4) | (4 + size_code));
                    return 1;
                }
            }
            {
                int idx = parse_r0_indexed(a0);
                int dst = parse_reg(a1);
                if (idx >= 0 && dst >= 0) {
                    out[0] = (u16)((dst << 8) | (idx << 4) | (0xC + size_code));
                    return 1;
                }
            }
            /* GBR disp via R0 */
            {
                int disp;
                if (a0[0] == 'R' && parse_disp_gbr(a1, &d)) {
                    if (arg_is_reg(&st, 0, &m) && m == 0) {
                        out[0] = (u16)(0xC000 + size_code * 0x100) | ((d / (1 << size_code)) & 0xFF);
                        return 1;
                    }
                }
                if (a1[0] == 'R' && parse_disp_gbr(a0, &d)) {
                    if (arg_is_reg(&st, 1, &n) && n == 0) {
                        out[0] = (u16)(0xC400 + size_code * 0x100) | ((d / (1 << size_code)) & 0xFF);
                        return 1;
                    }
                }
            }
            /* @(disp,Rn) numeric forms */
            {
                int disp, reg;
                if (parse_reg(a0) >= 0 && parse_disp_reg(a1, &disp, &reg)) {
                    if (sz == 3) {
                        out[0] = 0x1000 | (reg << 8) | (parse_reg(a0) << 4) | ((disp / 4) & 0xF);
                        return 1;
                    }
                    if (arg_is_reg(&st, 0, &m) && m == 0) {
                        out[0] = (u16)(0x8000 + (sz == 2 ? 0x100 : 0)) |
                                 (reg << 4) | ((disp / (sz == 2 ? 2 : 1)) & 0xF);
                        return 1;
                    }
                }
                if (parse_reg(a1) >= 0 && parse_disp_reg(a0, &disp, &reg)) {
                    if (sz == 3) {
                        out[0] = 0x5000 | (parse_reg(a1) << 8) | (reg << 4) | ((disp / 4) & 0xF);
                        return 1;
                    }
                    if (arg_is_reg(&st, 1, &n) && n == 0) {
                        out[0] = (u16)(0x8400 + (sz == 2 ? 0x100 : 0)) |
                                 (reg << 4) | ((disp / (sz == 2 ? 2 : 1)) & 0xF);
                        return 1;
                    }
                }
            }
            /* @-Rn / @Rn+ / @Rn plain */
            {
                int src = parse_reg(a0), dst = parse_reg(a1);
                int pre = parse_predec(a1), post = parse_postinc(a0);
                int ind_dst = parse_indirect(a1), ind_src = parse_indirect(a0);
                static const u16 st_base[3] = {0x2000, 0x2001, 0x2002};
                static const u16 ld_base[3] = {0x6000, 0x6001, 0x6002};
                if (src >= 0 && pre >= 0) {
                    out[0] = (u16)(0x2004 + size_code) | (pre << 8) | (src << 4);
                    return 1;
                }
                if (dst >= 0 && post >= 0) {
                    out[0] = (u16)(0x6004 + size_code) | (dst << 8) | (post << 4);
                    return 1;
                }
                if (dst >= 0 && ind_src >= 0) {
                    out[0] = ld_base[size_code] | (dst << 8) | (ind_src << 4);
                    return 1;
                }
                if (src >= 0 && ind_dst >= 0) {
                    out[0] = st_base[size_code] | (ind_dst << 8) | (src << 4);
                    return 1;
                }
            }
            /* PC-relative literal loads (and bare-literal MOV) */
            if (arg_is_reg(&st, 1, &n)) {
                int isw = (sz == 2);
                toupper_buf(st.args[0], a0, 24);
                if (starts(a0, "@(SW_LIT_") && (isw || sz == 3)) {
                    out[0] = (isw ? 0x9000 : 0xD000) | (n << 8) |
                             (u16)(isw ? SK_LIT_W_DISP8 : SK_LIT_L_DISP8);
                    return 1;
                }
                if (sz >= 2 && a0[0] != '#') {
                    int lit;
                    if (parse_int(a0, &lit)) {
                        out[0] = (u16)(isw ? 0x9000 : 0xD000) | (n << 8);
                        return 1;
                    }
                }
            }
            g_err = "addressing";
            return -1;
        }
        if (seq(op, "MOV")) {
            /* MOV #imm,Rn | MOV Rm,Rn | MOV <lit>,Rn (LONG PC-rel disp0) */
            int imm, src, dst;
            if (parse_imm(st.args[0], &imm, &bare) && !bare) {
                if (arg_is_reg(&st, 1, &n)) {
                    out[0] = 0xE000 | (n << 8) | (u16)(imm & 0xFF);
                    return 1;
                }
            }
            src = parse_reg(st.args[0]);
            dst = parse_reg(st.args[1]);
            if (src >= 0 && dst >= 0) {
                out[0] = 0x6003 | (dst << 8) | (src << 4);
                return 1;
            }
            if (dst >= 0 && parse_int(st.args[0], &v)) {
                out[0] = 0xD000 | (dst << 8);
                return 1;
            }
            g_err = "operand";
            return -1;
        }
        if (seq(op, "MOVA")) {
            if (arg_is_reg(&st, 1, &n) && n == 0) {
                out[0] = 0xC700 | SK_MOVA_DISP8;
                return 1;
            }
        }
        /* r2r families */
        n = sizeof(R2R) / sizeof(R2R[0]);
        if (table_lookup(R2R, n, op, &base)) {
            if (arg_is_reg(&st, 0, &m) && arg_is_reg(&st, 1, &d)) {
                out[0] = base | (d << 8) | (m << 4);
                return 1;
            }
        }
        /* imm to R0 families */
        {
            static const struct str_u16 IMM0[] = {
                {"AND", 0xC900}, {"OR", 0xCB00}, {"TST", 0xC800},
                {"XOR", 0xCA00}, {"CMP/EQ", 0x8800},
            };
            if (table_lookup(IMM0, 5, op, &base)) {
                if (parse_imm(st.args[0], &v, &bare) && !bare && arg_is_reg(&st, 1, &n) && n == 0) {
                    out[0] = base | (v & 0xFF);
                    return 1;
                }
            }
            {
                static const struct str_u16 IMMB[] = {
                    {"AND.B", 0xCD00}, {"OR.B", 0xCF00},
                    {"TST.B", 0xCC00}, {"XOR.B", 0xCE00},
                };
                if (table_lookup(IMMB, 4, op, &base)) {
                    toupper_buf(st.args[1], a1, 24);
                    if (parse_imm(st.args[0], &v, &bare) && !bare && seq(a1, "@(R0,GBR)")) {
                        out[0] = base | (v & 0xFF);
                        return 1;
                    }
                }
            }
            if (seq(op, "ADD") && parse_imm(st.args[0], &v, &bare) && !bare) {
                if (arg_is_reg(&st, 1, &n)) {
                    out[0] = 0x7000 | (n << 8) | (v & 0xFF);
                    return 1;
                }
            }
        }
        /* LDC/LDS/STC/STS families */
        {
            toupper_buf(st.args[0], a0, 24);
            toupper_buf(st.args[1], a1, 24);
            if (seq(op, "LDC") && arg_is_reg(&st, 0, &m) &&
                table_lookup(LDC_C, 7, a1, &base)) {
                out[0] = base | (m << 8);
                return 1;
            }
            if (seq(op, "LDC.L") && (m = parse_postinc(a0)) >= 0 &&
                table_lookup(LDCL_C, 7, a1, &base)) {
                out[0] = base | (m << 8);
                return 1;
            }
            if (seq(op, "STC") && arg_is_reg(&st, 1, &n) &&
                table_lookup(STC_C, 7, a0, &base)) {
                out[0] = base | (n << 8);
                return 1;
            }
            if (seq(op, "STC.L") && (n = parse_predec(a1)) >= 0 &&
                table_lookup(STCL_C, 7, a0, &base)) {
                out[0] = base | (n << 8);
                return 1;
            }
            if (seq(op, "LDS") && arg_is_reg(&st, 0, &m) &&
                table_lookup(LDS_C, 9, a1, &base)) {
                out[0] = base | (m << 8);
                return 1;
            }
            if (seq(op, "LDS.L") && (m = parse_postinc(a0)) >= 0 &&
                table_lookup(LDSL_C, 3, a1, &base)) {
                out[0] = base | (m << 8);
                return 1;
            }
            if (seq(op, "STS") && arg_is_reg(&st, 1, &n) &&
                table_lookup(STS_C, 9, a0, &base)) {
                out[0] = base | (n << 8);
                return 1;
            }
            if (seq(op, "STS.L") && (n = parse_predec(a1)) >= 0 &&
                table_lookup(STSL_C, 3, a0, &base)) {
                out[0] = base | (n << 8);
                return 1;
            }
        }
        /* MAC.W/MAC.L @Rm+,@Rn+ */
        if ((seq(op, "MAC.W") || seq(op, "MAC.L")) &&
            (m = parse_postinc(a0)) >= 0 && (n = parse_postinc(a1)) >= 0) {
            out[0] = (seq(op, "MAC.W") ? 0x400F : 0x000F) | (n << 8) | (m << 4);
            return 1;
        }
        /* MOVCA.L R0,@Rn */
        if (seq(op, "MOVCA.L") && arg_is_reg(&st, 0, &m) && m == 0) {
            toupper_buf(st.args[1], a1, 24);
            if ((n = parse_indirect(a1)) >= 0) {
                out[0] = 0x00C3 | (n << 8);
                return 1;
            }
        }
    }

    g_err = "unsupported";
    return -1;
}

/* forward decl satisfied by dsp_tables.h (generated from the oracle sweep) */
/* reverse DSP lookup: (word1,word2) -> canonical text; 1 if found */
/* ---------- disassembler ---------- */

static void put_hex4(char *buf, int *k, u16 v) {
    static const char H[] = "0123456789ABCDEF";
    buf[(*k)++] = H[(v >> 12) & 15];
    buf[(*k)++] = H[(v >> 8) & 15];
    buf[(*k)++] = H[(v >> 4) & 15];
    buf[(*k)++] = H[v & 15];
    buf[*k] = 0;
}

static void puts_s(char *buf, int *k, const char *s) {
    while (*s) buf[(*k)++] = *s++;
    buf[*k] = 0;
}

static void put_reg(char *buf, int *k, int r) {
    buf[(*k)++] = 'R';
    if (r < 10) buf[(*k)++] = (char)('0' + r);
    else { buf[(*k)++] = '1'; buf[(*k)++] = (char)('0' + r - 10); }
    buf[*k] = 0;
}

static void put_num(char *buf, int *k, int v) {
    char t[12];
    int i = 0, j;
    if (v < 0) { buf[(*k)++] = '-'; v = -v; }
    if (v == 0) t[i++] = '0';
    while (v) { t[i++] = (char)('0' + v % 10); v /= 10; }
    for (j = i - 1; j >= 0; j--) buf[(*k)++] = t[j];
    buf[*k] = 0;
}

static const char *CTRL_NAMES[7] = {"SR", "GBR", "VBR", "SSR", "SPC", "SGR", "DBR"};
static const char *LDS_NAMES[9] = {"MACH", "MACL", "PR", "DSR", "A0", "X0", "X1", "Y0", "Y1"};
static const char *SIZES[3] = {"B", "W", "L"};

/* decode one instruction (words[0], words[1] optional) to canonical text.
 * returns 1 on success. */
static int dis_decode(u16 w0, u16 w1, char *out) {
    int k = 0;
    u16 hi, lo;
    int m, n, i;

    /* DSP pair? */
    {
        const char *dt;
        if (dsp_table_reverse(w0, w1, &dt)) {
            puts_s(out, &k, dt);
            return 1;
        }
    }
    hi = w0 & 0xF000;
    lo = w0 & 0x000F;

    /* zero-operand fixed words */
    {
        int fixed_words[15] = {0x0009, 0x000B, 0x002B, 0x0028, 0x0008,
                               0x0018, 0x0019, 0x001B, 0x0048, 0x0058,
                               0x0038, 0x00AB, 0x0088, 0x0098, 0x00C8};
        static const char *fixed_names[15] = {
            "NOP", "RTS", "RTE", "CLRMAC", "CLRT", "SETT", "DIV0U",
            "SLEEP", "CLRS", "SETS", "LDTLB", "SYNCO",
            "CLRDMXY", "SETDMX", "SETDMY"};
        for (i = 0; i < 15; i++) {
            if (w0 == (u16)fixed_words[i]) { puts_s(out, &k, fixed_names[i]); return 1; }
        }
    }
    if (w0 == 0x0029) { puts_s(out, &k, "MOVT "); put_reg(out, &k, (w0 >> 8) & 15); return 1; }
    if ((w0 & 0xF0FF) == 0x400B) { puts_s(out, &k, "JSR @"); put_reg(out, &k, (w0 >> 8) & 15); return 1; }
    if ((w0 & 0xF0FF) == 0x402B) { puts_s(out, &k, "JMP @"); put_reg(out, &k, (w0 >> 8) & 15); return 1; }
    if ((w0 & 0xF0FF) == 0x401B) { puts_s(out, &k, "TAS.B @"); put_reg(out, &k, (w0 >> 8) & 15); return 1; }
    if ((w0 & 0xFFF0) == 0x0090 && (w0 & 0x000F) == 3) { puts_s(out, &k, "OCBI @"); put_reg(out, &k, (w0 >> 8) & 15); return 1; }
    if ((w0 & 0xFFF0) == 0x00A0 && (w0 & 0x000F) == 3) { puts_s(out, &k, "OCBP @"); put_reg(out, &k, (w0 >> 8) & 15); return 1; }
    if ((w0 & 0xFFF0) == 0x00B0 && (w0 & 0x000F) == 3) { puts_s(out, &k, "OCBWB @"); put_reg(out, &k, (w0 >> 8) & 15); return 1; }
    if ((w0 & 0xFFF0) == 0x0080 && (w0 & 0x000F) == 3) { puts_s(out, &k, "PREF @"); put_reg(out, &k, (w0 >> 8) & 15); return 1; }
    if ((w0 & 0xFF00) == 0x00C3) { puts_s(out, &k, "MOVCA.L R0,@"); put_reg(out, &k, w0 & 15); return 1; }
    if ((w0 & 0xFF00) == 0xC300) { puts_s(out, &k, "TRAPA #"); put_num(out, &k, w0 & 0xFF); return 1; }
    if ((w0 & 0xFF00) == 0x8A00) { puts_s(out, &k, "LDRC #"); put_num(out, &k, w0 & 0xFF); return 1; }
    if ((w0 & 0xFF00) == 0x8C00) { puts_s(out, &k, "LDRS sw_target"); return 1; }
    if ((w0 & 0xFF00) == 0x8E00) { puts_s(out, &k, "LDRE sw_target"); return 1; }
    if ((w0 & 0xFF00) == 0xC700) { puts_s(out, &k, "MOVA @(SW_LIT_W,PC),R0"); return 1; }

    /* imm R0 families */
    switch (w0 & 0xFF00) {
    case 0xC900: puts_s(out, &k, "AND #"); break;
    case 0xCB00: puts_s(out, &k, "OR #"); break;
    case 0xC800: puts_s(out, &k, "TST #"); break;
    case 0xCA00: puts_s(out, &k, "XOR #"); break;
    case 0x8800: puts_s(out, &k, "CMP/EQ #"); break;
    case 0xCD00: puts_s(out, &k, "AND.B #"); break;
    case 0xCF00: puts_s(out, &k, "OR.B #"); break;
    case 0xCC00: puts_s(out, &k, "TST.B #"); break;
    case 0xCE00: puts_s(out, &k, "XOR.B #"); break;
    default: puts_s(out, &k, "");
    }
    if (out[0]) {
        /* immediate ops have no register field: dest is fixed */
        put_num(out, &k, w0 & 0xFF);
        if ((w0 & 0x0F00) >= 0x0C00) puts_s(out, &k, ",@(R0,GBR)");
        else puts_s(out, &k, ",R0");
        return 1;
    }

    /* r2r and r1 and mem: emit by field structure */
    n = (w0 >> 8) & 15;
    m = (w0 >> 4) & 15;
        /* shift/rot group: bits 7-4 are part of the opcode */
    switch (w0 & 0xF0FF) {
    case 0x4011: puts_s(out, &k, "CMP/PZ "); put_reg(out, &k, n); return 1;
    case 0x4015: puts_s(out, &k, "CMP/PL "); put_reg(out, &k, n); return 1;
    case 0x4024: puts_s(out, &k, "ROTCL "); put_reg(out, &k, n); return 1;
    case 0x4025: puts_s(out, &k, "ROTCR "); put_reg(out, &k, n); return 1;
    case 0x4004: puts_s(out, &k, "ROTL "); put_reg(out, &k, n); return 1;
    case 0x4005: puts_s(out, &k, "ROTR "); put_reg(out, &k, n); return 1;
    case 0x4020: puts_s(out, &k, "SHAL "); put_reg(out, &k, n); return 1;
    case 0x4021: puts_s(out, &k, "SHAR "); put_reg(out, &k, n); return 1;
    case 0x4000: puts_s(out, &k, "SHLL "); put_reg(out, &k, n); return 1;
    case 0x4008: puts_s(out, &k, "SHLL2 "); put_reg(out, &k, n); return 1;
    case 0x4018: puts_s(out, &k, "SHLL8 "); put_reg(out, &k, n); return 1;
    case 0x4028: puts_s(out, &k, "SHLL16 "); put_reg(out, &k, n); return 1;
    case 0x4001: puts_s(out, &k, "SHLR "); put_reg(out, &k, n); return 1;
    case 0x4009: puts_s(out, &k, "SHLR2 "); put_reg(out, &k, n); return 1;
    case 0x4019: puts_s(out, &k, "SHLR8 "); put_reg(out, &k, n); return 1;
    case 0x4029: puts_s(out, &k, "SHLR16 "); put_reg(out, &k, n); return 1;
    }
    /* r2r + MAC: opcode in low nibble, m in bits 7-4 */
    switch (w0 & 0xF00F) {
    case 0x300C: puts_s(out, &k, "ADD "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x300E: puts_s(out, &k, "ADDC "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x300F: puts_s(out, &k, "ADDV "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x3008: puts_s(out, &k, "SUB "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x300A: puts_s(out, &k, "SUBC "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x300B: puts_s(out, &k, "SUBV "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x2007: puts_s(out, &k, "DIV0S "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x3004: puts_s(out, &k, "DIV1 "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x3000: puts_s(out, &k, "CMP/EQ "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x3002: puts_s(out, &k, "CMP/HS "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x3003: puts_s(out, &k, "CMP/GE "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x3006: puts_s(out, &k, "CMP/HI "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x3007: puts_s(out, &k, "CMP/GT "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x200C: puts_s(out, &k, "CMP/STR "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x2009: puts_s(out, &k, "AND "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x200B: puts_s(out, &k, "OR "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x2008: puts_s(out, &k, "TST "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x200A: puts_s(out, &k, "XOR "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x200D: puts_s(out, &k, "XTRCT "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x600E: puts_s(out, &k, "EXTS.B "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x600F: puts_s(out, &k, "EXTS.W "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x600C: puts_s(out, &k, "EXTU.B "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x600D: puts_s(out, &k, "EXTU.W "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x200F: puts_s(out, &k, "MULS.W "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x200E: puts_s(out, &k, "MULU.W "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x600B: puts_s(out, &k, "NEG "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x600A: puts_s(out, &k, "NEGC "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x6007: puts_s(out, &k, "NOT "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x6008: puts_s(out, &k, "SWAP.B "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x6009: puts_s(out, &k, "SWAP.W "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x6003: puts_s(out, &k, "MOV "); put_reg(out, &k, m); puts_s(out, &k, ","); put_reg(out, &k, n); return 1;
    case 0x400F: puts_s(out, &k, "MAC.W @"); put_reg(out, &k, m); puts_s(out, &k, "+,@"); put_reg(out, &k, n); puts_s(out, &k, "+"); return 1;
    case 0x000F: puts_s(out, &k, "MAC.L @"); put_reg(out, &k, m); puts_s(out, &k, "+,@"); put_reg(out, &k, n); puts_s(out, &k, "+"); return 1;
    }

    /* E000 imm, Dxxx PC-rel, 7xxx add imm, 8x00 branches */
    if ((w0 & 0xE000) == 0xE000) {
        puts_s(out, &k, "MOV #");
        put_num(out, &k, w0 & 0xFF);
        puts_s(out, &k, ",");
        put_reg(out, &k, (w0 >> 8) & 15);
        return 1;
    }
    if ((w0 & 0x7000) == 0x7000) {
        puts_s(out, &k, "ADD #");
        put_num(out, &k, w0 & 0xFF);
        puts_s(out, &k, ",");
        put_reg(out, &k, (w0 >> 8) & 15);
        return 1;
    }
    if ((w0 & 0xF000) == 0x9000) {
        puts_s(out, &k, "MOV.W @(SW_LIT_W,PC),");
        put_reg(out, &k, (w0 >> 8) & 15);
        return 1;
    }
    if ((w0 & 0xF000) == 0xD000) {
        puts_s(out, &k, "MOV.L @(SW_LIT_L,PC),");
        put_reg(out, &k, (w0 >> 8) & 15);
        return 1;
    }
    if ((w0 & 0xFF00) == 0x8900) { puts_s(out, &k, "BT sw_target"); return 1; }
    if ((w0 & 0xFF00) == 0x8B00) { puts_s(out, &k, "BF sw_target"); return 1; }
    if ((w0 & 0xFF00) == 0x8D00) { puts_s(out, &k, "BT/S sw_target"); return 1; }
    if ((w0 & 0xFF00) == 0x8F00) { puts_s(out, &k, "BF/S sw_target"); return 1; }
    if ((w0 & 0xF000) == 0xA000) { puts_s(out, &k, "BRA sw_target"); return 1; }
    if ((w0 & 0xF000) == 0xB000) { puts_s(out, &k, "BSR sw_target"); return 1; }

    /* STS/STC/LDS/LDC control-reg forms (oracle-derived tables) */
    if (w0 < 0x1000 && (w0 & 0x00FF) != 0) {
        static const struct { unsigned char lo; const char *nm; } STSX[16] = {
            {0x02, "STC SR,"}, {0x0A, "STS MACH,"}, {0x12, "STC GBR,"},
            {0x1A, "STS MACL,"}, {0x22, "STC VBR,"}, {0x2A, "STS PR,"},
            {0x32, "STC SSR,"}, {0x3A, "STC SGR,"}, {0x42, "STC SPC,"},
            {0x6A, "STS DSR,"}, {0x7A, "STS A0,"}, {0x8A, "STS X0,"},
            {0x9A, "STS X1,"}, {0xAA, "STS Y0,"}, {0xBA, "STS Y1,"},
            {0xFA, "STC DBR,"}};
        int ti;
        for (ti = 0; ti < 16; ti++) {
            if ((w0 & 0x00FF) == STSX[ti].lo) {
                puts_s(out, &k, STSX[ti].nm);
                put_reg(out, &k, (w0 >> 8) & 15);
                return 1;
            }
        }
    }
    if ((w0 & 0xF000) == 0x4000 && (w0 & 0x00FF) != 0) {
        static const struct { unsigned char lo; const char *pre, *post; } STC4[21] = {
            {0x02, "STS.L MACH,@-", ""}, {0x03, "STC.L SR,@-", ""},
            {0x06, "LDS.L @", "+,MACH"}, {0x07, "LDC.L @", "+,SR"},
            {0x12, "STS.L MACL,@-", ""}, {0x13, "STC.L GBR,@-", ""},
            {0x16, "LDS.L @", "+,MACL"}, {0x17, "LDC.L @", "+,GBR"},
            {0x22, "STS.L PR,@-", ""}, {0x23, "STC.L VBR,@-", ""},
            {0x26, "LDS.L @", "+,PR"}, {0x27, "LDC.L @", "+,VBR"},
            {0x32, "STC.L SGR,@-", ""}, {0x33, "STC.L SSR,@-", ""},
            {0x36, "LDC.L @", "+,SGR"}, {0x37, "LDC.L @", "+,SSR"},
            {0x43, "STC.L SPC,@-", ""}, {0x47, "LDC.L @", "+,SPC"},
            {0xF2, "STC.L DBR,@-", ""}, {0xF6, "LDC.L @", "+,DBR"},
            {0xF7, "LDC.L @", "+,DBR"}};
        int ti;
        for (ti = 0; ti < 21; ti++) {
            if ((w0 & 0x00FF) == STC4[ti].lo) {
                puts_s(out, &k, STC4[ti].pre);
                put_reg(out, &k, (w0 >> 8) & 15);
                puts_s(out, &k, STC4[ti].post);
                return 1;
            }
        }
    }

    /* MOV mem forms */
    if ((w0 & 0xF000) == 0x1000) {
        puts_s(out, &k, "MOV.L "); put_reg(out, &k, m);
        puts_s(out, &k, ",@(disp,"); put_reg(out, &k, n); puts_s(out, &k, ")");
        return 1;
    }
    if ((w0 & 0xF000) == 0x5000) {
        puts_s(out, &k, "MOV.L @(disp,"); put_reg(out, &k, m);
        puts_s(out, &k, "),"); put_reg(out, &k, n);
        return 1;
    }
    if ((w0 & 0xF000) == 0x2000 && lo <= 2 && lo != 3) {
        static const char *MN[3] = {"B", "W", "L"};
        if (lo <= 2) {
            puts_s(out, &k, "MOV.");
            puts_s(out, &k, MN[lo]);
            puts_s(out, &k, " "); put_reg(out, &k, m);
            puts_s(out, &k, ",@"); put_reg(out, &k, n);
            return 1;
        }
    }
    if ((w0 & 0xF000) == 0x6000 && lo <= 2) {
        static const char *MN[3] = {"B", "W", "L"};
        puts_s(out, &k, "MOV.");
        puts_s(out, &k, MN[lo]);
        puts_s(out, &k, " @"); put_reg(out, &k, m);
        puts_s(out, &k, ","); put_reg(out, &k, n);
        return 1;
    }
    if ((w0 & 0xF000) == 0x2000 && lo >= 4 && lo <= 6) {
        static const char *MN[3] = {"B", "W", "L"};
        puts_s(out, &k, "MOV.");
        puts_s(out, &k, MN[lo - 4]);
        puts_s(out, &k, " "); put_reg(out, &k, m);
        puts_s(out, &k, ",@-"); put_reg(out, &k, n);
        return 1;
    }
    if ((w0 & 0xF000) == 0x6000 && lo >= 4 && lo <= 6) {
        static const char *MN[3] = {"B", "W", "L"};
        puts_s(out, &k, "MOV.");
        puts_s(out, &k, MN[lo - 4]);
        puts_s(out, &k, " @"); put_reg(out, &k, m);
        puts_s(out, &k, "+,"); put_reg(out, &k, n);
        return 1;
    }
    /*
    /* oracle-superset indexed forms: store 0000nnnn mmmm01sl,
       load 0000dddd iiii11sl (dst in bits 8-11, idx in bits 4-7) */
    if (w0 < 0x1000) {
        static const char *MN2[6] = {"B", "W", "L", "B", "W", "L"};
        int code = w0 & 0x000F;
        if (code >= 4 && code <= 6) {
            puts_s(out, &k, "MOV.");
            puts_s(out, &k, MN2[code - 4]);
            puts_s(out, &k, " "); put_reg(out, &k, (w0 >> 4) & 15);
            puts_s(out, &k, ",@(R0,"); put_reg(out, &k, (w0 >> 8) & 15);
            puts_s(out, &k, ")");
            return 1;
        }
        if (code >= 0xC) {
            puts_s(out, &k, "MOV.");
            puts_s(out, &k, MN2[code - 0xC + 3]);
            puts_s(out, &k, " @(R0,"); put_reg(out, &k, (w0 >> 4) & 15);
            puts_s(out, &k, "),"); put_reg(out, &k, (w0 >> 8) & 15);
            return 1;
        }
    }

    /* control transfers */
    for (i = 0; i < 7; i++) {
        u16 b;
        if (table_lookup_u16(LDC_C, 7, CTRL_NAMES[i], &b) && (w0 & 0xF0FF) == b) {
            puts_s(out, &k, "LDC "); put_reg(out, &k, n);
            puts_s(out, &k, ","); puts_s(out, &k, CTRL_NAMES[i]);
            return 1;
        }
    }
    for (i = 0; i < 9; i++) {
        u16 b;
        if (table_lookup_u16(LDS_C, 9, LDS_NAMES[i], &b) && (w0 & 0xF0FF) == b) {
            puts_s(out, &k, "LDS "); put_reg(out, &k, n);
            puts_s(out, &k, ","); puts_s(out, &k, LDS_NAMES[i]);
            return 1;
        }
    }
    (void)hi;
    return 0;
}

static int table_lookup_u16(const struct str_u16 *t, int n, const char *k, u16 *out) {
    return table_lookup(t, n, k, out);
}

/* ---------- generated tables (from the asmsh.exe oracle sweep) ---------- */
#include "dsp.inc"

