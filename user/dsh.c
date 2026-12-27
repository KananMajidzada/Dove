#include "lib.h"

#define ARG_CAP 8

static uint8_t buffer[OBJECT_DATA_MAX];
static char current_name[OBJECT_NAME_MAX];
static bool users_exist;

static void identity(uint64_t id)
{
    put("#");
    put_number(id);
}

static int split(char *line, char **args)
{
    char *src = line, *dst = line;
    int count = 0;
    while (*src) {
        while (*src == ' ' || *src == '\t')
            src++;
        if (!*src)
            break;
        if (count == ARG_CAP)
            return -1;
        args[count++] = dst;
        char quote = 0;
        while (*src) {
            char ch = *src++;
            if (ch == '\\' && quote != '\'') {
                if (!*src)
                    return -1;
                *dst++ = *src++;
            } else if (quote) {
                if (ch == quote)
                    quote = 0;
                else
                    *dst++ = ch;
            } else if (ch == '\'' || ch == '"') {
                quote = ch;
            } else if (ch == ' ' || ch == '\t') {
                break;
            } else
                *dst++ = ch;
        }
        if (quote)
            return -1;
        *dst++ = 0;
    }
    return count;
}

static const char *const types[] = {
    "any", "document", "program", "resource", "configuration",
    "library", "collection", "user"
};

static unsigned type_id(const char *name)
{
    if (equal(name, "text"))
        return OBJECT_DOCUMENT;
    for (unsigned i = OBJECT_DOCUMENT; i <= OBJECT_USER; i++) {
        if (equal(name, types[i]))
            return i;
    }
    return 0;
}

static bool success(const struct object_request *q, struct object_reply *r)
{
    int status = object_call(q, r);
    if (status != OBJECT_OK)
        object_error(status);
    return status == OBJECT_OK;
}

static bool resolve(const char *name, struct object_reply *r)
{
    int status = object_find(name, r);
    if (status != OBJECT_OK)
        object_error(status);
    return status == OBJECT_OK;
}

static void put_digits(unsigned value, unsigned width)
{
    char buf[12];
    for (unsigned i = width; i; i--) {
        buf[i - 1] = '0' + value % 10;
        value /= 10;
    }
    buf[width] = 0;
    put(buf);
}

