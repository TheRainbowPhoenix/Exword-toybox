/* Runs the resident shell's command lookup, EDL slots, module protection and
   the cc builtin against an in-memory filesystem. Link with -no-pie. */
#define _DEFAULT_SOURCE
#include <sys/mman.h>
#define main toybox_main
#include "../src/host.c"
#undef main
#include <assert.h>

#define CONTENT "\\\\drv0\\TOYBX\\_CONTENT"

/* ---- filesystem ---- */
static struct
{
    char path[96];
    const char *commands;
    int alive;
} files[48];
static unsigned file_count;
static const char *leaf_of(const char *path)
{
    return strrchr(path, '\\') + 1;
}
static int find_file(const char *path)
{
    for (unsigned i = 0; i < file_count; i++)
        if (files[i].alive && !strcmp(files[i].path, path))
            return (int)i;
    return -1;
}
static void add_file(const char *dir, const char *name, const char *commands)
{
    char path[96];
    snprintf(path, sizeof path, "%s\\%s", dir, name);
    if (find_file(path) >= 0)
        return;
    assert(file_count < 48);
    strcpy(files[file_count].path, path);
    files[file_count].commands = commands;
    files[file_count++].alive = 1;
}
int host_fs_size(const char *path)
{
    return find_file(path) >= 0 ? 100 : -1;
}
int host_fs_read_manifest(const char *path, struct shell_manifest *out)
{
    int f = find_file(path);
    if (f < 0 || !files[f].commands)
        return -1;
    memset(out, 0, sizeof *out);
    const char *p = files[f].commands;
    while (*p)
    {
        unsigned n = 0;
        while (*p && *p != ' ')
            out->names[out->count][n++] = *p++;
        out->count++;
        while (*p == ' ')
            p++;
    }
    return 0;
}
int host_fs_list(const char *dir, unsigned first, struct shell_dirent *items, unsigned cap)
{
    size_t n = strlen(dir);
    unsigned total = 0;
    for (unsigned i = 0; i < file_count; i++)
    {
        if (!files[i].alive || strncmp(files[i].path, dir, n) || files[i].path[n] != '\\' ||
            strchr(files[i].path + n + 1, '\\'))
            continue;
        if (total >= first && total - first < cap)
        {
            strcpy(items[total - first].name, leaf_of(files[i].path));
            items[total - first].directory = 0;
        }
        total++;
    }
    return (int)total;
}
int host_fs_dir_exists(const char *p)
{
    (void)p;
    return 0;
}
int host_fs_write(const char *p, unsigned o, const void *d, unsigned n, unsigned f)
{
    (void)p;
    (void)o;
    (void)d;
    (void)f;
    return (int)n;
}
int host_fs_delete(const char *p)
{
    (void)p;
    return 0;
}
int host_fs_rename(const char *a, const char *b)
{
    (void)a;
    (void)b;
    return 0;
}
int host_fs_create(const char *p, int d)
{
    (void)p;
    (void)d;
    return 0;
}
int host_fs_find_dir_child(const char *a, const char *b, char o[EDL_PATH_MAX])
{
    (void)a;
    (void)b;
    (void)o;
    return -1;
}

/* ---- loader ---- */
struct edl_arena edl_active_arena;
static uint32_t canary;
static char loaded[EDL_PATH_MAX], calls[16][256];
static unsigned call_count;
static const char *failing_tool;
int edl_load(const char *path, struct edl_image *image)
{
    strcpy(loaded, path);
    image->entry = 2;
    return find_file(path) >= 0 ? 0 : -1;
}
int edl_invoke(uint32_t entry, const struct edl_api *edl, uint32_t stack_end)
{
    (void)entry;
    (void)stack_end;
    const struct shell_api *sh = (const struct shell_api *)edl;
    char *out = calls[call_count++];
    size_t n = (size_t)snprintf(out, 256, "%s:", leaf_of(loaded));
    for (int i = 0; i < sh->argc; i++)
        n += (size_t)snprintf(out + n, 256 - n, " %s", sh->argv[i]);
    if (failing_tool && !strcmp(failing_tool, sh->argv[0]))
        return 1;
    return !strcmp(sh->argv[0], "quit") ? 9999 : 0;
}

