/* vi/nano limits, editing keys and the syntax colouriser. Run with sanitizers. */
#include "../src/editors.c"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static char *file;
static unsigned file_length, writes;
static const int *keys;
static unsigned key_count, key_at;
static uint16_t screen[528 * 320];
static int compact;

static int mock_size(const char *p)
{
    (void)p;
    return file ? (int)file_length : -1;
}
static int mock_read(const char *p, uint32_t at, void *out, uint32_t n)
{
    (void)p;
    if (at > file_length || n > file_length - at)
        return -1;
    memcpy(out, file + at, n);
    return (int)n;
}
static int mock_write(const char *p, unsigned at, const void *bytes, unsigned n, unsigned flags)
{
    (void)p;
    (void)at;
    (void)flags;
    writes++;
    free(file);
    file = malloc(n + 1);
    memcpy(file, bytes, n);
    file[n] = 0;
    file_length = n;
    return (int)n;
}
static int mock_resolve(const char *given, char out[EDL_PATH_MAX])
{
    snprintf(out, EDL_PATH_MAX, "\\\\drv0\\%s", given);
    return 0;
}
static void mock_rect(int x, int y, int w, int h, uint16_t color)
{
    assert(x >= 0 && y >= 0 && x + w <= 528 && y + h <= 320);
    for (int row = y; row < y + h; row++)
        for (int i = x; i < x + w; i++)
            screen[row * 528 + i] = color;
}
static void mock_blit(int x, int y, int w, int h, const uint16_t *pixels)
{
    assert(x >= 0 && y >= 0 && w > 0 && h > 0 && x + w <= 528 && y + h <= (compact ? 205 : 320));
    for (int row = 0; row < h; row++)
        memcpy(screen + (y + row) * 528 + x, pixels + row * w, (size_t)w * 2);
}
/* the cached colouring state must always equal a scan from the top */
static void mock_present(void)
{
    unsigned state = 0, at = 0;
    while (at < state_at)
    {
        unsigned end = line_end(at);
        state = syntax_line(language, state, data + at, end - at, 0, NULL, 0);
        at = end + 1;
    }
    assert(at == state_at && state == state_value);
    if (language != SYNTAX_NONE && len <= HIGHLIGHT_MAX && page_rows)
        assert(state_at == line_start_for(top_line)); /* it is the state of the first row */
    assert(cursor <= len && len <= MAX_TEXT && !data[len]);
}
static int fuzz_left;
static int fuzz_key(void)
{
    static const int pool[] = {'i', 'a', 'o', 'O', 'A', 'I', 'x', 'd', 'g', 'G', 'w', 'b', 'h',
                               'j', 'k', 'l', '0', '$', '/', '*', '"', '\'', '\\', ' ', 'z',
                               '\t', '`', '#', SHELL_KEY_ENTER, SHELL_KEY_ESC, SHELL_KEY_BACK,
                               SHELL_KEY_LEFT, SHELL_KEY_RIGHT, SHELL_KEY_UP, SHELL_KEY_DOWN,
                               SHELL_KEY_PAGEUP, SHELL_KEY_PAGEDOWN, SHELL_KEY_REDRAW};
    static const int leave[] = {SHELL_KEY_ESC, ':', 'q', '!', SHELL_KEY_ENTER};
    if (fuzz_left > 0)
    {
        fuzz_left--;
        return pool[(unsigned)rand() % (sizeof pool / sizeof pool[0])];
    }
    assert(-fuzz_left < 5);
    return leave[-fuzz_left--];
}
static int fuzzing;
static int fuzz_key(void);
static int mock_key(void)
{
    if (fuzzing)
        return fuzz_key();
    assert(key_at < key_count && "editor asked for more keys than the test gave");
    return keys[key_at++];
}
static int mock_tty(unsigned *cols, unsigned *rows)
{
    *cols = 64;
    *rows = compact ? 14 : 24;
    return 0;
}
static int mock_console(const void *s, unsigned n)
{
    (void)s;
    return (int)n;
}
static const int none_keys[1];
static void set_file(const char *text, unsigned n)
{
    free(file);
    file = NULL;
    if (!text)
        return;
    file = malloc(n + 1);
    memcpy(file, text, n);
    file[n] = 0;
    file_length = n;
}
static int edit(const char *name, const int *input, unsigned count)
{
    static struct shell_api api;
    const char *argv[] = {"vi", name};
    api = (struct shell_api){.edl = {.magic = EDL_ABI_MAGIC, .version = EDL_ABI_VERSION,
                                     .size = sizeof api, .rect = mock_rect, .blit = mock_blit,
                                     .present = mock_present, .read = mock_read},
                             .shell_magic = SHELL_SERVICE_MAGIC,
                             .shell_version = SHELL_SERVICE_VERSION,
                             .command = "vi", .argc = 2, .argv = argv,
                             .console_write = mock_console, .resolve_path = mock_resolve,
                             .file_size = mock_size, .file_write = mock_write,
                             .read_key = mock_key, .tty_size = mock_tty};
    keys = input;
    key_count = count;
    key_at = 0;
    writes = 0;
    int rc = editor_edl_main(&api.edl);
    assert(rc || fuzzing || key_at == key_count);
    return rc;
}
#define RUN(name, ...)                                                                             \
    do                                                                                             \
    {                                                                                              \
        static const int k[] = {__VA_ARGS__};                                                      \
        assert(edit(name, k, sizeof k / sizeof k[0]) == 0);                                        \
    } while (0)
