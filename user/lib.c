#include "lib.h"

uint64_t server;
static bool skip_lf;

void put(const char *s)
{
    size_t n = 0;
    while (s[n])
        n++;
    while (n) {
        size_t chunk = n < DOVE_DEBUG_MAX ? n : DOVE_DEBUG_MAX;
        debug(s, chunk);
        s += chunk;
        n -= chunk;
    }
}

void put_number(uint64_t n)
{
    char buf[21];
    size_t i = sizeof(buf);
    buf[--i] = 0;
    do {
        buf[--i] = '0' + n % 10;
        n /= 10;
    } while (n);
    put(buf + i);
}

void put_data(const uint8_t *data, size_t size)
{
    const char hex[] = "0123456789abcdef";
    char out[DOVE_DEBUG_MAX];
    size_t n = 0;
    for (size_t i = 0; i < size; i++) {
        uint8_t ch = data[i];
        if (n + 4 > sizeof(out)) {
            debug(out, n);
            n = 0;
        }
        if (ch == '\n') {
            out[n++] = '\r';
            out[n++] = '\n';
        } else if (ch >= 32 && ch != 127) {
            out[n++] = ch;
        } else {
            out[n++] = '\\';
            out[n++] = 'x';
            out[n++] = hex[ch >> 4];
            out[n++] = hex[ch & 15];
        }
    }
    debug(out, n);
}

bool equal(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

bool copy_text(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    while (src[i]) {
        if (i + 1 >= cap)
            return false;
        dst[i] = src[i];
        i++;
    }
    dst[i] = 0;
    return true;
}

static int read_input(char *line, size_t cap, bool echo)
{
    size_t len = 0;
    bool overflow = false;
    unsigned escape = 0;
    for (;;) {
        int64_t input = call(DOVE_CONSOLE_READ, 0, 0, 0);
        if (input == DOVE_INPUT_LOST) {
            overflow = true;
            continue;
        }
        if (input < 0) {
            put("console unavailable\r\n");
            return -2;
        }
        unsigned char ch = input;
        if (skip_lf) {
            skip_lf = false;
            if (ch == '\n')
                continue;
        }
        if (ch == '\r' || ch == '\n') {
            skip_lf = ch == '\r';
            put("\r\n");
            if (overflow) {
                put("input too long or lost\r\n");
                return 0;
            }
            line[len] = 0;
            return 1;
        }
        if (ch == 3) {
            put("^C\r\n");
            return 0;
        }
        if (ch == 4 && !len && !overflow) {
            put("\r\n");
            return -1;
        }
        if (overflow)
            continue;
        if (escape == 1) {
            escape = ch == '[' || ch == 'O' ? 2 : 0;
            continue;
        }
        if (escape == 2) {
            if (ch >= 0x40 && ch <= 0x7e)
                escape = 0;
            continue;
        }
        if (ch == 27) {
            escape = 1;
            continue;
        }
        if (ch == 8 || ch == 127) {
            if (len) {
                do {
                    len--;
                } while (len && ((unsigned char)line[len] & 0xc0) == 0x80);
                if (echo)
                    put("\b \b");
            }
            continue;
        }
        if (ch == '\t')
            ch = ' ';
        if (ch < 32)
            continue;
        if (len + 1 == cap) {
            overflow = true;
            continue;
        }
        line[len++] = ch;
        if (echo)
            debug((const char *)&ch, 1);
    }
}

int read_line(char *line, size_t cap)
{
    return read_input(line, cap, true);
}

int read_secret(char *line, size_t cap)
{
    return read_input(line, cap, false);
}

void object_error(int status)
{
    switch (status) {
    case OBJECT_INVALID: put("invalid object request\r\n"); break;
    case OBJECT_MISSING: put("object or entry not found\r\n"); break;
    case OBJECT_DENIED: put("permission denied\r\n"); break;
    case OBJECT_FULL: put("object store full\r\n"); break;
    case OBJECT_AMBIGUOUS: put("ambiguous name; use #ID\r\n"); break;
    case OBJECT_EXISTS: put("relationship already exists\r\n"); break;
    case OBJECT_IO: put("object store unavailable\r\n"); break;
    case OBJECT_CORRUPT: put("object data damaged\r\n"); break;
    default: put("object service error\r\n"); break;
    }
}

void read_argument(char *s)
{
    struct dove_message msg;
    *s = 0;
    if (!receive(&msg) && msg.sender != server)
        __builtin_memcpy(s, msg.data, sizeof(msg.data));
}

int object_call(const struct object_request *q, struct object_reply *r)
{
    struct dove_message msg;
    r->status = OBJECT_IO;
    if (send(server, q, sizeof(*q)))
        return r->status;
    do {
        if (receive(&msg))
            return r->status;
    } while (msg.sender != server);
    if (msg.size == sizeof(*r))
        __builtin_memcpy(r, msg.data, sizeof(*r));
    return r->status;
}

int object_find(const char *name, struct object_reply *r)
{
    struct object_request q = { .op = OBJECT_FIND };
    if (*name == '#') {
        q.op = OBJECT_INFO;
        for (const char *p = name + 1; *p; p++) {
            unsigned digit = *p - '0';
            if (digit > 9 || q.id > (UINT64_MAX - digit) / 10)
                return OBJECT_INVALID;
            q.id = q.id * 10 + digit;
        }
        return object_call(&q, r);
    }
    int found = OBJECT_MISSING, status;
    struct object_reply item;
    while ((status = object_call(&q, &item)) == OBJECT_OK) {
        q.id = item.id;
        if (!equal(name, item.result.info.name))
            continue;
        if (found == OBJECT_OK)
            return OBJECT_AMBIGUOUS;
        *r = item;
        found = OBJECT_OK;
    }
    return status == OBJECT_END ? found : status;
}

int64_t object_read(uint64_t id, uint8_t *data)
{
    struct object_request q = { .op = OBJECT_READ, .id = id, .args.data.size = OBJECT_CHUNK };
    struct object_reply r;
    do {
        if (object_call(&q, &r) != OBJECT_OK)
            return r.status;
        __builtin_memcpy(data + q.args.data.offset, r.result.data.bytes, r.result.data.size);
        q.args.data.offset += r.result.data.size;
    } while (r.result.data.size && q.args.data.offset < r.data_size);
    return q.args.data.offset;
}

int object_write(uint64_t id, const uint8_t *data, size_t size)
{
    if (size > OBJECT_DATA_MAX)
        return OBJECT_INVALID;
    struct object_request q = { .op = OBJECT_REPLACE_BEGIN, .id = id, .args.data.size = size };
    struct object_reply r;
    int status = object_call(&q, &r);
    for (size_t off = 0; status == OBJECT_OK && off < size; off += q.args.data.size) {
        q = (struct object_request) { .op = OBJECT_REPLACE_CHUNK, .id = id, .args.data.offset = off };
        q.args.data.size = size - off < OBJECT_CHUNK ? size - off : OBJECT_CHUNK;
        __builtin_memcpy(q.args.data.bytes, data + off, q.args.data.size);
        status = object_call(&q, &r);
    }
    if (status != OBJECT_OK)
        return status;
    q = (struct object_request) { .op = OBJECT_REPLACE_COMMIT, .id = id };
    return object_call(&q, &r);
}
