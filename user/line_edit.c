#include "line_edit.h"

#include <coslib.h>
#include <cos/syscall.h>

#define HISTORY_CAPACITY 32U
#define TERMINAL_COLUMNS 80U

enum edit_key {
    KEY_IGNORE = 256, KEY_LEFT, KEY_RIGHT, KEY_UP, KEY_DOWN, KEY_HOME, KEY_END,
    KEY_DELETE, KEY_WORD_LEFT, KEY_WORD_RIGHT, KEY_EOF,
};

struct editor {
    char *line;
    char draft[COS_PATH_MAX];
    size_t length;
    size_t cursor;
    size_t first;
    size_t history_index;
    bool overflow;
};

static struct {
    char entries[HISTORY_CAPACITY][COS_PATH_MAX];
    size_t oldest;
    size_t count;
    unsigned long first_number;
} history;

static void emit(const char *text)
{
    write(1, text, strlen(text));
}

static const char *history_entry(size_t index)
{
    return history.entries[(history.oldest + index) % HISTORY_CAPACITY];
}

static void copy_line(char *out, const char *line)
{
    do {
        *out++ = *line;
    } while (*line++ != '\0');
}

void history_add(const char *line)
{
    if (*line == '\0' ||
        (history.count != 0 && strcmp(history_entry(history.count - 1), line) == 0)) {
        return;
    }
    size_t slot = (history.oldest + history.count) % HISTORY_CAPACITY;
    if (history.count == HISTORY_CAPACITY) {
        history.oldest = (history.oldest + 1) % HISTORY_CAPACITY;
        ++history.first_number;
    } else {
        ++history.count;
    }
    copy_line(history.entries[slot], line);
}

/* Render the number backwards to avoid depending on a formatting library. */
static char *decimal(char *end, unsigned long value)
{
    do {
        *--end = (char)('0' + value % 10);
        value /= 10;
    } while (value != 0);
    return end;
}

int history_show(void)
{
    for (size_t i = 0; i < history.count; ++i) {
        char number[3 * sizeof(unsigned long) + 1];
        char *end = number + sizeof(number) - 1;
        *end = '\0';
        emit(decimal(end, history.first_number + i + 1));
        emit("  ");
        if (puts(history_entry(i)) < 0) {
            return -1;
        }
    }
    return 0;
}

static int input_byte(void)
{
    struct cos_pollfd input = {.fd = 0, .events = COS_POLLIN};
    for (;;) {
        if (poll(&input, 1, -1) < 0) {
            if (errno == COS_EINTR) {
                continue;
            }
            return KEY_EOF;
        }
        if ((input.revents & COS_POLLIN) == 0) {
            return KEY_EOF;
        }
        unsigned char byte;
        long count = read(0, &byte, 1);
        if (count == 1) {
            return byte;
        }
        if (count == 0 || (errno != COS_EAGAIN && errno != COS_EINTR)) {
            return KEY_EOF;
        }
    }
}

static int escape_key(void)
{
    int byte = input_byte();
    if (byte == 'b' || byte == 'f') {
        return byte == 'b' ? KEY_WORD_LEFT : KEY_WORD_RIGHT;
    }
    if (byte != '[' && byte != 'O') {
        return byte;
    }
    char params[8];
    size_t length = 0;
    bool overflow = false;
    for (;;) {
        byte = input_byte();
        if (byte < 0x20 || byte >= 0x40) {
            break;
        }
        if (length < sizeof(params) - 1) {
            params[length++] = (char)byte;
        } else {
            overflow = true;
        }
    }
    if (byte == KEY_EOF || byte == 3 || byte == '\r' || byte == '\n') {
        return byte;
    }
    if (overflow) {
        return KEY_IGNORE;
    }
    params[length] = '\0';
    if (strcmp(params, "1;5") == 0 && (byte == 'C' || byte == 'D')) {
        return byte == 'C' ? KEY_WORD_RIGHT : KEY_WORD_LEFT;
    }
    if (byte == '~') {
        if (strcmp(params, "1") == 0 || strcmp(params, "7") == 0) {
            return KEY_HOME;
        }
        if (strcmp(params, "4") == 0 || strcmp(params, "8") == 0) {
            return KEY_END;
        }
        return strcmp(params, "3") == 0 ? KEY_DELETE : KEY_IGNORE;
    }
    if (length != 0) {
        return KEY_IGNORE;
    }
    switch (byte) {
    case 'A': return KEY_UP;
    case 'B': return KEY_DOWN;
    case 'C': return KEY_RIGHT;
    case 'D': return KEY_LEFT;
    case 'H': return KEY_HOME;
    case 'F': return KEY_END;
    default: return KEY_IGNORE;
    }
}

static void move_cursor(size_t distance, char direction)
{
    if (distance != 0) {
        char sequence[3 * sizeof(unsigned long) + 4];
        char *end = sequence + sizeof(sequence) - 2;
        end[0] = direction;
        end[1] = '\0';
        char *start = decimal(end, distance);
        *--start = '[';
        *--start = '\033';
        emit(start);
    }
}