#define ENTER SHELL_KEY_ENTER
#define ESC SHELL_KEY_ESC
#define SAVE ':', 'w', 'q', ENTER
#define QUIT ':', 'q', '!', ENTER
#define EXPECT(text) assert(file_length == strlen(text) && !memcmp(file, text, file_length))

static unsigned classes_of(int language, unsigned state, const char *line, char *out)
{
    uint8_t classes[128];
    unsigned n = (unsigned)strlen(line);
    unsigned next = syntax_line(language, state, line, n, 0, classes, sizeof classes);
    for (unsigned i = 0; i < n; i++)
        out[i] = ".ktscnp"[classes[i]];
    out[n] = 0;
    return next;
}
static void colour(int language, const char *line, const char *want)
{
    char got[129];
    classes_of(language, SYNTAX_CODE, line, got);
    if (strcmp(got, want))
    {
        fprintf(stderr, "%s\n got  %s\n want %s\n", line, got, want);
        assert(0);
    }
}
static void test_colours(void)
{
    char got[129];
    assert(syntax_for_path("\\\\drv0\\a.c") == SYNTAX_C);
    assert(syntax_for_path("A.H") == SYNTAX_C);
    assert(syntax_for_path("x.js") == SYNTAX_JS);
    assert(syntax_for_path("x.PY") == SYNTAX_PYTHON);
    assert(syntax_for_path("x.txt") == SYNTAX_NONE);
    assert(syntax_for_path("x.cpp") == SYNTAX_NONE);
    assert(syntax_for_path("\\\\d.c\\makefile") == SYNTAX_NONE);
    colour(SYNTAX_C, "int x = 42; // n", "ttt.....nn..cccc");
    colour(SYNTAX_C, "#include <a.h>", "pppppppp.sssss");
    colour(SYNTAX_C, "return \"a\\\"b\";", "kkkkkk.ssssss.");
    colour(SYNTAX_C, "iffy = 'x';", ".......sss.");
    assert(classes_of(SYNTAX_C, SYNTAX_CODE, "a /* b", got) == SYNTAX_BLOCK_COMMENT);
    assert(classes_of(SYNTAX_C, SYNTAX_BLOCK_COMMENT, "c */ if", got) == SYNTAX_CODE);
    assert(!strcmp(got, "cccc.kk"));
    assert(classes_of(SYNTAX_C, SYNTAX_CODE, "\"open", got) == SYNTAX_CODE);
    assert(classes_of(SYNTAX_C, SYNTAX_CODE, "\"joined\\", got) == SYNTAX_DOUBLE);
    colour(SYNTAX_JS, "const re = /'\\/*/g;", "kkkkk......ssssss..");
    colour(SYNTAX_JS, "a = b / c / 2;", "............n.");
    assert(classes_of(SYNTAX_JS, SYNTAX_CODE, "x = `a", got) == SYNTAX_TEMPLATE);
    assert(classes_of(SYNTAX_JS, SYNTAX_TEMPLATE, "b` + null", got) == SYNTAX_CODE);
    assert(!strcmp(got, "ss...tttt"));
    colour(SYNTAX_PYTHON, "def f(): # c", "kkk......ccc");
    colour(SYNTAX_PYTHON, "x = rb'a' + 0x1F", "....sssss...nnnn");
    colour(SYNTAX_PYTHON, "@wraps(f)", "pppppp...");
    assert(classes_of(SYNTAX_PYTHON, SYNTAX_CODE, "s = \"\"\"doc", got) == SYNTAX_TRIPLE_DOUBLE);
    assert(classes_of(SYNTAX_PYTHON, SYNTAX_TRIPLE_DOUBLE, "\" x \"\"\" if", got) == SYNTAX_CODE);
    assert(!strcmp(got, "sssssss.kk"));
    /* only the requested window is written */
    uint8_t window[6] = {9, 9, 9, 9, 9, 9};
    syntax_line(SYNTAX_C, 0, "int a = 1;", 10, 8, window, 4);
    assert(window[0] == HL_NUMBER && window[4] == 9 && window[5] == 9);
}
/* random bytes in exactly sized buffers: the sanitizer catches over-reads */
static void fuzz_colours(void)
{
    static const char alphabet[] = "ab1_ .\t\"'`\\/*#@<>()=\n{}rbfu\x80\xff";
    srand(1);
    for (int round = 0; round < 200000; round++)
    {
        unsigned n = (unsigned)rand() % 40, first = (unsigned)rand() % 50,
                 capacity = (unsigned)rand() % 20;
        char *line = malloc(n ? n : 1);
        uint8_t *classes = malloc(capacity ? capacity : 1);
        for (unsigned i = 0; i < n; i++)
            line[i] = alphabet[(unsigned)rand() % (sizeof alphabet - 1)];
        unsigned state = (unsigned)rand() % 8;
        state = syntax_line(rand() % 4, state, line, n, first, classes, capacity);
        assert(state <= SYNTAX_TRIPLE_DOUBLE);
        free(line);
        free(classes);
    }
}
int main(void)
{
    test_colours();
    fuzz_colours();

    set_file("one two\n\tif x:\nlast", 20 - 1);
    RUN("a.py", 'A', '!', ESC, 'j', 'o', 'p', ESC, SAVE);
    EXPECT("one two!\n\tif x:\n\tp\nlast"); /* o keeps the indentation */
    RUN("a.py", 'd', 'd', SAVE);
    EXPECT("\tif x:\n\tp\nlast");
    RUN("a.py", 'G', 'd', 'd', SAVE);
    EXPECT("\tif x:\n\tp");
    RUN("a.py", 'G', 'O', 'z', ESC, 'g', 'g', 'I', '>', ESC, SAVE);
    EXPECT("\t>if x:\nz\n\tp");
    RUN("a.py", ':', '2', ENTER, 'x', ':', '9', '9', ENTER, 'x', SAVE);
    EXPECT("\t>if x:\n\np"); /* :2 and past the end */
    set_file("ab cd, ef", 9);
    RUN("a.txt", 'w', 'x', 'w', 'x', 'b', 'x', SAVE);
    EXPECT("ab  ef");
    set_file(NULL, 0);
    RUN("new.c", 'd', 'd', 'x', 'G', 'i', SHELL_KEY_BACK, '\t', 'y', ESC, SAVE);
    EXPECT("\ty");

    /* long lines, wide tabs, binary-ish bytes and paging, both screen sizes */
    static char big[200000];
    for (unsigned i = 0; i < sizeof big; i++)
        big[i] = i % 700 == 699 ? '\n' : i % 37 == 0 ? '\t' : i % 41 == 0 ? (char)0xc3 : '"';
    for (compact = 0; compact < 2; compact++)
    {
        set_file(big, 40000);
        RUN("b.c", '$', 'j', SHELL_KEY_PAGEDOWN, SHELL_KEY_PAGEDOWN, SHELL_KEY_PAGEUP, 'G', '$',
            'k', 'g', 'g', QUIT);
    }
    compact = 0;

    /* exactly full: nothing more goes in, nothing moves out of bounds */
    set_file(big, 65536);
    RUN("full.js", 'O', ESC, 'o', 'q', ESC, 'G', '$', 'i', 'z', ENTER, ESC, SAVE);
    assert(file_length == 65536 && !memcmp(file, big, 65536));

    /* too large: read-only, never rewritten */
    set_file(big, sizeof big);
    RUN("huge.c", 'i', 'z', 'x', 'd', 'd', 'O', 'G', ':', 'w', ENTER, ':', 'w', 'q', ENTER, ':', 'q',
        ENTER);
    assert(writes == 0 && file_length == sizeof big && !memcmp(file, big, sizeof big));

    /* many empty lines */
    memset(big, '\n', 65536);
    set_file(big, 65536);
    RUN("lines.py", 'G', 'k', SHELL_KEY_PAGEUP, ':', '9', '9', '9', '9', '9', '9', '9', '9', '9',
        ENTER, QUIT);

    static const char *names[] = {"f.c", "f.js", "f.py"};
    static const char seed[] = "a /* b\nc */ \"d\\\n'e' `f\n\"\"\"g\n# h // i\n\n";
    srand(7);
    fuzzing = 1;
    for (int round = 0; round < 18; round++)
    {
        unsigned n = round % 5 == 4   ? 65536 - (unsigned)rand() % 3
                     : round % 6 == 1 ? HIGHLIGHT_MAX + (unsigned)rand() % 3 /* colouring on/off */
                                      : (unsigned)rand() % 3000;
        for (unsigned i = 0; i < n; i++)
            big[i] = seed[(unsigned)rand() % (sizeof seed - 1)];
        set_file(big, n);
        compact = round & 1;
        fuzz_left = n > 10000 ? 40 : 800;
        assert(edit(names[round % 3], none_keys, 0) == 0);
    }
    fuzzing = compact = 0;

    /* binary files are refused */
    set_file("a\0b", 3);
    static const int none[] = {QUIT};
    assert(edit("x.c", none, 4) == 1);
    free(file);
    puts("PASS: vi limits, editing keys, read-only large files and syntax colouring");
    return 0;
}
