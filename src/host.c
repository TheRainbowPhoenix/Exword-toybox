/* Resident EX-word shell: standard gint D01, Edelweiss ELF loader and services. */
#include "host.h"
#ifdef __sh__
#include "reboot.h"
#endif
#include "host_fs.h"
#include "shell_names.h"
#include "shell_parse.h"
#include "shell_keys.h"
#include "shell_io.h"
#include "shell_history.h"
#include "shell_terminal.h"
#include <gint/keycodes.h>
#include <gint/display.h>
#include <gint/keyboard.h>
#include <gint/cpu.h>
#include <gint/gint.h>
#include <gint/rtc.h>
#include <gint/drivers/touch.h>
#include <string.h>
#include <stdint.h>
#include <stdio.h>

#define MAX_ROUTES 48u
#define ROUTE_NAME_BYTES 256u /* Packed names instead of 48 x 16-byte slots */
#define WHITE 0xffff
#define DARK 0x0841
#define BLUE 0x2273
#define MUTED 0x8410
static char content[EDL_PATH_MAX], cwd[EDL_PATH_MAX], image_path[EDL_PATH_MAX];
static char input[SHELL_LINE_SIZE];
static struct shell_history history;
static unsigned input_len, input_cursor;
static int keyboard_visible, in_applet; /* default: physical keyboard */
static unsigned symbol_page;

/* Slots hold EDLs adjacent to content: keep only the 8.3 basename.
   bundle: declares commands in a .edl.cmd manifest. Otherwise the file is a
   program whose command is its own name (main.edl -> main). */
struct module
{
    char name[13];
    uint8_t bundle;
};
/* Store offsets into a compact byte pool; command names are NUL-terminated. */
struct route
{
    uint8_t name_at, mod;
};
_Static_assert(SHELL_MAX_MODULES <= UINT8_MAX, "module indices must fit in a byte");
static struct module modules[SHELL_MAX_MODULES];
static struct route routes[MAX_ROUTES];
static char route_names[ROUTE_NAME_BYTES];
static unsigned module_count, route_count, route_used;
static struct shell_api api;
/* Applets may call console_write() once per character or line. Throttle
   full-screen LCD refreshes while retaining all characters in the terminal. */
static uint32_t last_console_refresh;
static int console_refresh_valid, console_dirty;

/* Monotonic 128 Hz RTC diagnostics, wrapping at a 24 h tick counter. */
static unsigned elapsed_ms(uint32_t then, uint32_t now)
{
    const uint32_t day = 128u * 86400u;
    uint32_t ticks = now >= then ? now - then : day - then + now;
    return (unsigned)(((uint64_t)ticks * 1000u) / 128u);
}