static void redraw(const char *prompt, struct editor *editor)
{
    size_t prompt_length = strlen(prompt);
    size_t columns = TERMINAL_COLUMNS - 1 - prompt_length;
    if (editor->cursor < editor->first) {
        editor->first = editor->cursor;
    } else if (editor->cursor - editor->first > columns) {
        editor->first = editor->cursor - columns;
    }
    size_t visible = editor->length - editor->first;
    if (visible > columns) {
        visible = columns;
    }
    emit("\r");
    move_cursor(prompt_length, 'C');
    write(1, editor->line + editor->first, visible);
    emit("\033[K");
    move_cursor(editor->first + visible - editor->cursor, 'D');
}

static void erase(struct editor *editor, size_t first, size_t end)
{
    for (size_t i = end; i <= editor->length; ++i) {
        editor->line[first + i - end] = editor->line[i];
    }
    if (end != first) {
        editor->overflow = false;
    }
    editor->length -= end - first;
    editor->cursor = first;
}

static size_t word_left(const struct editor *editor)
{
    size_t pos = editor->cursor;
    while (pos != 0 && editor->line[pos - 1] == ' ') {
        --pos;
    }
    while (pos != 0 && editor->line[pos - 1] != ' ') {
        --pos;
    }
    return pos;
}

static size_t word_right(const struct editor *editor)
{
    size_t pos = editor->cursor;
    while (pos < editor->length && editor->line[pos] != ' ') {
        ++pos;
    }
    while (pos < editor->length && editor->line[pos] == ' ') {
        ++pos;
    }
    return pos;
}

static void recall(struct editor *editor, bool older)
{
    if (older && editor->history_index != 0) {
        if (editor->history_index == history.count) {
            copy_line(editor->draft, editor->line);
        }
        --editor->history_index;
    } else if (!older && editor->history_index < history.count) {
        ++editor->history_index;
    } else {
        return;
    }
    copy_line(editor->line, editor->history_index == history.count ? editor->draft :
                            history_entry(editor->history_index));
    editor->cursor = editor->length = strlen(editor->line);
    editor->overflow = false;
}

static bool edit(struct editor *editor, int key)
{
    switch (key) {
    case 1: case KEY_HOME:                                  /* Ctrl+A */
        editor->cursor = 0;
        break;
    case 5: case KEY_END:                                   /* Ctrl+E */
        editor->cursor = editor->length;
        break;
    case 2: case KEY_LEFT:                                  /* Ctrl+B */
        if (editor->cursor != 0) {
            --editor->cursor;
        }
        break;
    case 6: case KEY_RIGHT:                                 /* Ctrl+F */
        if (editor->cursor < editor->length) {
            ++editor->cursor;
        }
        break;
    case 16: case KEY_UP:                                   /* Ctrl+P */
        recall(editor, true);
        break;
    case 14: case KEY_DOWN:                                 /* Ctrl+N */
        recall(editor, false);
        break;
    case KEY_WORD_LEFT:
        editor->cursor = word_left(editor);
        break;
    case KEY_WORD_RIGHT:
        editor->cursor = word_right(editor);
        break;
    case 8: case 127:                                       /* Backspace */
        if (editor->cursor != 0) {
            erase(editor, editor->cursor - 1, editor->cursor);
        }
        break;
    case 4: case KEY_DELETE:                                /* Ctrl+D on a nonempty line */
        if (editor->cursor < editor->length) {
            erase(editor, editor->cursor, editor->cursor + 1);
        }
        break;
    case 11:                                                /* Ctrl+K */
        erase(editor, editor->cursor, editor->length);
        break;
    case 21:                                                /* Ctrl+U */
        erase(editor, 0, editor->cursor);
        break;
    case 23:                                                /* Ctrl+W */
        erase(editor, word_left(editor), editor->cursor);
        break;
    default:
        if (key < ' ' || key > '~') {
            return false;
        }
        if (editor->length == COS_PATH_MAX - 1) {
            if (!editor->overflow) {
                emit("\a");
                editor->overflow = true;
            }
            return false;
        }
        for (size_t i = editor->length + 1; i > editor->cursor; --i) {
            editor->line[i] = editor->line[i - 1];
        }
        editor->line[editor->cursor++] = (char)key;
        ++editor->length;
        break;
    }
    return true;
}

bool line_read(const char *prompt, char line[COS_PATH_MAX])
{
    static bool after_cr;
    struct editor editor = {.line = line, .history_index = history.count};
    line[0] = '\0';
    emit(prompt);
    for (;;) {
        int key = input_byte();
        if (after_cr) {
            after_cr = false;
            if (key == '\n') {
                continue;
            }
        }
        if (key == 27) {
            key = escape_key();
        }
        if (key == KEY_EOF || (key == 4 && editor.length == 0)) {
            emit("\r\n");
            return false;
        }
        if (key == '\r' || key == '\n' || key == 3) {
            after_cr = key == '\r';
            if (key == 3) {
                editor.cursor = editor.length;
                redraw(prompt, &editor);
                line[0] = '\0';
                emit("^C");
            }
            emit("\r\n");
            if (key != 3 && editor.overflow) {
                line[0] = '\0';
                puts("line too long");
            }
            return true;
        }
        if (key == 12) {                                    /* Ctrl+L */
            emit("\033[2J\033[H");
            emit(prompt);
            redraw(prompt, &editor);
        } else if (edit(&editor, key)) {
            redraw(prompt, &editor);
        }
    }
}