static void put_time(uint64_t seconds)
{
    uint64_t days = seconds / 86400;
    unsigned clock = seconds % 86400;
    int shifted = (int)days + 719468;
    unsigned era = (unsigned)(shifted >= 0 ? shifted : shifted - 146096) / 146097;
    unsigned day_of_era = (unsigned)(shifted - (int)(era * 146097));
    unsigned year_of_era = (day_of_era - day_of_era / 1460 +
        day_of_era / 36524 - day_of_era / 146096) / 365;
    unsigned year = year_of_era + era * 400;
    unsigned day_of_year = day_of_era -
        (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    unsigned month_prime = (5 * day_of_year + 2) / 153;
    unsigned day = day_of_year - (153 * month_prime + 2) / 5 + 1;
    int month = (int)month_prime + (month_prime < 10 ? 3 : -9);
    year += month <= 2;

    put_number(year);
    put("-");
    put_digits(month, 2);
    put("-");
    put_digits(day, 2);
    put(" ");
    put_digits(clock / 3600, 2);
    put(":");
    put_digits(clock / 60 % 60, 2);
    put(":");
    put_digits(clock % 60, 2);
    put(" UTC");
}

static void show_object(const struct object_reply *r)
{
    identity(r->id);
    put("  ");
    put(types[r->type]);
    put("  ");
    put(r->result.info.name);
    put("\r\n");
}

static void list(struct object_request *q, const char *name)
{
    bool found = false;
    for (;;) {
        struct object_reply r;
        object_call(q, &r);
        if (r.status == OBJECT_END) {
            if (!found)
                put("no objects\r\n");
            return;
        }
        if (r.status != OBJECT_OK) {
            object_error(r.status);
            return;
        }
        q->id = r.id;
        if (name && !equal(name, r.result.info.name))
            continue;
        show_object(&r);
        found = true;
    }
}

static void list_membership(const char *name, bool incoming,
                            const struct object_request *filter, const char *match_name)
{
    struct object_reply object;
    if (!resolve(name, &object))
        return;
    if (!incoming && object.type != OBJECT_COLLECTION) {
        put("collection required\r\n");
        return;
    }
    struct object_request q = {
        .op = incoming ? OBJECT_REL_IN_NEXT : OBJECT_REL_NEXT, .id = object.id
    };
    bool found = false;
    for (;;) {
        struct object_reply r;
        object_call(&q, &r);
        if (r.status == OBJECT_END) {
            if (!found)
                put(incoming ? "no collections\r\n" : "no objects\r\n");
            return;
        }
        if (r.status != OBJECT_OK) {
            object_error(r.status);
            return;
        }
        q.args.relation.cursor = r.result.relation.cursor;
        if (!equal(r.result.relation.name, "member"))
            continue;
        struct object_request info = { .op = OBJECT_INFO, .id = r.result.relation.target };
        object_call(&info, &r);
        if (r.status == OBJECT_DENIED || r.status == OBJECT_MISSING)
            continue;
        if (r.status != OBJECT_OK) {
            object_error(r.status);
            return;
        }
        if (incoming && r.type != OBJECT_COLLECTION)
            continue;
        if ((filter->args.find.type && r.type != filter->args.find.type) ||
            (match_name[0] && !equal(match_name, r.result.info.name)))
            continue;
        if (filter->args.find.key[0]) {
            struct object_request attr = { .op = OBJECT_ATTR_GET, .id = r.id };
            struct object_reply value;
            copy_text(attr.args.attr.key, sizeof(attr.args.attr.key), filter->args.find.key);
            int status = object_call(&attr, &value);
            if (status == OBJECT_MISSING || status == OBJECT_DENIED)
                continue;
            if (status != OBJECT_OK) {
                object_error(status);
                return;
            }
            if (!equal(value.result.attr.value, filter->args.find.value))
                continue;
        }
        show_object(&r);
        found = true;
    }
}

static bool parse_filters(int argc, char **args, struct object_request *q, char *name)
{
    for (int i = 0; i < argc; i++) {
        if (equal(args[i], "--name")) {
            if (name[0] || ++i == argc || !args[i][0] ||
                !copy_text(name, OBJECT_NAME_MAX, args[i])) {
                put("invalid name filter\r\n");
                return false;
            }
            continue;
        }
        char *key = args[i], *value = key;
        while (*value && *value != ':')
            value++;
        if (!*value || value == key) {
            put("expected --name NAME, type:TYPE or KEY:VALUE\r\n");
            return false;
        }
        *value++ = 0;
        if (equal(key, "type")) {
            if (q->args.find.type || !(q->args.find.type = type_id(value))) {
                put("invalid type filter\r\n");
                return false;
            }
        } else {
            if (q->args.find.key[0] || !copy_text(q->args.find.key, OBJECT_KEY_MAX, key) ||
                !copy_text(q->args.find.value, OBJECT_VALUE_MAX, value)) {
                put("invalid attribute filter\r\n");
                return false;
            }
        }
    }
    return true;
}

static void create_object(int argc, char **args)
{
    struct object_request q = { .op = OBJECT_CREATE, .args.create.type = OBJECT_DOCUMENT };
    if (argc == 3) {
        const char *p = args[2];
        if (p[0] != 't' || p[1] != 'y' || p[2] != 'p' || p[3] != 'e' || p[4] != ':' ||
            !(q.args.create.type = type_id(p + 5)) || q.args.create.type == OBJECT_USER) {
            put("invalid object type; expected text");
            for (unsigned i = OBJECT_DOCUMENT; i < OBJECT_USER; i++) {
                put(", ");
                put(types[i]);
            }
            put("\r\n");
            return;
        }
    }
    if (!args[1][0] || !copy_text(q.args.create.name, OBJECT_NAME_MAX, args[1])) {
        put("invalid object name\r\n");
        return;
    }
    struct object_reply r;
    if (success(&q, &r))
        show_object(&r);
}

static void inspect(uint64_t id, const struct object_reply *r)
{
    show_object(r);
    put("owner "); put_number(r->result.info.owner); put("\r\n");
    put("access "); put(r->permissions & OBJECT_PUBLIC_READ ? "public read\r\n" : "private\r\n");
    put("created "); put_time(r->result.info.created); put("\r\n");
    put("modified "); put_time(r->result.info.modified); put("\r\n");
    put("bytes "); put_number(r->data_size); put("\r\n");
    struct object_request q = { .op = OBJECT_ATTR_NEXT, .id = id };
    for (;;) {
        struct object_reply item;
        object_call(&q, &item);
        if (item.status == OBJECT_END)
            break;
        if (item.status != OBJECT_OK) {
            object_error(item.status);
            return;
        }
        put("attr "); put(item.result.attr.key); put(" = "); put(item.result.attr.value); put("\r\n");
        q.args.cursor = item.result.attr.cursor;
    }
    for (unsigned incoming = 0; incoming < 2; incoming++) {
        q = (struct object_request) { .op = incoming ? OBJECT_REL_IN_NEXT : OBJECT_REL_NEXT, .id = id };
        for (;;) {
            struct object_reply item;
            object_call(&q, &item);
            if (item.status == OBJECT_END)
                break;
            if (item.status != OBJECT_OK) {
                object_error(item.status);
                return;
            }
            put("link "); put(item.result.relation.name); put(incoming ? " <- " : " -> ");
            identity(item.result.relation.target); put("\r\n");
            q.args.relation.cursor = item.result.relation.cursor;
        }
    }
}

static void read_object(uint64_t id)
{
    int64_t size = object_read(id, buffer);
    if (size < 0) {
        object_error(size);
        return;
    }
    put_data(buffer, size);
    put("\r\n");
}

static void write_object(uint64_t id, bool append, const char *text)
{
    char input[LINE_CAP];
    if (!text) {
        put("data> ");
        if (read_line(input, sizeof(input)) != 1)
            return;
        text = input;
    }
    int64_t old = append ? object_read(id, buffer) : 0;
    if (old < 0) {
        object_error(old);
        return;
    }
    size_t size = old;
    for (; *text; text++) {
        if (size == OBJECT_DATA_MAX) {
            put("data too long (32768 bytes max)\r\n");
            return;
        }
        buffer[size++] = *text;
    }
    int status = object_write(id, buffer, size);
    if (status != OBJECT_OK) {
        object_error(status);
        return;
    }
    put("written ");
    put_number(size - old);
    put(" bytes\r\n");
}

static void change_relation(bool remove, int argc, char **args)
{
    struct object_reply a, b;
    if (!resolve(args[1], &a) || !resolve(args[2], &b))
        return;
    struct object_request q = { .op = remove ? OBJECT_UNLINK : OBJECT_RELATE };
    if (argc == 3) {
        if (b.type != OBJECT_COLLECTION) {
            put("collection required\r\n");
            return;
        }
        q.id = b.id;
        q.args.relation.target = a.id;
        copy_text(q.args.relation.name, OBJECT_NAME_MAX, "member");
    } else {
        q.id = a.id;
        q.args.relation.target = b.id;
        if (!args[3][0] || !copy_text(q.args.relation.name, OBJECT_NAME_MAX, args[3])) {
            put("invalid relationship name\r\n");
            return;
        }
    }
    if (success(&q, &a))
        put("ok\r\n");
}

static void change_object(uint64_t id, unsigned op, const char *key, const char *value)
{
    struct object_request q = { .op = op, .id = id };
    if (op == OBJECT_RENAME) {
        if (!key[0] || !copy_text(q.args.name, OBJECT_NAME_MAX, key)) {
            put("invalid object name\r\n");
            return;
        }
    } else if (op == OBJECT_ATTR_SET || op == OBJECT_ATTR_REMOVE) {
        if (!key[0] || !copy_text(q.args.attr.key, OBJECT_KEY_MAX, key) ||
            (value && !copy_text(q.args.attr.value, OBJECT_VALUE_MAX, value))) {
            put("invalid attribute\r\n");
            return;
        }
    } else if (op == OBJECT_PERMISSIONS) {
        if (equal(key, "public"))
            q.args.permissions = OBJECT_PUBLIC_READ;
        else if (!equal(key, "private")) {
            put("expected public or private\r\n");
            return;
        }
    }
    struct object_reply r;
    if (success(&q, &r))
        put("ok\r\n");
}

static bool prompt_password(const char *prompt, char *password, size_t cap)
{
    char line[LINE_CAP];
    put(prompt);
    if (read_secret(line, sizeof(line)) != 1)
        return false;
    if (!line[0] || !copy_text(password, cap, line)) {
        put("invalid password\r\n");
        return false;
    }
    return true;
}

static bool login_user(const char *name)
{
    struct object_request q = { .op = OBJECT_AUTH };
    if (!copy_text(q.args.user.name, OBJECT_NAME_MAX, name)) {
        put("login failed\r\n");
        return false;
    }
    char password[OBJECT_PASSWORD_MAX];
    if (!prompt_password("password: ", password, sizeof(password)))
        return false;
    copy_text(q.args.user.password, OBJECT_PASSWORD_MAX, password);
    struct object_reply r;
    int status = object_call(&q, &r);
    if (status != OBJECT_OK) {
        if (status == OBJECT_IO || status == OBJECT_CORRUPT)
            object_error(status);
        else
            put("login failed\r\n");
        return false;
    }
    call(DOVE_SET_USER, r.id, 0, 0);
    copy_text(current_name, sizeof(current_name), name);
    put("welcome ");
    put(current_name);
    put("\r\n");
    return true;
}

static void login_loop(void)
{
    for (;;) {
        char name[LINE_CAP];
        put("user: ");
        int result = read_line(name, sizeof(name));
        if (result < 0)
            exit(result == -1 ? 0 : 1);
        if (result && login_user(name))
            return;
    }
}

static void login_command(void)
{
    char name[LINE_CAP];
    put("user: ");
    int result = read_line(name, sizeof(name));
    if (result < 0)
        exit(result == -1 ? 0 : 1);
    if (result && login_user(name))
        users_exist = true;
}

static void add_user_command(const char *name)
{
    struct object_request q = { .op = OBJECT_USER_ADD };
    if (!name[0] || !copy_text(q.args.user.name, OBJECT_NAME_MAX, name)) {
        put("invalid user name\r\n");
        return;
    }
    char password[OBJECT_PASSWORD_MAX], again[OBJECT_PASSWORD_MAX];
    if (!prompt_password("password: ", password, sizeof(password)) ||
        !prompt_password("again: ", again, sizeof(again)))
        return;
    if (!equal(password, again)) {
        put("passwords differ\r\n");
        return;
    }
    copy_text(q.args.user.password, OBJECT_PASSWORD_MAX, password);
    struct object_reply r;
    int status = object_call(&q, &r);
    if (status == OBJECT_EXISTS) {
        put("user already exists\r\n");
        return;
    }
    if (status != OBJECT_OK) {
        object_error(status);
        return;
    }
    users_exist = true;
    show_object(&r);
}

static void change_password_command(const char *name)
{
    if (!name)
        name = current_name;
    if (!name[0]) {
        put("not logged in as a user\r\n");
        return;
    }
    struct object_request q = { .op = OBJECT_USER_PASS };
    copy_text(q.args.user.name, OBJECT_NAME_MAX, name);
    char password[OBJECT_PASSWORD_MAX], again[OBJECT_PASSWORD_MAX];
    if (!prompt_password("new password: ", password, sizeof(password)) ||
        !prompt_password("again: ", again, sizeof(again)))
        return;
    if (!equal(password, again)) {
        put("passwords differ\r\n");
        return;
    }
    copy_text(q.args.user.password, OBJECT_PASSWORD_MAX, password);
    struct object_reply r;
    if (success(&q, &r))
        put("ok\r\n");
}

static void logout_command(void)
{
    if (!users_exist) {
        put("no users\r\n");
        return;
    }
    call(DOVE_SET_USER, 0, 0, 0);
    current_name[0] = 0;
    login_loop();
}

static void run_program(const struct object_reply *program, const char *arg)
{
    char text[DOVE_MSG_MAX] = {0};
    if (!copy_text(text, sizeof(text), arg)) {
        put("argument too long\r\n");
        return;
    }
    if (program->type != OBJECT_PROGRAM) {
        put("program required\r\n");
        return;
    }
    int64_t size = object_read(program->id, buffer);
    if (size < 0) {
        object_error(size);
        return;
    }
    int64_t id = call(DOVE_SPAWN, (uintptr_t)buffer, size, server);
    if (id < 0) {
        put("cannot start program\r\n");
        return;
    }
    send(id, text, sizeof(text));
    call(DOVE_WAIT, id, 0, 0);
}

static void help(void)
{
    put("show [COLLECTION [--name NAME] [type:TYPE] [KEY:VALUE]]\r\nmemberships OBJECT\r\nnew NAME [type:TYPE]\r\nfind [--name NAME] [type:TYPE] [KEY:VALUE]\r\n"
        "info OBJECT\r\nrename OBJECT NAME\r\ntag OBJECT VALUE\r\nattr OBJECT KEY VALUE\r\nunattr OBJECT KEY\r\n"
        "relate OBJECT TARGET [NAME]\r\nunlink OBJECT TARGET [NAME]\r\n"
        "read OBJECT\r\nwrite OBJECT [TEXT]\r\nappend OBJECT [TEXT]\r\nrun OBJECT [ARGUMENT]\r\n"
        "permit OBJECT public|private\r\ndestroy OBJECT\r\n"
        "useradd NAME\r\npasswd [NAME]\r\nwhoami\r\nlogin\r\nlogout\r\nabout\r\nhelp\r\nexit\r\n");
}

static void command(int argc, char **args)
{
    const char *cmd = args[0];
    if (equal(cmd, "about") && argc == 1) {
        put("Dove 0.1.0 (x86_64)\r\n"
            "Experimental microkernel operating system\r\n"
            "Native object storage organized by identity and relationships\r\n"
            "Shell: dsh\r\n"
            "Author: Kanan Majidzada\r\n"
            "License: BSD-2-Clause\r\n");
        return;
    }
    if (equal(cmd, "help") && argc == 1) {
        help();
        return;
    }
    if (equal(cmd, "exit") && argc == 1)
        exit(0);
    if (equal(cmd, "useradd") && argc == 2) {
        add_user_command(args[1]);
        return;
    }
    if (equal(cmd, "passwd") && (argc == 1 || argc == 2)) {
        change_password_command(argc == 2 ? args[1] : NULL);
        return;
    }
    if (equal(cmd, "whoami") && argc == 1) {
        put(current_name[0] ? current_name : "local console");
        put("\r\n");
        return;
    }
    if (equal(cmd, "login") && argc == 1) {
        login_command();
        return;
    }
    if (equal(cmd, "logout") && argc == 1) {
        logout_command();
        return;
    }
    if (equal(cmd, "show")) {
        struct object_request q = { .op = OBJECT_FIND };
        char name[OBJECT_NAME_MAX] = {0};
        if (argc == 1)
            list(&q, NULL);
        else if (parse_filters(argc - 2, args + 2, &q, name))
            list_membership(args[1], false, &q, name);
        return;
    }
    if (equal(cmd, "memberships") && argc == 2) {
        struct object_request filter = {0};
        list_membership(args[1], true, &filter, "");
        return;
    }
    if (equal(cmd, "new") && (argc == 2 || argc == 3)) {
        create_object(argc, args);
        return;
    }
    if (equal(cmd, "find") && argc >= 2) {
        struct object_request q = { .op = OBJECT_FIND };
        char name[OBJECT_NAME_MAX] = {0};
        if (parse_filters(argc - 1, args + 1, &q, name))
            list(&q, name[0] ? name : NULL);
        return;
    }
    if ((equal(cmd, "relate") || equal(cmd, "unlink")) && (argc == 3 || argc == 4)) {
        change_relation(equal(cmd, "unlink"), argc, args);
        return;
    }
    if (equal(cmd, "run") && (argc == 2 || argc == 3)) {
        struct object_reply program;
        if (resolve(args[1], &program))
            run_program(&program, argc == 3 ? args[2] : "");
        return;
    }
    unsigned op = 0;
    const char *key = NULL, *value = NULL;
    if (equal(cmd, "info") && argc == 2)
        op = OBJECT_INFO;
    else if (equal(cmd, "read") && argc == 2)
        op = OBJECT_READ;
    else if ((equal(cmd, "write") || equal(cmd, "append")) && (argc == 2 || argc == 3)) {
        op = OBJECT_REPLACE_BEGIN;
        value = argc == 3 ? args[2] : NULL;
    } else if (equal(cmd, "destroy") && argc == 2)
        op = OBJECT_DESTROY;
    else if (equal(cmd, "rename") && argc == 3) {
        op = OBJECT_RENAME;
        key = args[2];
    } else if (equal(cmd, "permit") && argc == 3) {
        op = OBJECT_PERMISSIONS;
        key = args[2];
    } else if (equal(cmd, "tag") && argc == 3) {
        op = OBJECT_ATTR_SET;
        key = "tag";
        value = args[2];
    } else if (equal(cmd, "attr") && argc == 4) {
        op = OBJECT_ATTR_SET;
        key = args[2];
        value = args[3];
    } else if (equal(cmd, "unattr") && argc == 3) {
        op = OBJECT_ATTR_REMOVE;
        key = args[2];
    }
    if (!op) {
        put("unknown command or invalid arguments; see help\r\n");
        return;
    }
    struct object_reply r;
    if (!resolve(args[1], &r))
        return;
    if (op == OBJECT_INFO)
        inspect(r.id, &r);
    else if (op == OBJECT_READ)
        read_object(r.id);
    else if (op == OBJECT_REPLACE_BEGIN)
        write_object(r.id, equal(cmd, "append"), value);
    else
        change_object(r.id, op, key, value);
}

_Noreturn void user_main(uint64_t object_server)
{
    server = object_server;
    struct object_request q = { .op = OBJECT_FIND };
    struct object_reply r;
    object_call(&q, &r);

    q = (struct object_request) {
        .op = OBJECT_FIND, .args.find.type = OBJECT_USER
    };
    int status = object_call(&q, &r);
    users_exist = status == OBJECT_OK;
    if (users_exist) {
        call(DOVE_SET_USER, 0, 0, 0);
        login_loop();
    }
    put("shell: ready\r\n\r\n");
    for (;;) {
        char line[LINE_CAP];
        char *args[ARG_CAP];
        put("d: ");
        int result = read_line(line, sizeof(line));
        if (result < 0)
            exit(result == -1 ? 0 : 1);
        if (!result)
            continue;
        int argc = split(line, args);
        if (argc < 0)
            put("invalid command syntax\r\n");
        else if (argc)
            command(argc, args);
    }
}