static int ci_equal(const char *a, const char *b)
{
    while (*a && *b)
    {
        char x = *a++, y = *b++;
        if (x >= 'A' && x <= 'Z')
            x += 32;
        if (y >= 'A' && y <= 'Z')
            y += 32;
        if (x != y)
            return 0;
    }
    return !*a && !*b;
}
static int ci_starts(const char *a, const char *prefix, unsigned n)
{
    for (unsigned i = 0; i < n; i++)
    {
        char x = a[i], y = prefix[i];
        if (!x || !y)
            return 0;
        if (x >= 'A' && x <= 'Z')
            x += 32;
        if (y >= 'A' && y <= 'Z')
            y += 32;
        if (x != y)
            return 0;
    }
    return 1;
}
static int is_edl(const char *s)
{
    size_t n = strlen(s);
    return n > 4 && ci_equal(s + n - 4, ".edl");
}
static int combine(char dst[EDL_PATH_MAX], const char *parent, const char *leaf)
{
    size_t n = strlen(parent), m = strlen(leaf);
    if (n + m + 2 > EDL_PATH_MAX || strchr(leaf, '\\') || strchr(leaf, '/'))
        return -1;
    memcpy(dst, parent, n);
    dst[n++] = '\\';
    memcpy(dst + n, leaf, m + 1);
    return 0;
}
/* Lexical normalization; never escape above the native device root. */
static int resolve(const char *given, char out[EDL_PATH_MAX])
{
    if (!given || !*given)
        return -1;
    char joined[EDL_PATH_MAX], work[EDL_PATH_MAX];
    size_t n = 0;
    int absolute = (given[0] == '\\' || given[0] == '/');
    if (absolute)
    {
        if (given[0] == '\\' && given[1] == '\\')
            given += 2;
        else if (given[0] == '/' && given[1] == '/')
            given += 2;
        else
            given++;
        /* / means the drive mount root; explicit /drv0/... also accepted. */
        if (!(given[0] == 'd' && !strncmp(given, "drv0", 4)) &&
            !(given[0] == 'c' && (!strncmp(given, "crd0", 4) || !strncmp(given, "crd1", 4))))
        {
            memcpy(joined, "\\\\drv0\\", 7);
            n = 7;
        }
        else
        {
            joined[0] = '\\';
            joined[1] = '\\';
            n = 2;
        }
    }
    else
    {
        n = strlen(cwd);
        if (n >= sizeof joined - 1)
            return -1;
        memcpy(joined, cwd, n);
        joined[n++] = '\\';
    }
    while (*given && n + 1 < sizeof joined)
    {
        char c = *given++;
        joined[n++] = c == '/' ? '\\' : c;
    }
    if (*given || n >= sizeof joined)
        return -1;
    joined[n] = 0;
    /* Keep the first component (drv0/crd0/crd1) as the non-popable root. */
    if (joined[0] != '\\' || joined[1] != '\\')
        return -1;
    work[0] = '\\';
    work[1] = '\\';
    n = 2;
    const char *p = joined + 2;
    unsigned segments = 0;
    while (*p)
    {
        while (*p == '\\')
            p++;
        if (!*p)
            break;
        const char *start = p;
        while (*p && *p != '\\')
            p++;
        size_t len = (size_t)(p - start);
        if (len == 1 && start[0] == '.')
            continue;
        if (len == 2 && start[0] == '.' && start[1] == '.')
        {
            if (segments > 1)
            {
                while (n > 2 && work[n - 1] != '\\')
                    n--;
                if (n > 2)
                    n--;
                segments--;
            }
            continue;
        }
        if (n + len + 2 >= sizeof work)
            return -1;
        if (n != 2)
            work[n++] = '\\';
        memcpy(work + n, start, len);
        n += len;
        segments++;
    }
    work[n] = 0;
    if (!segments)
        return -1;
    const char *end = work + 2;
    while (*end && *end != '\\')
        end++;
    size_t mount = (size_t)(end - (work + 2));
    if (!(mount == 4 && (!strncmp(work + 2, "drv0", 4) || !strncmp(work + 2, "crd0", 4) ||
                         !strncmp(work + 2, "crd1", 4))))
        return -1;
    memcpy(out, work, n + 1);
    return 0;
}
static void new_line(void)
{
    shell_term_put('\n');
}
static void append_char(char c)
{
    shell_term_put((unsigned char)c);
}
static void print(const char *s)
{
    while (*s)
        append_char(*s++);
}
static void println(const char *s)
{
    print(s);
    new_line();
}
static unsigned terminal_height(void)
{
    return keyboard_visible ? 14u : 24u;
}
/* Most printable keys are now physical. Touch supplies missing symbols only. */
static void draw_keyboard(void)
{
    static const char *buttons[] = {"SPACE", "TAB", "ESC", "DEL", "ENTER", "SYM"};
    static const int widths[] = {94, 60, 65, 60, 100, 85};
    drect(0, 205, 527, 319, 0x2104);
    for (unsigned row = 0; row < 3; row++)
    {
        int x0 = (528 - 10 * 52 + 4) / 2;
        for (unsigned i = 0; i < 10; i++)
        {
            int x = x0 + (int)i * 52, y = 210 + (int)row * 26;
            drect(x, y, x + 47, y + 23, 0xbdf7);
            char label[2] = {(char)shell_touch_symbol(symbol_page, row, i), 0};
            dtext(x + 18, y + 7, DARK, label);
        }
    }
    int x = 12;
    for (unsigned i = 0; i < 6; i++)
    {
        drect(x, 289, x + widths[i] - 1, 316, 0xe71c);
        dtext(x + 8, 298, DARK, buttons[i]);
        if (i == 5)
            dtext(x + 62, 298, DARK, symbol_page ? "2" : "1");
        x += widths[i] + 5;
    }
}
static void draw_terminal(void)
{
    dclear(DARK);
    unsigned height = terminal_height();
    for (unsigned i = 0; i < height; i++)
    {
        const char *line = shell_term_line(i, height);
        if (*line)
            dtext(8, 4 + (int)i * 12, WHITE, line);
    }
    int prompt_y = keyboard_visible ? 185 : 301;
    drect(0, prompt_y - 4, 527, prompt_y + 15, 0x3186);
    char prompt[SHELL_LINE_SIZE + 5] = "EX> ";
    unsigned start = 0;
    int prefix_width = 0;
    /* Keep the cursor visible with actual proportional-font widths.
       A fixed 8 px/character estimate breaks with '.', 'i', etc. */
    for (;;)
    {
        unsigned prefix = input_cursor - start;
        memcpy(prompt + 4, input + start, prefix);
        prompt[4 + prefix] = 0;
        dnsize(prompt, (int)(4 + prefix), NULL, &prefix_width, NULL);
        if (prefix_width <= DWIDTH - 24 || start >= input_cursor)
            break;
        start++;
    }
    unsigned visible = input_len - start;
    memcpy(prompt + 4, input + start, visible);
    prompt[4 + visible] = 0;
    int rendered_width = 0;
    const char *tail = drsize(prompt, NULL, DWIDTH - 24, &rendered_width);
    if (tail)
        prompt[tail - prompt] = 0;
    dtext(8, prompt_y, WHITE, prompt);
    int cursor_x = 8 + prefix_width;
    if (cursor_x > DWIDTH - 8)
        cursor_x = DWIDTH - 8;
    drect(cursor_x, prompt_y + 12, cursor_x + 6, prompt_y + 13, WHITE);
    if (shell_term_back())
        dtext(430, prompt_y, WHITE, "PGDN");
    if (keyboard_visible)
        draw_keyboard();
    dupdate();
}
static int console_write(const void *bytes, unsigned length)
{
    if (!bytes && length)
        return -1;
    shell_term_feed(bytes, length);
    if (!length)
        return 0;
    console_dirty = 1;
    uint32_t now = rtc_ticks(), day = 128u * 86400u;
    uint32_t dt =
        now >= last_console_refresh ? now - last_console_refresh : day - last_console_refresh + now;
    /* At most ~16 LCD refreshes per second for streamed applet output,
       instead of one full 528x320 repaint per small write. */
    if (!console_refresh_valid || dt >= 8u)
    {
        draw_terminal();
        last_console_refresh = now;
        console_refresh_valid = 1;
        console_dirty = 0;
    }
    return (int)length;
}
static int keyboard_hit(int x, int y)
{
    if (!keyboard_visible)
        return 0;
    if (y >= 210 && y < 288)
    {
        int row = (y - 210) / 26;
        if (row >= 3 || (y - 210) % 26 >= 24)
            return 0;
        int x0 = (528 - 10 * 52 + 4) / 2, idx = (x - x0) / 52;
        if (x < x0 || idx < 0 || idx >= 10 || (x - x0) % 52 >= 48)
            return 0;
        return shell_touch_symbol(symbol_page, (unsigned)row, (unsigned)idx);
    }
    if (y >= 289 && y <= 316)
    {
        static const int widths[] = {94, 60, 65, 60, 100, 85};
        static const int keys[] = {
            ' ', '\t', SHELL_KEY_ESC, SHELL_KEY_BACK, SHELL_KEY_ENTER, SHELL_KEY_SYMBOL_PAGE};
        int x0 = 12;
        for (int i = 0; i < 6; i++)
        {
            if (x >= x0 && x < x0 + widths[i])
                return keys[i];
            x0 += widths[i] + 5;
        }
    }
    return 0;
}
static int read_key(void)
{
    /* An interactive applet must see its latest output before waiting. */
    if (console_dirty)
    {
        draw_terminal();
        last_console_refresh = rtc_ticks();
        console_refresh_valid = 1;
        console_dirty = 0;
    }
    if (keyboard_visible)
    {
        draw_keyboard();
        dupdate();
    }
    for (;;)
    {
        key_event_t e = waitevent(NULL); /* EX-word scans on poll, not sleep */
        if (e.type == KEYEV_NONE)
            continue;
        if (e.type == KEYEV_TOUCH_DOWN)
        {
            int key = keyboard_hit(e.x, e.y);
            if (key == SHELL_KEY_SYMBOL_PAGE)
            {
                symbol_page ^= 1u;
                draw_keyboard();
                dupdate();
                if (in_applet)
                    return SHELL_KEY_REDRAW;
                continue;
            }
            if (key)
                return key;
            continue;
        }
        if (e.type != KEYEV_DOWN && e.type != KEYEV_HOLD)
            continue;
        /* Do not auto-repeat the keyboard visibility toggle. */
        int key = shell_key_translate(e.key, keydown(KEY_SHIFT) || e.shift,
                                      keydown(KEY_ALPHA) || e.alpha);
        if (key == SHELL_KEY_KBD_TOGGLE)
        {
            if (e.type == KEYEV_DOWN)
            {
                keyboard_visible = !keyboard_visible;
                if (in_applet)
                {
                    /* Never paint the shell over an editor's own framebuffer.
                       Let the applet repaint immediately using tty_size(). */
                    if (keyboard_visible)
                    {
                        draw_keyboard();
                        dupdate();
                    }
                    return SHELL_KEY_REDRAW;
                }
                draw_terminal();
            }
            continue;
        }
        if ((key == SHELL_KEY_PAGEUP || key == SHELL_KEY_PAGEDOWN) && !in_applet)
        {
            shell_term_page(key == SHELL_KEY_PAGEUP ? 1 : -1, terminal_height());
            draw_terminal();
            continue;
        }
        if (key)
            return key;
    }
}
/* Optional legacy callbacks, for modules using the Edelweiss ABI prefix. */
static void api_rect(int x, int y, int w, int h, uint16_t color)
{
    if (w > 0 && h > 0 && x >= 0 && y >= 0 && x <= DWIDTH - w && y <= DHEIGHT - h)
        drect(x, y, x + w - 1, y + h - 1, color);
}
/* Mirror Edelweiss's existing EDL blit callback in the Toybox resident.
   Allows old EDL payloads to reuse a validated RGB565 framebuffer service. */
