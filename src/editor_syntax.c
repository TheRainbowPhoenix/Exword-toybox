#include "editor_syntax.h"

/* Space separated, with a space at both ends. */
static const char c_keywords[] =
    " asm auto break case const continue default do else enum extern for goto if inline "
    "register return sizeof static struct switch typedef union volatile while __asm__ ";
static const char c_types[] =
    " bool char double float int long short signed unsigned void size_t ssize_t int8_t int16_t "
    "int32_t int64_t uint8_t uint16_t uint32_t uint64_t uintptr_t NULL true false ";
static const char js_keywords[] =
    " async await break case catch class const continue debugger default delete do else export "
    "extends finally for from function if import in instanceof let new of return static super "
    "switch this throw try typeof var void while with yield ";
static const char js_types[] =
    " true false null undefined NaN Infinity Array Boolean Date Error JSON Math Number Object "
    "Promise RegExp String console print ";
static const char py_keywords[] =
    " and as assert async await break class continue def del elif else except finally for from "
    "global if import in is lambda nonlocal not or pass raise return try while with yield ";
static const char py_types[] =
    " True False None self int float str bytes bool list dict set tuple len range print open ";

struct scan
{
    const char *line;
    unsigned length, first, capacity;
    uint8_t *classes;
};

static void paint(struct scan *s, unsigned from, unsigned to, int class)
{
    if (!s->classes)
        return;
    if (from < s->first)
        from = s->first;
    for (unsigned i = from; i < to && i - s->first < s->capacity; i++)
        s->classes[i - s->first] = (uint8_t)class;
}
static char at(const struct scan *s, unsigned i)
{
    return i < s->length ? s->line[i] : 0;
}
static int digit(char c)
{
    return c >= '0' && c <= '9';
}
static int word_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$' || digit(c);
}
static int space(char c)
{
    return c == ' ' || c == '\t' || c == '\r';
}
static int listed(const char *list, const char *word, unsigned n)
{
    for (const char *p = list; *p; p++)
    {
        if (*p != ' ')
            continue;
        unsigned i = 0;
        while (i < n && p[1 + i] == word[i])
            i++;
        if (i == n && p[1 + i] == ' ')
            return 1;
    }
    return 0;
}
static int lower(int c)
{
    return c >= 'A' && c <= 'Z' ? c + 32 : c;
}
int syntax_for_path(const char *path)
{
    const char *dot = 0;
    for (const char *p = path; *p; p++)
    {
        if (*p == '.')
            dot = p + 1;
        else if (*p == '\\' || *p == '/')
            dot = 0;
    }
    if (!dot)
        return SYNTAX_NONE;
    char ext[5] = {0};
    for (unsigned i = 0; dot[i]; i++)
    {
        if (i == 3)
            return SYNTAX_NONE;
        ext[i] = (char)lower(dot[i]);
    }
    if ((ext[0] == 'c' || ext[0] == 'h') && !ext[1])
        return SYNTAX_C;
    if (ext[0] == 'j' && ext[1] == 's' && !ext[2])
        return SYNTAX_JS;
    if (ext[0] == 'm' && ext[1] == 'j' && ext[2] == 's')
        return SYNTAX_JS;
    if (ext[0] == 'p' && ext[1] == 'y' && !ext[2])
        return SYNTAX_PYTHON;
    return SYNTAX_NONE;
}
/* Consume a comment or string that is open in `state`, from position i.
   Returns the position after it, and updates state (SYNTAX_CODE once closed). */
