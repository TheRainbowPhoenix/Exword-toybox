/* Minimal, real editable text buffer with vi-style and nano-style key bindings.
   This is intentionally a small EX-word editor, not BusyBox's vi.c or GNU nano.
   A full BusyBox vi port still requires tty/termios compatibility.

   Text is drawn with the editor's own monospace font through the blit service,
   so columns line up whatever font the shell uses. */
#include "module_util.h"
#include "shell_format.h"
#include "editor_font.h"
#include "editor_syntax.h"

/* Hard limits. A longer file is shown (its first MAX_TEXT bytes) read-only, so
   it can never be saved truncated; colouring is off for large buffers because
   it rescans from the start of the file on every redraw. */
#define MAX_TEXT 65536u
#define HIGHLIGHT_MAX 49152u

#define SCREEN_WIDTH 528
#define MARGIN 3
#define TEXT_COLUMNS ((SCREEN_WIDTH - 2 * MARGIN) / FONT_WIDTH)
#define BAR_HEIGHT 15
#define TAB_WIDTH 4u

#define INK 0x0841
#define WHITE 0xffff
#define BAR 0x2273
#define STATUS 0xe71c
#define CURSOR 0xf800

__attribute__((used, section(".edl.cmd"), aligned(4)))
const struct shell_manifest shell_commands = {.magic = SHELL_MANIFEST_MAGIC,
                                              .version = SHELL_MANIFEST_VERSION,
                                              .count = 2,
                                              .names = {"vi", "nano"}};

/* RGB565 on white, indexed by enum syntax_class */
static const uint16_t class_color[HL_COUNT] = {
    INK,    /* text */
    0x01d9, /* keyword: blue */
    0x0410, /* type and built-in: teal */
    0x1c43, /* string: green */
    0x7bef, /* comment: grey */
    0xb81f, /* number: magenta */
    0xbb40, /* preprocessor and decorator: orange */
};

static char data[MAX_TEXT + 1];
static unsigned len, cursor, top_line, left_column, page_rows;
static int dirty, nano, insert_mode, command_mode, read_only, language, pending;
static char colon[24], message[64];
static unsigned colon_len;
static const struct shell_api *sh;
static char path[EDL_PATH_MAX];
static uint16_t row_pixels[SCREEN_WIDTH * FONT_HEIGHT];
static uint8_t row_classes[TEXT_COLUMNS * 2 + TAB_WIDTH];
/* colouring state at the line starting at state_at, so that a redraw does not
   rescan the file from its start; edits before it reset it */
static unsigned state_at, state_value;

static void set_message(const char *s)
{
    unsigned n = 0;
    while (s[n] && n < sizeof message - 1)
    {
        message[n] = s[n];
        n++;
    }
    message[n] = 0;
}