static void api_blit(int x, int y, int w, int h, const uint16_t *pixels)
{
    if (!pixels || w <= 0 || h <= 0 || x < 0 || y < 0 || x > DWIDTH - w || y > DHEIGHT - h)
        return;
    uint16_t *vram = NULL;
    dgetvram(&vram, NULL);
    if (!vram)
        return;
    for (int row = 0; row < h; row++)
        memcpy(vram + (y + row) * DWIDTH + x, pixels + (size_t)row * w, (size_t)w * 2);
}
static void api_text(int x, int y, uint16_t color, const char *s)
{
    dtext(x, y, color, s);
}
static void api_present(void)
{
    dupdate();
}
static int api_wait(struct edl_event *e)
{
    int k = read_key();
    *e = (struct edl_event){0};
    e->key = k == SHELL_KEY_ENTER   ? EDL_OK
             : k == SHELL_KEY_ESC   ? EDL_BACK
             : k == SHELL_KEY_UP    ? EDL_UP
             : k == SHELL_KEY_DOWN  ? EDL_DOWN
             : k == SHELL_KEY_LEFT  ? EDL_LEFT
             : k == SHELL_KEY_RIGHT ? EDL_RIGHT
                                    : 0;
    return 0;
}
/* Allow GUI EDLs to animate without waiting indefinitely for a key.
   Uses the host's native keyboard service, never a payload-side syscall. */
