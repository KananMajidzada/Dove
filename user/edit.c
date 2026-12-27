#include "lib.h"

static uint8_t text[OBJECT_DATA_MAX];
static size_t size;

static size_t line_start(unsigned n)
{
    size_t off = 0;
    while (off < size && n > 1) {
        if (text[off++] == '\n')
            n--;
    }
    return off;
}

static bool insert(size_t at, const char *line)
{
    size_t len = 1;
    while (line[len - 1])
        len++;
    if (len > OBJECT_DATA_MAX - size) {
        put("document full\r\n");
        return false;
    }
    for (size_t i = size; i > at; i--)
        text[i - 1 + len] = text[i - 1];
    __builtin_memcpy(text + at, line, len - 1);
    text[at + len - 1] = '\n';
    size += len;
    return true;
}

static void delete(size_t at)
{
    size_t end = at;
    while (text[end++] != '\n')
        ;
    while (end < size)
        text[at++] = text[end++];
    size = at;
}

static void show(void)
{
    unsigned n = 1;
    for (size_t off = 0, end; off < size; off = end) {
        end = off;
        while (text[end++] != '\n')
            ;
        put_number(n++);
        put("  ");
        put_data(text + off, end - off);
    }
}

static bool insert_lines(size_t at)
{
    char line[LINE_CAP];
    bool changed = false;
    put("End with a single period.\r\n");
    while (read_line(line, sizeof(line)) == 1 && !equal(line, ".")) {
        if (!insert(at, line))
            break;
        changed = true;
        while (text[at++] != '\n')
            ;
    }
    return changed;
}

static bool word(char **p, const char *name)
{
    char *s = *p;
    while (*name && *s == *name) {
        s++;
        name++;
    }
    if (*name || (*s && *s != ' '))
        return false;
    while (*s == ' ')
        s++;
    *p = s;
    return true;
}

static bool line_number(char **p, size_t *at)
{
    unsigned n = 0;
    char *s = *p;
    while (*s >= '0' && *s <= '9' && n <= OBJECT_DATA_MAX)
        n = n * 10 + (*s++ - '0');
    *at = line_start(n);
    if (!n || (*s && *s != ' ') || *at == size) {
        put("no such line\r\n");
        return false;
    }
    *p = *s ? s + 1 : s;
    return true;
}

static void usage(void)
{
    put("show, add [TEXT], insert N [TEXT], change N TEXT, delete N, save, quit\r\n");
}

static bool save(uint64_t id)
{
    int status = object_write(id, text, size);
    if (status != OBJECT_OK) {
        object_error(status);
        return false;
    }
    put("saved\r\n");
    return true;
}

static void edit(uint64_t id)
{
    char line[LINE_CAP];
    bool changed = false, warned = false;
    for (;;) {
        put("edit> ");
        int result = read_line(line, sizeof(line));
        if (result < 0)
            return;
        char *p = line;
        size_t at;
        if (!result || !*p)
            continue;
        if (word(&p, "quit")) {
            if (!changed || warned)
                return;
            put("not saved; quit again to discard changes\r\n");
            warned = true;
            continue;
        }
        warned = false;
        if (word(&p, "show")) {
            show();
        } else if (word(&p, "add")) {
            changed |= *p ? insert(size, p) : insert_lines(size);
        } else if (word(&p, "insert")) {
            if (line_number(&p, &at))
                changed |= *p ? insert(at, p) : insert_lines(at);
        } else if (word(&p, "change")) {
            if (line_number(&p, &at) && insert(at, p)) {
                while (text[at++] != '\n')
                    ;
                delete(at);
                changed = true;
            }
        } else if (word(&p, "delete")) {
            if (line_number(&p, &at)) {
                delete(at);
                changed = true;
            }
        } else if (word(&p, "save")) {
            if (save(id))
                changed = false;
        } else {
            usage();
        }
    }
}

_Noreturn void user_main(uint64_t arg)
{
    char name[LINE_CAP];
    struct object_reply r;
    server = arg;
    read_argument(name);
    if (!name[0]) {
        put("document: ");
        if (read_line(name, sizeof(name)) != 1)
            exit(0);
    }
    int status = object_find(name, &r);
    if (status == OBJECT_OK && r.type != OBJECT_DOCUMENT)
        status = OBJECT_INVALID;
    if (status != OBJECT_OK) {
        object_error(status);
        exit(1);
    }
    int64_t count = object_read(r.id, text);
    if (count < 0) {
        object_error(count);
        exit(1);
    }
    size = count;
    if (size && text[size - 1] != '\n') {
        if (size == OBJECT_DATA_MAX) {
            put("document full\r\n");
            exit(1);
        }
        text[size++] = '\n';
    }
    usage();
    show();
    edit(r.id);
    exit(0);
}