/* ---- everything else the shell links against ---- */
int edl_profile_init(void)
{
    return 0;
}
void edl_profile_release(void)
{
}
int edl_scan(unsigned a, struct edl_record *b, unsigned c)
{
    (void)a;
    (void)b;
    (void)c;
    return 0;
}
int edl_metadata(const char *a, struct edl_metadata *b)
{
    (void)a;
    (void)b;
    return -1;
}
int edl_read(const char *a, uint32_t b, void *c, uint32_t d)
{
    (void)a;
    (void)b;
    (void)c;
    return (int)d;
}
int edl_os_call(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e)
{
    (void)a;
    (void)b;
    (void)c;
    (void)d;
    (void)e;
    return -1;
}
void edl_gint_cleanup(void)
{
}
void edl_sync_code(void)
{
}
int edl_content_id(const char id[8], char appid[7], unsigned order[4])
{
    (void)id;
    (void)appid;
    (void)order;
    return -1;
}
void dclear(uint16_t c)
{
    (void)c;
}
void drect(int a, int b, int c, int d, uint16_t e)
{
    (void)a;
    (void)b;
    (void)c;
    (void)d;
    (void)e;
}
void dtext(int a, int b, uint16_t c, const char *d)
{
    (void)a;
    (void)b;
    (void)c;
    (void)d;
}
void dupdate(void)
{
}
void dgetvram(uint16_t **a, uint16_t **b)
{
    (void)a;
    (void)b;
}
void dnsize(const char *a, int b, const void *c, int *w, int *h)
{
    (void)a;
    (void)c;
    (void)h;
    if (w)
        *w = b;
}
const char *drsize(const char *a, const void *b, int c, int *w)
{
    (void)a;
    (void)b;
    (void)c;
    (void)w;
    return NULL;
}
key_event_t pollevent(void)
{
    return (key_event_t){0};
}
key_event_t waitevent(volatile int *t)
{
    (void)t;
    return (key_event_t){0};
}
void clearevents(void)
{
}
int keydown(int k)
{
    (void)k;
    return 0;
}
int keycode_digit(int k)
{
    (void)k;
    return -1;
}
void rtc_get_time(rtc_time_t *t)
{
    memset(t, 0, sizeof *t);
}
uint32_t rtc_ticks(void)
{
    return 0;
}
void touch_exword_quit(void)
{
}
void touch_exword_set_fast(int a)
{
    (void)a;
}

/* ---- tests ---- */
static int command(const char *text)
{
    static char line[SHELL_LINE_SIZE];
    strcpy(line, text);
    call_count = 0;
    return run_command(line);
}
static int printed(const char *text)
{
    for (unsigned i = 0; i < 24; i++)
        if (strstr(shell_term_line(i, 24), text))
            return 1;
    return 0;
}
#define CALL(i, text)                                                                              \
    do                                                                                             \
    {                                                                                              \
        if (strcmp(calls[i], text))                                                                \
        {                                                                                          \
            fprintf(stderr, "call %u: \"%s\", expected \"%s\"\n", (unsigned)i, calls[i], text);    \
            assert(0);                                                                             \
        }                                                                                          \
    } while (0)