static int api_wait_timeout(struct edl_event *e, unsigned ms)
{
    if (!e)
        return -1;
    if (!ms)
        return api_wait(e);
    if (ms > 60000)
        ms = 60000;
    uint32_t start = rtc_ticks(), target = (ms * 128u + 999u) / 1000u;
    *e = (struct edl_event){0};
    for (;;)
    {
        key_event_t event = pollevent();
        if (event.type == KEYEV_DOWN)
        {
            int k = shell_key_translate(event.key, keydown(KEY_SHIFT) || event.shift,
                                        keydown(KEY_ALPHA) || event.alpha);
            e->key = k == SHELL_KEY_ENTER   ? EDL_OK
                     : k == SHELL_KEY_ESC   ? EDL_BACK
                     : k == SHELL_KEY_UP    ? EDL_UP
                     : k == SHELL_KEY_DOWN  ? EDL_DOWN
                     : k == SHELL_KEY_LEFT  ? EDL_LEFT
                     : k == SHELL_KEY_RIGHT ? EDL_RIGHT
                                            : 0;
            if (e->key)
                return 0;
        }
        uint32_t now = rtc_ticks();
        uint32_t elapsed = now >= start ? now - start : 128u * 86400u - start + now;
        if (elapsed >= target)
            return 0;
    }
}
static int request_launch(const char *path)
{
    (void)path;
    return -1;
}
static int status(struct edl_status *out)
{
    rtc_time_t t;
    if (!out)
        return -1;
    rtc_get_time(&t);
    *out = (struct edl_status){.year = t.year,
                               .month = t.month,
                               .day = t.month_day,
                               .hours = t.hours,
                               .minutes = t.minutes,
                               .seconds = t.seconds,
                               .battery = -1};
    return 0;
}
/* EDLs that come with the install package, protected even without a manifest. */
static int installed_module(const char *leaf)
{
    static const char *const shipped[] = {"base.edl",  "editors.edl", "text.edl",   "utils.edl",
                                          "asmsh.edl", "sh4cc.edl",   "shlink.edl", "qjs.edl"};
    for (unsigned i = 0; i < sizeof shipped / sizeof shipped[0]; i++)
        if (ci_equal(leaf, shipped[i]))
            return 1;
    for (unsigned i = 0; i < module_count; i++)
        if (modules[i].bundle && ci_equal(leaf, modules[i].name))
            return 1;
    return 0;
}
/* Never let a command overwrite its own resident or installed code files.
   This guards the only installed copy of our shell against accidental rm/vi.
   Programs the user builds (main.edl) stay writable. */
static int protected_module_path(const char *path)
{
    if (!path || !content[0])
        return 0;
    unsigned n = (unsigned)strlen(content);
    if (!ci_starts(path, content, n) || path[n] != '\\')
        return 0;
    const char *leaf = path + n + 1;
    if (strchr(leaf, '\\'))
        return 0;
    size_t k = strlen(leaf);
    if (k < 4)
        return 0;
    if (ci_equal(leaf + k - 4, ".d01"))
        return 1;
    return ci_equal(leaf + k - 4, ".edl") && installed_module(leaf);
}
static int safe_read(const char *path, uint32_t offset, void *dst, uint32_t length)
{
    return shell_io_read(edl_read, path, offset, dst, length);
}
static int safe_write(const char *path, unsigned offset, const void *bytes, unsigned size,
                      unsigned flags)
{
    if (!shell_path_valid(path, 0) || protected_module_path(path))
        return -1;
    return shell_io_write(host_fs_write, path, offset, bytes, size, flags);
}
static int safe_delete(const char *path)
{
    return !shell_path_valid(path, host_fs_dir_exists(path)) || protected_module_path(path)
               ? -1
               : host_fs_delete(path);
}
static int safe_rename(const char *from, const char *to)
{
    int directory = host_fs_dir_exists(from);
    return !shell_path_valid(from, directory) || !shell_path_valid(to, directory) ||
                   protected_module_path(from) || protected_module_path(to)
               ? -1
               : host_fs_rename(from, to);
}
static int safe_create(const char *path, int directory)
{
    return !shell_path_valid(path, directory) || protected_module_path(path)
               ? -1
               : host_fs_create(path, directory);
}
static int tty_size(unsigned *cols, unsigned *rows)
{
    if (!cols || !rows)
        return -1;
    *cols = SHELL_TERM_COLS;
    *rows = terminal_height();
    return 0;
}
static void init_api(void)
{
    api = (struct shell_api){.edl = {.magic = EDL_ABI_MAGIC,
                                     .version = EDL_ABI_VERSION,
                                     .size = sizeof(struct shell_api),
                                     .width = DWIDTH,
                                     .height = DHEIGHT,
                                     .syscall_dispatcher = *(volatile uint32_t *)0x74000000,
                                     .image_path = image_path,
                                     .rect = api_rect,
                                     .text = api_text,
                                     .blit = api_blit,
                                     .present = api_present,
                                     .wait = api_wait,
                                     .wait_timeout = api_wait_timeout,
                                     .scan = edl_scan,
                                     .metadata = edl_metadata,
                                     .read = safe_read,
                                     .os_call = edl_os_call,
                                     .launch = request_launch,
                                     .status = status},
                             .shell_magic = SHELL_SERVICE_MAGIC,
                             .shell_version = SHELL_SERVICE_VERSION,
                             .cwd = cwd,
                             .console_write = console_write,
                             .read_key = read_key,
                             .resolve_path = resolve,
                             .file_size = host_fs_size,
                             .list_dir = host_fs_list,
                             .file_write = safe_write,
                             .file_delete = safe_delete,
                             .file_rename = safe_rename,
                             .file_create = safe_create,
                             .tty_size = tty_size};
}
/* Fast path: locate only this add-in's directory. The old edl_scan()
   repeated a full recursive scan of every installed app once per four
   records, making Toybox startup O(number_of_addins^2). */