static unsigned inside(struct scan *s, unsigned i, unsigned *state)
{
    unsigned from = i;
    if (*state == SYNTAX_LINE_COMMENT)
    {
        paint(s, from, s->length, HL_COMMENT);
        if (!s->length || s->line[s->length - 1] != '\\')
            *state = SYNTAX_CODE;
        return s->length;
    }
    if (*state == SYNTAX_BLOCK_COMMENT)
    {
        while (i < s->length && !(s->line[i] == '*' && at(s, i + 1) == '/'))
            i++;
        if (i < s->length)
        {
            i += 2;
            *state = SYNTAX_CODE;
        }
        paint(s, from, i, HL_COMMENT);
        return i;
    }
    int triple = *state == SYNTAX_TRIPLE_SINGLE || *state == SYNTAX_TRIPLE_DOUBLE;
    char quote = *state == SYNTAX_TEMPLATE                                   ? '`'
                 : *state == SYNTAX_SINGLE || *state == SYNTAX_TRIPLE_SINGLE ? '\''
                                                                             : '"';
    int continued = 0;
    while (i < s->length)
    {
        if (s->line[i] == '\\')
        {
            continued = i + 1 == s->length;
            i += 2;
            continue;
        }
        if (s->line[i] == quote && (!triple || (at(s, i + 1) == quote && at(s, i + 2) == quote)))
        {
            i += triple ? 3 : 1;
            *state = SYNTAX_CODE;
            break;
        }
        i++;
    }
    if (i > s->length)
        i = s->length;
    paint(s, from, i, HL_STRING);
    /* ordinary quotes end with the line unless it ends in a backslash */
    if ((*state == SYNTAX_SINGLE || *state == SYNTAX_DOUBLE) && !continued)
        *state = SYNTAX_CODE;
    return i;
}
/* A JavaScript regular expression literal can hold quotes and comment openers. */
static unsigned regex_end(const struct scan *s, unsigned i)
{
    int bracket = 0;
    for (unsigned k = i + 1; k < s->length; k++)
    {
        char c = s->line[k];
        if (c == '\\')
            k++;
        else if (c == '[')
            bracket = 1;
        else if (c == ']')
            bracket = 0;
        else if (c == '/' && !bracket)
            return k + 1;
    }
    return 0;
}
static int regex_may_start(const struct scan *s, unsigned i)
{
    while (i && space(s->line[i - 1]))
        i--;
    if (!i)
        return 1;
    for (const char *p = "(,=:[!&|?{};+-*<>~^%"; *p; p++)
        if (s->line[i - 1] == *p)
            return 1;
    return 0;
}
unsigned syntax_line(int language, unsigned state, const char *line, unsigned length,
                     unsigned first, uint8_t *classes, unsigned capacity)
{
    struct scan s = {line, length, first, capacity, classes};
    if (classes)
        for (unsigned i = 0; i < capacity; i++)
            classes[i] = HL_TEXT;
    if (language == SYNTAX_NONE)
        return SYNTAX_CODE;
    int python = language == SYNTAX_PYTHON;
    int only_space = 1; /* nothing but blanks so far: for '#' and '@' */
    unsigned i = 0;
    if (state != SYNTAX_CODE)
    {
        i = inside(&s, 0, &state);
        only_space = 0;
    }
    while (i < length)
    {
        char c = line[i], next = at(&s, i + 1);
        if (space(c))
        {
            i++;
            continue;
        }
        if (python && c == '#')
        {
            paint(&s, i, length, HL_COMMENT);
            break;
        }
        if (!python && c == '/' && (next == '/' || next == '*'))
        {
            state = next == '/' ? SYNTAX_LINE_COMMENT : SYNTAX_BLOCK_COMMENT;
            paint(&s, i, i + 2, HL_COMMENT);
            i = inside(&s, i + 2, &state);
        }
        else if (language == SYNTAX_JS && c == '/' && regex_may_start(&s, i) && regex_end(&s, i))
        {
            unsigned end = regex_end(&s, i);
            paint(&s, i, end, HL_STRING);
            i = end;
        }
        else if (c == '"' || c == '\'' || (c == '`' && language == SYNTAX_JS))
        {
            unsigned open = 1;
            if (c == '`')
                state = SYNTAX_TEMPLATE;
            else if (python && next == c && at(&s, i + 2) == c)
            {
                state = c == '\'' ? SYNTAX_TRIPLE_SINGLE : SYNTAX_TRIPLE_DOUBLE;
                open = 3;
            }
            else
                state = c == '\'' ? SYNTAX_SINGLE : SYNTAX_DOUBLE;
            paint(&s, i, i + open, HL_STRING);
            i = inside(&s, i + open, &state);
        }
        else if (language == SYNTAX_C && c == '#' && only_space)
        {
            unsigned end = i + 1;
            while (space(at(&s, end)))
                end++;
            while (word_char(at(&s, end)))
                end++;
            paint(&s, i, end, HL_PREPROCESSOR);
            i = end;
            /* #include <file.h> */
            while (space(at(&s, i)))
                i++;
            if (at(&s, i) == '<')
            {
                end = i;
                while (end < length && line[end] != '>')
                    end++;
                if (end < length)
                    end++;
                paint(&s, i, end, HL_STRING);
                i = end;
            }
        }
        else if (python && c == '@' && only_space)
        {
            unsigned end = i + 1;
            while (word_char(at(&s, end)) || at(&s, end) == '.')
                end++;
            paint(&s, i, end, HL_PREPROCESSOR);
            i = end;
        }
        else if (digit(c) || (c == '.' && digit(next)))
        {
            unsigned end = i + 1;
            while (word_char(at(&s, end)) || at(&s, end) == '.')
                end++;
            paint(&s, i, end, HL_NUMBER);
            i = end;
        }
        else if (word_char(c))
        {
            unsigned end = i + 1;
            while (word_char(at(&s, end)))
                end++;
            unsigned n = end - i;
            char quote = at(&s, end);
            /* Python string prefixes: r'' b'' f'' rb'' ... */
            if (python && n <= 2 && (quote == '"' || quote == '\''))
            {
                unsigned k = 0;
                while (k < n && (lower(line[i + k]) == 'r' || lower(line[i + k]) == 'b' ||
                                 lower(line[i + k]) == 'f' || lower(line[i + k]) == 'u'))
                    k++;
                if (k == n)
                {
                    paint(&s, i, end, HL_STRING);
                    i = end;
                    only_space = 0;
                    continue;
                }
            }
            const char *keywords = python                  ? py_keywords
                                   : language == SYNTAX_JS ? js_keywords
                                                           : c_keywords;
            const char *types = python ? py_types : language == SYNTAX_JS ? js_types : c_types;
            if (!classes || n > 16)
                ; /* only the state is wanted: nothing to look up */
            else if (listed(keywords, line + i, n))
                paint(&s, i, end, HL_KEYWORD);
            else if (listed(types, line + i, n))
                paint(&s, i, end, HL_TYPE);
            i = end;
        }
        else
            i++;
        only_space = 0;
    }
    return state;
}