int main(void)
{
    /* init_api() reads the syscall dispatcher from its fixed address */
    assert(mmap((void *)0x74000000, 4096, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == (void *)0x74000000);
    shell_term_init();
    edl_active_arena.stack_start = (uint32_t)(uintptr_t)&canary;
    strcpy(content, CONTENT);
    strcpy(cwd, CONTENT);
    init_api();
    /* user programs listed before the bundles must not take their slots */
    add_file(CONTENT, "aaa.edl", NULL);
    add_file(CONTENT, "base.edl", "ls cat");
    add_file(CONTENT, "editors.edl", "vi nano");
    add_file(CONTENT, "text.edl", "wc head");
    add_file(CONTENT, "utils.edl", "rev tac");
    add_file(CONTENT, "sh4cc.edl", NULL);
    add_file(CONTENT, "shlink.edl", NULL);
    add_file(CONTENT, "asmsh.edl", NULL);
    add_file(CONTENT, "edlrt.obj", NULL);
    discover();
    assert(module_count == 8 && route_count == 8);
    assert(modules[0].bundle && modules[3].bundle && !modules[4].bundle);

    assert(command("ls -l") == 0 && call_count == 1);
    CALL(0, "base.edl: ls -l");
    assert(command("sh4cc main.c -o main.obj") == 0);
    CALL(0, "sh4cc.edl: sh4cc main.c -o main.obj");
    assert(command("SHLINK -o a.edl b.obj") == 0);
    CALL(0, "shlink.edl: SHLINK -o a.edl b.obj");
    assert(command("asmsh x.src") == 0);
    CALL(0, "asmsh.edl: asmsh x.src");

    /* a program created after boot runs by name, without help or a reboot */
    assert(command("main") < 0 && call_count == 0 && printed("command not found"));
    add_file(CONTENT, "main.edl", NULL);
    assert(command("main one two") == 0);
    CALL(0, "main.edl: main one two");
    assert(command("main.edl") == 0);
    CALL(0, "main.edl: main.edl");

    /* current directory first, then the add-in folder */
    strcpy(cwd, CONTENT "\\work");
    add_file(CONTENT "\\work", "hello.edl", NULL);
    assert(command("hello") == 0);
    CALL(0, "hello.edl: hello");
    assert(!strcmp(loaded, CONTENT "\\work\\hello.edl"));
    assert(command("main") == 0);
    assert(!strcmp(loaded, CONTENT "\\main.edl"));
    add_file(CONTENT "\\work", "main.edl", NULL);
    assert(command("main") == 0);
    assert(!strcmp(loaded, CONTENT "\\work\\main.edl"));
    assert(command("sh4cc -h") == 0);
    assert(!strcmp(loaded, CONTENT "\\sh4cc.edl"));
    assert(command("ls") == 0);
    assert(!strcmp(loaded, CONTENT "\\base.edl"));
    /* explicit paths */
    strcpy(cwd, CONTENT);
    assert(command("work/hello x") == 0);
    assert(!strcmp(loaded, CONTENT "\\work\\hello.edl"));
    assert(command("./main.edl") == 0);
    assert(!strcmp(loaded, CONTENT "\\main.edl"));
    assert(command("work/absent") < 0 && call_count == 0);
    assert(command("averylongname") < 0 && call_count == 0);
    assert(command("a.b.c") < 0 && call_count == 0);

    /* ten slots */
    add_file(CONTENT, "p1.edl", NULL);
    add_file(CONTENT, "p2.edl", NULL);
    add_file(CONTENT, "p3.edl", NULL);
    assert(command("modules") == 0);
    assert(module_count == 10 && printed("10 of 10 slots used"));
    assert(command("p3") == 0);
    CALL(0, "p3.edl: p3"); /* no slot, still runs */
    shell_term_init();
    assert(command("help") == 0);
    assert(printed("applets: ls cat") && printed("programs: aaa sh4cc shlink asmsh"));

    /* installed code stays protected, built programs do not */
    assert(protected_module_path(CONTENT "\\toybox.d01"));
    assert(protected_module_path(CONTENT "\\base.edl"));
    assert(protected_module_path(CONTENT "\\SH4CC.EDL"));
    assert(protected_module_path(CONTENT "\\shlink.edl"));
    assert(!protected_module_path(CONTENT "\\main.edl"));
    assert(!protected_module_path(CONTENT "\\work\\base.edl"));
    assert(safe_delete(CONTENT "\\main.edl") == 0);
    assert(safe_delete(CONTENT "\\base.edl") < 0);

    /* cc */
    assert(command("cc main.c") == 0 && call_count == 2);
    CALL(0, "sh4cc.edl: sh4cc main.c -o main.obj");
    CALL(1, "shlink.edl: shlink -o main.edl edlrt.obj main.obj");
    assert(command("cc -o app.edl src/main.c util.obj two.c") == 0 && call_count == 3);
    CALL(0, "sh4cc.edl: sh4cc src/main.c -o main.obj");
    CALL(1, "sh4cc.edl: sh4cc two.c -o two.obj");
    CALL(2, "shlink.edl: shlink -o app.edl edlrt.obj main.obj util.obj two.obj");
    failing_tool = "sh4cc";
    assert(command("cc bad.c") == 1 && call_count == 1);
    failing_tool = NULL;
    assert(command("cc") < 0 && call_count == 0);
    assert(command("cc -x main.c") < 0 && call_count == 0);
    assert(command("cc toolongname.c") < 0 && call_count == 0);

    /* a program's exit status never closes the shell */
    add_file(CONTENT, "quit.edl", NULL);
    assert(command("quit") == -1);
    assert(command("exit") == SHELL_EXIT_REQUEST);
    puts("PASS: EDL path lookup, 10 slots, module protection and cc");
    return 0;
}