static int content_location(void)
{
    char id[9] = {0}, unused[8] = {0}, appid[7] = {0};
    unsigned order[4];
    edl_os_call(0x15, (uint32_t)(uintptr_t)id, (uint32_t)(uintptr_t)unused, 0, 0);
    if (edl_content_id(id, appid, order))
        memcpy(appid, EDL_APPID, sizeof EDL_APPID);
    const char *preferred =
        id[0] == 'c' ? (id[1] == '1' ? "\\\\crd1\\" : "\\\\crd0\\") : "\\\\drv0\\";
    static const struct
    {
        const char *mount;
        int casio;
    } roots[] = {{"\\\\drv0", 0}, {"\\\\drv0", 1}, {"\\\\crd0", 1}, {"\\\\crd1", 1}};
    char root[EDL_PATH_MAX], app[EDL_PATH_MAX], folder[EDL_PATH_MAX];
    int best = 0;
    for (unsigned i = 0; i < sizeof roots / sizeof roots[0]; i++)
    {
        const char *parent = roots[i].mount;
        if (roots[i].casio)
        {
            if (host_fs_find_dir_child(parent, "CASIO", root))
                continue;
            parent = root;
        }
        if (host_fs_find_dir_child(parent, appid, app) ||
            host_fs_find_dir_child(app, "_CONTENT", folder))
            continue;
        int score = ci_starts(folder, preferred, (unsigned)strlen(preferred)) ? 2 : 1;
        if (score <= best)
            continue;
        memcpy(content, folder, strlen(folder) + 1);
        best = score;
        if (score == 2)
            break;
    }
    return best ? 0 : -1;
}
static int add_bundle(const char *filename)
{
    if (!is_edl(filename) || strlen(filename) > 12 || module_count >= SHELL_MAX_MODULES)
        return -1;
    char path[EDL_PATH_MAX];
    if (combine(path, content, filename))
        return -1;
    struct shell_manifest manifest;
    if (host_fs_read_manifest(path, &manifest))
        return -1;
    unsigned needed = 0;
    for (unsigned i = 0; i < manifest.count; i++)
    {
        for (unsigned j = 0; j < route_count; j++)
            if (ci_equal(manifest.names[i], route_names + routes[j].name_at))
                return -1;
        needed += (unsigned)strlen(manifest.names[i]) + 1u;
    }
    if (route_count + manifest.count > MAX_ROUTES || needed > ROUTE_NAME_BYTES - route_used)
        return -1;
    unsigned m = module_count++;
    memcpy(modules[m].name, filename, strlen(filename) + 1);
    modules[m].bundle = 1;
    for (unsigned i = 0; i < manifest.count; i++)
    {
        struct route *r = &routes[route_count++];
        unsigned n = (unsigned)strlen(manifest.names[i]) + 1u;
        r->name_at = (uint8_t)route_used;
        r->mod = (uint8_t)m;
        memcpy(route_names + route_used, manifest.names[i], n);
        route_used += n;
    }
    return 0;
}
static int add_program(const char *filename)
{
    size_t n = strlen(filename);
    if (!is_edl(filename) || n > 12 || module_count >= SHELL_MAX_MODULES)
        return -1;
    for (unsigned i = 0; i < module_count; i++)
        if (ci_equal(filename, modules[i].name))
            return -1;
    memcpy(modules[module_count].name, filename, n + 1);
    modules[module_count++].bundle = 0;
    return 0;
}
static void scan_content(int (*add)(const char *filename))
{
    struct shell_dirent entries[8];
    int total = host_fs_list(content, 0, entries, 8);
    if (total < 0)
        return;
    for (unsigned first = 0; first < (unsigned)total; first += 8)
    {
        if (host_fs_list(content, first, entries, 8) < 0)
            break;
        for (unsigned i = 0; i < 8 && first + i < (unsigned)total; i++)
            if (!entries[i].directory)
                add(entries[i].name);
    }
}
/* Rebuilt on demand so files added since boot show up. Command bundles take
   slots first, so user programs can never crowd them out. */