/* ---- buffer ---- */
static unsigned line_begin(unsigned at)
{
    while (at && data[at - 1] != '\n')
        at--;
    return at;
}
static unsigned line_end(unsigned at)
{
    while (at < len && data[at] != '\n')
        at++;
    return at;
}
static unsigned lines_before(unsigned at)
{
    unsigned n = 0;
    for (unsigned i = 0; i < at; i++)
        if (data[i] == '\n')
            n++;
    return n;
}
static unsigned line_start_for(unsigned row)
{
    unsigned pos = 0;
    while (row-- && pos < len)
    {
        while (pos < len && data[pos] != '\n')
            pos++;
        if (pos < len)
            pos++;
    }
    return pos;
}
/* screen column of byte `to` on the line starting at `from` */
static unsigned column_of(unsigned from, unsigned to)
{
    unsigned column = 0;
    for (unsigned i = from; i < to; i++)
        column += data[i] == '\t' ? TAB_WIDTH - column % TAB_WIDTH : 1;
    return column;
}
/* byte on the line starting at `from` that covers screen column `wanted` */
static unsigned at_column(unsigned from, unsigned wanted)
{
    unsigned column = 0, i = from;
    while (i < len && data[i] != '\n')
    {
        column += data[i] == '\t' ? TAB_WIDTH - column % TAB_WIDTH : 1;
        if (column > wanted)
            break;
        i++;
    }
    return i;
}
static void move_vertical(int direction)
{
    unsigned begin = line_begin(cursor), column = column_of(begin, cursor);
    if (direction < 0)
    {
        if (begin)
            cursor = at_column(line_begin(begin - 1), column);
    }
    else
    {
        unsigned end = line_end(cursor);
        if (end < len)
            cursor = at_column(end + 1, column);
    }
}
static int word_byte(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}
static int blank_byte(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}
static void next_word(void)
{
    if (cursor < len && word_byte(data[cursor]))
        while (cursor < len && word_byte(data[cursor]))
            cursor++;
    else
        while (cursor < len && !word_byte(data[cursor]) && !blank_byte(data[cursor]))
            cursor++;
    while (cursor < len && blank_byte(data[cursor]))
        cursor++;
}
static void previous_word(void)
{
    while (cursor && blank_byte(data[cursor - 1]))
        cursor--;
    if (cursor && word_byte(data[cursor - 1]))
        while (cursor && word_byte(data[cursor - 1]))
            cursor--;
    else
        while (cursor && !word_byte(data[cursor - 1]) && !blank_byte(data[cursor - 1]))
            cursor--;
}
static int writable(void)
{
    if (read_only)
        set_message("Read-only: file is over 64 KiB");
    return !read_only;
}
static void text_changed(unsigned at)
{
    if (at < state_at)
        state_at = state_value = 0;
    dirty = 1;
}
static void insert_char(char c)
{
    if (!writable())
        return;
    if (len >= MAX_TEXT)
    {
        set_message("File buffer full (64 KiB)");
        return;
    }
    for (unsigned i = len; i > cursor; i--)
        data[i] = data[i - 1];
    text_changed(cursor);
    data[cursor++] = c;
    data[++len] = 0;
}
static void delete_range(unsigned from, unsigned to)
{
    if (from >= to || to > len || !writable())
        return;
    for (unsigned i = to; i <= len; i++)
        data[i - (to - from)] = data[i];
    len -= to - from;
    if (cursor >= to)
        cursor -= to - from;
    else if (cursor > from)
        cursor = from;
    text_changed(from);
}
/* new line with the indentation of the current one */
static void insert_newline(void)
{
    unsigned begin = line_begin(cursor), indent = 0;
    while (begin + indent < cursor && (data[begin + indent] == ' ' || data[begin + indent] == '\t'))
        indent++;
    insert_char('\n');
    for (unsigned i = 0; i < indent; i++)
        insert_char(data[begin + i]);
}
static void delete_line(void)
{
    unsigned begin = line_begin(cursor), end = line_end(cursor);
    if (end < len)
        end++;
    else if (begin)
        begin--; /* last line: take the newline before it */
    delete_range(begin, end);
    cursor = line_begin(cursor < len ? cursor : len);
}

