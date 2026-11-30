#ifndef TOYBOX_EDITOR_SYNTAX_H
#define TOYBOX_EDITOR_SYNTAX_H
#include <stdint.h>
/* Line-at-a-time colouring for C, JavaScript and Python. No allocation, linear
   time, never reads outside the given line. This is a colouriser, not a parser. */
enum syntax_language
{
    SYNTAX_NONE,
    SYNTAX_C,
    SYNTAX_JS,
    SYNTAX_PYTHON
};
enum syntax_class
{
    HL_TEXT,
    HL_KEYWORD,
    HL_TYPE,
    HL_STRING,
    HL_COMMENT,
    HL_NUMBER,
    HL_PREPROCESSOR,
    HL_COUNT
};
/* What continues onto the next line; 0 is plain code. */
enum syntax_state
{
    SYNTAX_CODE,
    SYNTAX_BLOCK_COMMENT,
    SYNTAX_LINE_COMMENT,
    SYNTAX_SINGLE,
    SYNTAX_DOUBLE,
    SYNTAX_TEMPLATE,
    SYNTAX_TRIPLE_SINGLE,
    SYNTAX_TRIPLE_DOUBLE
};
/* Language from the file extension (.c .h .js .mjs .py). */
int syntax_for_path(const char *path);
/* Scan one line of `length` bytes (without its newline) starting in `state`.
   classes[i] receives the class of byte first+i for i < capacity (it may be NULL
   when only the state is wanted). Returns the state for the next line. */
unsigned syntax_line(int language, unsigned state, const char *line, unsigned length,
                     unsigned first, uint8_t *classes, unsigned capacity);
#endif