static void discover(void)
{
    module_count = route_count = route_used = 0;
    scan_content(add_bundle);
    scan_content(add_program);
}
static int change_dir(const char *s)
{
    char full[EDL_PATH_MAX];
    if (resolve(s, full) || !host_fs_dir_exists(full))
        return -1;
    memcpy(cwd, full, strlen(full) + 1);
    return 0;
}
/* Diagnostic for firmware-specific controls not named by gint's keycodes.
   In particular, EX-word volume rockers may not have a public enum value. */
static void scan_keys(void)
{
    println("Raw keys: press EXIT to return.");
    draw_terminal();
    for (;;)
    {
        key_event_t ev = waitevent(NULL);
        if (ev.type == KEYEV_NONE)
            continue;
        if (ev.type != KEYEV_DOWN)
            continue;
        if (ev.key == KEY_EXIT)
            break;
        char msg[32];
        snprintf(msg, sizeof msg, "physical key: 0x%02x", (unsigned)ev.key);
        println(msg);
        draw_terminal();
    }
}
#define SHELL_EXIT_REQUEST 9999
#define CC_INPUT_MAX 6u

static int has_separator(const char *s)
{
    return strchr(s, '/') || strchr(s, '\\');
}
static int file_present(const char *path)
{
    return host_fs_size(path) > 0;
}
/* Search order for a name that no bundle declares: an explicit path as given;
   otherwise the current directory, then the add-in folder. */
static int find_program(const char *name, char out[EDL_PATH_MAX])
{
    size_t n = strlen(name);
    if (has_separator(name))
    {
        char given[SHELL_LINE_SIZE + 4];
        if (n >= SHELL_LINE_SIZE)
            return -1;
        memcpy(given, name, n + 1);
        if (!is_edl(name))
            memcpy(given + n, ".edl", 5);
        return !resolve(given, out) && file_present(out) ? 0 : -1;
    }
    char leaf[13];
    if (is_edl(name))
    {
        if (n > 12)
            return -1;
        memcpy(leaf, name, n + 1);
    }
    else
    {
        if (!n || n > 8 || strchr(name, '.'))
            return -1;
        memcpy(leaf, name, n);
        memcpy(leaf + n, ".edl", 5);
    }
    if (!combine(out, cwd, leaf) && file_present(out))
        return 0;
    /* A slot keeps the file's real case; internal storage may care. */
    for (unsigned i = 0; i < module_count; i++)
        if (ci_equal(leaf, modules[i].name))
            return !combine(out, content, modules[i].name) && file_present(out) ? 0 : -1;
    return !combine(out, content, leaf) && file_present(out) ? 0 : -1;
}
/* Programs in the current directory, when it is not the add-in folder. */
static void list_local_programs(void)
{
    if (ci_equal(cwd, content))
        return;
    struct shell_dirent entries[8];
    int total = host_fs_list(cwd, 0, entries, 8);
    unsigned shown = 0;
    for (unsigned first = 0; total > 0 && first < (unsigned)total; first += 8)
    {
        if (host_fs_list(cwd, first, entries, 8) < 0)
            break;
        for (unsigned i = 0; i < 8 && first + i < (unsigned)total; i++)
        {
            size_t n = strlen(entries[i].name);
            if (entries[i].directory || !is_edl(entries[i].name) || n > 12)
                continue;
            if (!shown++)
                print("here: ");
            entries[i].name[n - 4] = 0;
            print(entries[i].name);
            print(" ");
        }
    }
    if (shown)
        new_line();
}
static void show_help(void)
{
    discover();
    println("builtins: cd pwd help clear history modules keyscan cc exit");
    print("applets: ");
    for (unsigned i = 0; i < route_count; i++)
    {
        print(route_names + routes[i].name_at);
        print((i + 1) % 6 == 0 ? "\n" : " ");
    }
    new_line();
    print("programs: ");
    for (unsigned i = 0; i < module_count; i++)
    {
        if (modules[i].bundle)
            continue;
        char stem[13];
        size_t n = strlen(modules[i].name) - 4;
        memcpy(stem, modules[i].name, n);
        stem[n] = 0;
        print(stem);
        print(" ");
    }
    new_line();
    list_local_programs();
}
static void show_modules(void)
{
    discover();
    for (unsigned i = 0; i < module_count; i++)
    {
        print(modules[i].name);
        println(modules[i].bundle ? "" : "  (program)");
    }
    char msg[32];
    snprintf(msg, sizeof msg, "%u of %u slots used", module_count, SHELL_MAX_MODULES);
    println(msg);
}
/* Run the EDL at image_path with the given arguments. */
static int launch(int argc, const char *const *argv)
{
    print("loading ");
    print(strrchr(image_path, '\\') + 1);
    println("...");
    draw_terminal(); /* Show progress before slow cache flush and ELF I/O. */
    api.command = argv[0];
    api.argc = argc;
    api.argv = argv;
    api.edl.arena_start = edl_active_arena.arena_start;
    api.edl.arena_end = edl_active_arena.arena_end;
    api.edl.stack_start = edl_active_arena.stack_start;
    api.edl.stack_end = edl_active_arena.stack_end;
    uint32_t clock_begin = rtc_ticks();
    /* Payload arena may contain dirty data left by the previous applet. */
#ifdef __sh__ /* host-side tests build this file natively */
    for (uint32_t p = api.edl.arena_start; p < api.edl.stack_end; p += 32)
        __asm__ volatile("ocbp @%0" ::"r"(p) : "memory");
    __asm__ volatile("synco" ::: "memory");
#endif
    uint32_t clock_flushed = rtc_ticks();
    struct edl_image image;
    int rc = edl_load(image_path, &image);
    uint32_t clock_loaded = rtc_ticks(), clock_synced = clock_loaded;
    if (!rc)
    {
        edl_sync_code();
        clock_synced = rtc_ticks();
        *(volatile uint32_t *)(uintptr_t)api.edl.stack_start = 0x45444c53;
        clearevents();
        console_refresh_valid = 0;
        console_dirty = 0;
        in_applet = 1;
        rc = edl_invoke(image.entry, &api.edl, api.edl.stack_end);
        in_applet = 0;
        edl_gint_cleanup();
        if (*(volatile uint32_t *)(uintptr_t)api.edl.stack_start != 0x45444c53)
        {
            println("FATAL: payload stack canary destroyed");
            return -12;
        }
        clearevents();
    }
    uint32_t clock_done = rtc_ticks();
    char timing[115];
    snprintf(timing, sizeof timing, "time: cache %ums, ELF %ums, icache %ums, applet %ums",
             elapsed_ms(clock_begin, clock_flushed), elapsed_ms(clock_flushed, clock_loaded),
             elapsed_ms(clock_loaded, clock_synced), elapsed_ms(clock_synced, clock_done));
    println(timing);
    if (rc)
    {
        char msg[50];
        snprintf(msg, sizeof msg, "applet exit status: %d", rc);
        println(msg);
    }
    return rc == SHELL_EXIT_REQUEST ? -1 : rc; /* a program cannot exit the shell */
}
/* Run one of the installed build tools, never a same-named file elsewhere. */
static int run_tool(const char *file, int argc, const char *const *argv)
{
    if (combine(image_path, content, file) || !file_present(image_path))
    {
        print("cc: not installed: ");
        println(file);
        return -1;
    }
    return launch(argc, argv);
}
/* "dir/main.c" + ".obj" -> "main.obj"; -1 if the stem does not fit 8.3 */
static int output_name(const char *source, const char *suffix, char out[13])
{
    const char *leaf = source;
    for (const char *p = source; *p; p++)
        if (*p == '/' || *p == '\\')
            leaf = p + 1;
    const char *dot = strrchr(leaf, '.');
    size_t n = dot ? (size_t)(dot - leaf) : strlen(leaf);
    if (!n || n > 8)
        return -1;
    memcpy(out, leaf, n);
    memcpy(out + n, suffix, strlen(suffix) + 1);
    return 0;
}
/* cc [-o out.edl] file.c ... [file.obj ...]
   The compiler fills the whole payload arena, so compiling and linking are
   separate launches; this builtin chains them. */