/* ---- drawing ---- */
static void clear_row(uint16_t background)
{
    for (unsigned i = 0; i < SCREEN_WIDTH * FONT_HEIGHT; i++)
        row_pixels[i] = background;
}
static void put_glyph(int x, unsigned char c, uint16_t color)
{
    const uint8_t *glyph = editor_font[c >= 32 && c < 127 ? c - 32 : 95];
    uint16_t *out = row_pixels + x;
    for (unsigned y = 0; y < FONT_HEIGHT; y++, out += SCREEN_WIDTH)
        for (unsigned bit = 0; bit < FONT_WIDTH; bit++)
            if (glyph[y] & (0x80u >> bit))
                out[bit] = color;
}
static void put_cells(int x, int width, uint16_t color)
{
    for (unsigned y = 0; y < FONT_HEIGHT; y++)
        for (int i = 0; i < width; i++)
            row_pixels[y * SCREEN_WIDTH + (unsigned)(x + i)] = color;
}
static void put_string(unsigned column, const char *s, uint16_t color)
{
    for (; *s && column < TEXT_COLUMNS; s++, column++)
        put_glyph(MARGIN + (int)column * FONT_WIDTH, (unsigned char)*s, color);
}
static void blit_row(int y)
{
    sh->edl.blit(0, y, SCREEN_WIDTH, FONT_HEIGHT, row_pixels);
}
static unsigned append(char *out, unsigned n, unsigned limit, const char *s)
{
    while (*s && n + 1 < limit)
        out[n++] = *s++;
    out[n] = 0;
    return n;
}
static unsigned append_number(char *out, unsigned n, unsigned limit, unsigned value)
{
    char digits[12];
    unsigned k = sizeof digits - 1;
    digits[k] = 0;
    do
    {
        digits[--k] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    return append(out, n, limit, digits + k);
}
static void draw_title(void)
{
    char right[40];
    const char *name = path;
    for (const char *p = path; *p; p++)
        if (*p == '\\')
            name = p + 1;
    sh->edl.rect(0, 0, SCREEN_WIDTH, BAR_HEIGHT, BAR);
    clear_row(BAR);
    put_string(0, nano ? "nano  ESC: exit" : "vi  :w :q", WHITE);
    put_string(18, name, WHITE);
    unsigned n = append(right, 0, sizeof right, dirty ? "[+] " : "");
    if (read_only)
        n = append(right, n, sizeof right, "[read-only] ");
    if (language != SYNTAX_NONE)
        n = append(right, n, sizeof right,
                   len > HIGHLIGHT_MAX     ? "plain: large file"
                   : language == SYNTAX_C  ? "C"
                   : language == SYNTAX_JS ? "JavaScript"
                                           : "Python");
    put_string(TEXT_COLUMNS - n, right, WHITE);
    blit_row(1);
}
/* one text line; cursor_at is the cursor's byte offset in it, or past it */
static void draw_line(int y, unsigned start, unsigned end, unsigned state, int colored,
                      unsigned cursor_at)
{
    /* first byte that can be visible once scrolled */
    unsigned column = 0, i = start;
    while (i < end)
    {
        unsigned step = data[i] == '\t' ? TAB_WIDTH - column % TAB_WIDTH : 1;
        if (column + step > left_column)
            break;
        column += step;
        i++;
    }
    unsigned first = i - start;
    if (colored)
        syntax_line(language, state, data + start, end - start, first, row_classes,
                    sizeof row_classes);
    clear_row(WHITE);
    for (; i <= end && column < left_column + TEXT_COLUMNS; i++)
    {
        unsigned step = i < end && data[i] == '\t' ? TAB_WIDTH - column % TAB_WIDTH : 1;
        int on_cursor = i - start == cursor_at;
        uint16_t color = INK;
        if (colored && i < end && i - start - first < sizeof row_classes)
            color = class_color[row_classes[i - start - first]];
        if (column >= left_column)
        {
            int x = MARGIN + (int)(column - left_column) * FONT_WIDTH;
            if (on_cursor && !insert_mode)
            {
                put_cells(x, FONT_WIDTH, CURSOR);
                color = WHITE;
            }
            if (i < end && data[i] != '\t' && data[i] != '\r')
                put_glyph(x, (unsigned char)data[i], color);
            if (on_cursor && insert_mode)
                put_cells(x, 2, CURSOR);
        }
        column += step;
    }
    blit_row(y);
}
static void draw_status(int y, unsigned line)
{
    char position[32];
    sh->edl.rect(0, y, SCREEN_WIDTH, BAR_HEIGHT, STATUS);
    clear_row(STATUS);
    if (command_mode)
    {
        char prompt[sizeof colon + 2];
        unsigned n = 0;
        prompt[n++] = ':';
        for (unsigned i = 0; i < colon_len; i++)
            prompt[n++] = colon[i];
        prompt[n] = 0;
        put_string(0, prompt, INK);
        put_cells(MARGIN + (int)n * FONT_WIDTH, 2, CURSOR);
    }
    else if (message[0])
        put_string(0, message, INK);
    else
        put_string(0,
                   nano          ? "ESC: save / discard / cancel"
                   : insert_mode ? "-- INSERT --  ESC: normal"
                                 : "-- NORMAL --  i a o x dd gg G w b :N",
                   INK);
    unsigned n = append(position, 0, sizeof position, "Ln ");
    n = append_number(position, n, sizeof position, line + 1);
    n = append(position, n, sizeof position, "  Col ");
    n = append_number(position, n, sizeof position, column_of(line_begin(cursor), cursor) + 1);
    put_string(TEXT_COLUMNS - n, position, INK);
    blit_row(y + 1);
}
/* tty_size reflects the resident touch keyboard visibility.
   The editor owns the entire 320px screen when it is hidden. */
static int screen_height(void)
{
    unsigned cols = 64, rows = 24;
    if (sh->tty_size)
        sh->tty_size(&cols, &rows);
    return rows >= 24 ? 320 : 205;
}
static void draw_editor(void)
{
    int height = screen_height();
    unsigned visible = (unsigned)(height - 2 * BAR_HEIGHT) / FONT_HEIGHT;
    page_rows = visible;
    unsigned line = lines_before(cursor);
    if (line < top_line)
        top_line = line;
    if (line >= top_line + visible)
        top_line = line - visible + 1;
    unsigned column = column_of(line_begin(cursor), cursor);
    if (column < left_column)
        left_column = column;
    if (column >= left_column + TEXT_COLUMNS)
        left_column = column - TEXT_COLUMNS + 1;

    sh->edl.rect(0, 0, SCREEN_WIDTH, height, WHITE);
    draw_title();
    unsigned at = line_start_for(top_line);
    int colored = language != SYNTAX_NONE && len <= HIGHLIGHT_MAX;
    unsigned state = SYNTAX_CODE;
    if (colored)
    {
        if (state_at > at)
            state_at = state_value = 0;
        while (state_at < at)
        {
            unsigned end = line_end(state_at);
            state_value =
                syntax_line(language, state_value, data + state_at, end - state_at, 0, NULL, 0);
            state_at = end + 1;
        }
        state = state_value;
    }
    int more = 1; /* is there a line at `at`? (also true for the last, empty one) */
    for (unsigned row = 0; row < visible; row++)
    {
        int y = BAR_HEIGHT + (int)row * FONT_HEIGHT;
        if (!more)
        {
            clear_row(WHITE);
            put_string(0, "~", 0x7bef);
            blit_row(y);
            continue;
        }
        unsigned end = line_end(at);
        int cursor_line = top_line + row == line;
        draw_line(y, at, end, state, colored, cursor_line ? cursor - at : (unsigned)-1);
        if (colored)
            state = syntax_line(language, state, data + at, end - at, 0, NULL, 0);
        if (end < len)
            at = end + 1;
        else
            more = 0;
    }
    draw_status(height - BAR_HEIGHT, line);
    sh->edl.present();
}

/* ---- commands ---- */
static int save(void)
{
    if (read_only)
    {
        set_message("Read-only: not saved");
        return -1;
    }
    if (sh->file_write(path, 0, data, len, SHELL_WRITE_CREATE | SHELL_WRITE_TRUNC) != (int)len)
    {
        set_message("Save FAILED. Check storage.");
        return -1;
    }
    dirty = 0;
    set_message("Saved");
    return 0;
}
static int finish_colon(void)
{
    colon[colon_len] = 0;
    command_mode = 0;
    colon_len = 0;
    if (colon[0] >= '0' && colon[0] <= '9')
    {
        unsigned line = 0;
        for (unsigned i = 0; colon[i] >= '0' && colon[i] <= '9'; i++)
            if (line < MAX_TEXT)
                line = line * 10 + (unsigned)(colon[i] - '0');
        unsigned last = lines_before(len);
        if (line)
            line--;
        cursor = line_start_for(line < last ? line : last);
        return 0;
    }
    if (m_equal(colon, "q!"))
        return 1;
    if (m_equal(colon, "q"))
    {
        if (dirty)
        {
            set_message("Modified: :wq or :q! required");
            return 0;
        }
        return 1;
    }
    if (m_equal(colon, "w"))
    {
        save();
        return 0;
    }
    if (m_equal(colon, "wq") || m_equal(colon, "x"))
        return save() == 0;
    set_message("Unknown : command");
    return 0;
}
static void normal_key(int key)
{
    int first = pending;
    pending = 0;
    if (first == 'd' || first == 'g')
    {
        if (key == first && first == 'd')
            delete_line();
        else if (key == first)
            cursor = 0;
        return;
    }
    if (key != SHELL_KEY_ESC && key != ':')
        set_message("");
    switch (key)
    {
    case SHELL_KEY_ESC:
        set_message("");
        break;
    case 'i':
    case 'a':
    case 'A':
    case 'I':
    case 'o':
    case 'O':
        if (!writable())
            break;
        insert_mode = 1;
        if (key == 'a' && cursor < line_end(cursor))
            cursor++;
        else if (key == 'A')
            cursor = line_end(cursor);
        else if (key == 'I')
        {
            cursor = line_begin(cursor);
            while (cursor < len && (data[cursor] == ' ' || data[cursor] == '\t'))
                cursor++;
        }
        else if (key == 'o')
        {
            cursor = line_end(cursor);
            insert_newline();
        }
        else if (key == 'O')
        {
            cursor = line_begin(cursor);
            unsigned before = len;
            insert_char('\n');
            if (len != before) /* not when the buffer is full */
                cursor--;
        }
        break;
    case 'h':
        if (cursor > line_begin(cursor))
            cursor--;
        break;
    case 'l':
        if (cursor < line_end(cursor))
            cursor++;
        break;
    case 'k':
        move_vertical(-1);
        break;
    case 'j':
        move_vertical(1);
        break;
    case 'w':
        next_word();
        break;
    case 'b':
        previous_word();
        break;
    case '0':
        cursor = line_begin(cursor);
        break;
    case '$':
        cursor = line_end(cursor);
        break;
    case 'G':
        cursor = line_begin(len);
        break;
    case 'x':
        if (cursor < len)
            delete_range(cursor, cursor + 1);
        break;
    case 'd':
    case 'g':
        pending = key;
        break;
    case ':':
        command_mode = 1;
        colon_len = 0;
        set_message("");
        break;
    default:
        break;
    }
}
static int editor_loop(void)
{
    for (;;)
    {
        draw_editor();
        int key = sh->read_key();
        if (key == SHELL_KEY_REDRAW)
            continue;
        if (nano && key == SHELL_KEY_ESC)
        {
            set_message("Exit? S=save D=discard C=cancel");
            draw_editor();
            int choice = sh->read_key();
            if (choice == SHELL_KEY_REDRAW)
                continue;
            if (choice == 's' || choice == 'S')
            {
                if (save() == 0)
                    return 0;
            }
            else if (choice == 'd' || choice == 'D')
                return 0;
            else
                set_message("");
            continue;
        }
        if (command_mode)
        {
            if (key == SHELL_KEY_ENTER)
            {
                if (finish_colon())
                    return 0;
            }
            else if (key == SHELL_KEY_ESC)
            {
                command_mode = 0;
                colon_len = 0;
            }
            else if (key == SHELL_KEY_BACK)
            {
                if (colon_len)
                    colon_len--;
            }
            else if (key >= 32 && key < 127 && colon_len + 1 < sizeof colon)
                colon[colon_len++] = (char)key;
            continue;
        }
        if (key == SHELL_KEY_LEFT || key == SHELL_KEY_RIGHT || key == SHELL_KEY_UP ||
            key == SHELL_KEY_DOWN || key == SHELL_KEY_PAGEUP || key == SHELL_KEY_PAGEDOWN)
        {
            pending = 0;
            if (key == SHELL_KEY_LEFT && cursor > line_begin(cursor))
                cursor--;
            if (key == SHELL_KEY_RIGHT && cursor < line_end(cursor))
                cursor++;
            if (key == SHELL_KEY_UP)
                move_vertical(-1);
            if (key == SHELL_KEY_DOWN)
                move_vertical(1);
            if (key == SHELL_KEY_PAGEUP || key == SHELL_KEY_PAGEDOWN)
                for (unsigned i = 1; i < page_rows; i++)
                    move_vertical(key == SHELL_KEY_PAGEUP ? -1 : 1);
            continue;
        }
        if (!nano && !insert_mode)
        {
            normal_key(key);
            continue;
        }
        if (key == SHELL_KEY_ESC)
        {
            insert_mode = 0;
            set_message("");
            continue;
        }
        if (message[0] && !read_only)
            set_message("");
        if (key == SHELL_KEY_BACK)
        {
            if (cursor)
                delete_range(cursor - 1, cursor);
        }
        else if (key == SHELL_KEY_ENTER)
            insert_newline();
        else if (key == '\t' || (key >= 32 && key < 127))
            insert_char((char)key);
    }
}
static int load(void)
{
    int length = sh->file_size(path);
    if (length <= 0)
        return 0; /* new or empty */
    unsigned take = (unsigned)length;
    if (take > MAX_TEXT)
    {
        take = MAX_TEXT;
        read_only = 1;
    }
    if (take > 8192)
    {
        /* the shell reads in small native chunks: say something first */
        set_message("Loading...");
        draw_status(screen_height() - BAR_HEIGHT, 0);
        sh->edl.present();
        set_message("");
    }
    if (sh->edl.read(path, 0, data, take) != (int)take)
    {
        m_line(sh, "editor: cannot read file");
        return -1;
    }
    len = take;
    data[len] = 0;
    for (unsigned i = 0; i < len; i++)
        if (!data[i])
        {
            m_line(sh, "editor: binary data not supported");
            return -1;
        }
    if (read_only)
        set_message("Over 64 KiB: first 64 KiB, read-only");
    return 0;
}
int edl_main(const struct edl_api *edl)
{
    sh = shell_from_edl(edl);
    if (!sh || sh->argc != 2)
    {
        if (sh)
            m_line(sh, "usage: vi FILE / nano FILE");
        return 2;
    }
    if (m_path(sh, sh->argv[1], path))
        return 2;
    if (!sh->edl.blit)
    {
        m_line(sh, "editor: this shell has no blit service");
        return 1;
    }
    nano = m_equal(sh->command, "nano");
    len = cursor = top_line = left_column = colon_len = 0;
    page_rows = 1;
    dirty = command_mode = read_only = pending = 0;
    state_at = state_value = 0;
    insert_mode = nano;
    message[0] = 0;
    data[0] = 0;
    language = syntax_for_path(path);
    if (load())
        return 1;
    return editor_loop();
}