static int compile_and_link(int argc, const char *const *argv)
{
    const char *inputs[CC_INPUT_MAX], *output = NULL;
    char objects[CC_INPUT_MAX][13], default_output[13];
    unsigned count = 0;
    for (int i = 1; i < argc; i++)
    {
        if (!strcmp(argv[i], "-o") && i + 1 < argc)
        {
            output = argv[++i];
            continue;
        }
        if (argv[i][0] == '-' || count == CC_INPUT_MAX)
        {
            count = 0;
            break;
        }
        inputs[count++] = argv[i];
    }
    if (!count)
    {
        println("usage: cc [-o out.edl] file.c ... [file.obj ...]");
        return -1;
    }
    if (!output)
    {
        if (output_name(inputs[0], ".edl", default_output))
            goto bad_name;
        output = default_output;
    }
    for (unsigned i = 0; i < count; i++)
    {
        size_t n = strlen(inputs[i]);
        if (n < 2 || !ci_equal(inputs[i] + n - 2, ".c"))
            continue; /* already an object */
        if (output_name(inputs[i], ".obj", objects[i]))
            goto bad_name;
        const char *compile[] = {"sh4cc", inputs[i], "-o", objects[i]};
        int rc = run_tool("sh4cc.edl", 4, compile);
        if (rc)
            return rc;
        inputs[i] = objects[i];
    }
    const char *link[4 + CC_INPUT_MAX] = {"shlink", "-o", output, "edlrt.obj"};
    for (unsigned i = 0; i < count; i++)
        link[4 + i] = inputs[i];
    int rc = run_tool("shlink.edl", 4 + (int)count, link);
    if (!rc)
    {
        print("cc: built ");
        println(output);
    }
    return rc;
bad_name:
    println("cc: names must be 8.3 (stem of 8 characters at most)");
    return -1;
}
static int run_command(char *line)
{
    const char *argv[SHELL_MAX_ARGS] = {0};
    int argc = shell_parse(line, argv);
    if (argc < 0)
    {
        println("syntax: unmatched quote or too many arguments");
        return -1;
    }
    if (!argc)
        return 0;
    if (ci_equal(argv[0], "exit"))
        return SHELL_EXIT_REQUEST;
    if (ci_equal(argv[0], "cd"))
    {
        if (argc > 2 || change_dir(argc > 1 ? argv[1] : content))
            println("cd: directory not found");
        return 0;
    }
    if (ci_equal(argv[0], "pwd"))
    {
        println(cwd);
        return 0;
    }
    if (ci_equal(argv[0], "clear"))
    {
        shell_term_init();
        return 0;
    }
    if (ci_equal(argv[0], "history"))
    {
        for (unsigned i = 0; i < shell_history_count(&history); i++)
        {
            char prefix[16];
            snprintf(prefix, sizeof prefix, "%u  ", i + 1);
            print(prefix);
            println(shell_history_get(&history, i));
        }
        return 0;
    }
    if (ci_equal(argv[0], "help"))
    {
        show_help();
        return 0;
    }
    if (ci_equal(argv[0], "keyscan"))
    {
        scan_keys();
        return 0;
    }
    if (ci_equal(argv[0], "modules"))
    {
        show_modules();
        return 0;
    }
    if (ci_equal(argv[0], "cc"))
        return compile_and_link(argc, argv);
    for (unsigned i = 0; i < route_count; i++)
    {
        if (!ci_equal(argv[0], route_names + routes[i].name_at))
            continue;
        if (combine(image_path, content, modules[routes[i].mod].name))
            return -1;
        return launch(argc, argv);
    }
    if (!find_program(argv[0], image_path))
        return launch(argc, argv);
    println("command not found; type help");
    return -1;
}
static int finish_session(void)
{
#ifdef __sh__
    edl_reboot();
#else
    touch_exword_quit();
    return -2;
#endif
}

int main(void)
{
    uint32_t boot_begin = rtc_ticks();
    shell_term_init();
    shell_history_init(&history);
    dclear(DARK);
    dtext(20, 22, WHITE, "Toybox: initializing Edelweiss...");
    dupdate();
    int rc = edl_profile_init();
    uint32_t boot_profile = rtc_ticks();
    if (rc)
    {
        char msg[60];
        snprintf(msg, sizeof msg, "No usable SDRAM arena (%d)", rc);
        dtext(20, 48, WHITE, msg);
        dupdate();
        while (read_key() != SHELL_KEY_ESC)
        {
        }
        return finish_session();
    }
    int locate_rc = content_location();
    uint32_t boot_content = rtc_ticks();
    if (locate_rc)
    {
        dtext(20, 48, WHITE, "No EDL package content found");
        dupdate();
        while (read_key() != SHELL_KEY_ESC)
        {
        }
        edl_profile_release();
        return finish_session();
    }
    memcpy(cwd, content, strlen(content) + 1);
    init_api();
    discover();
    uint32_t boot_discovered = rtc_ticks();
    char timing[110];
    snprintf(timing, sizeof timing, "boot: profile %ums, locate %ums, modules %ums",
             elapsed_ms(boot_begin, boot_profile), elapsed_ms(boot_profile, boot_content),
             elapsed_ms(boot_content, boot_discovered));
    println(timing);
    println("EX-word Toybox shell (experimental)");
    println("Physical QWERTY; AUDIO=touch; PGUP/PGDN=scroll.");
    println("DEL=backspace  EXIT=ESC  EXE=enter.");
    println("ZOOM=space  JUMP=tab  HISTORY=recall.");
    if (!route_count)
        println("No valid .edl command modules found.");
    for (;;)
    {
        draw_terminal();
        int key = read_key();
        if (key == SHELL_KEY_ENTER)
        {
            input[input_len] = 0;
            shell_history_push(&history, input); /* Before parser tokenizes it. */
            print("EX> ");
            println(input);
            input_len = input_cursor = 0;
            int rc = run_command(input);
            input[0] = 0;
            if (rc == SHELL_EXIT_REQUEST)
                break;
        }
        else if (key == SHELL_KEY_BACK)
        {
            if (input_cursor)
            {
                memmove(input + input_cursor - 1, input + input_cursor,
                        input_len - input_cursor + 1);
                input_cursor--;
                input_len--;
            }
        }
        else if (key == SHELL_KEY_LEFT)
        {
            if (input_cursor)
                input_cursor--;
        }
        else if (key == SHELL_KEY_RIGHT)
        {
            if (input_cursor < input_len)
                input_cursor++;
        }
        else if (key == SHELL_KEY_ESC)
        {
            input_len = input_cursor = 0;
            input[0] = 0;
        }
        else if (key == SHELL_KEY_UP || key == SHELL_KEY_DOWN)
        {
            const char *line = key == SHELL_KEY_UP ? shell_history_up(&history, input)
                                                   : shell_history_down(&history);
            if (line)
            {
                strncpy(input, line, sizeof input - 1);
                input[sizeof input - 1] = 0;
                input_len = input_cursor = (unsigned)strlen(input);
            }
        }
        else if ((key == '\t' || (key >= 32 && key < 127)) && input_len + 1 < sizeof input)
        {
            memmove(input + input_cursor + 1, input + input_cursor, input_len - input_cursor + 1);
            input[input_cursor++] = (char)key;
            input_len++;
        }
    }
    edl_profile_release();
    return finish_session();
}
