#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../tools/host.h"

#define DISK_SECTORS 400
#define PENDING_MAX 256
#define STEPS 60
#define WORKERS 8

static struct shared {
    uint8_t disk[DISK_SECTORS][512];
    int done;
    uint32_t digest[STEPS + 1];
    long events;
} *sh;

static struct { uint64_t lba; uint8_t data[512]; } pending[PENDING_MAX];
static unsigned pending_count;
static long events, crash_at = -1;
static uint64_t ticks;

static void power_loss(void)
{
    for (unsigned i = 0; i < pending_count; i++) {
        int fate = rand() % 3;
        memcpy(sh->disk[pending[i].lba], pending[i].data, fate == 0 ? 0 : fate == 1 ? 256 : 512);
    }
    _exit(0);
}

static int64_t call(uint64_t op, uint64_t a, uint64_t b, uint64_t c)
{
    (void)a, (void)b, (void)c;
    if (op == DOVE_TIME)
        return (int64_t)(1700000000 + ++ticks);
    return op == DOVE_TICKS ? (int64_t)++ticks : -1;
}

static void event(void)
{
    if (events++ == crash_at)
        power_loss();
}

void disk_init(void) { }

int64_t disk_sectors(void) { return DISK_SECTORS; }

bool disk_read(uint64_t lba, void *data)
{
    CHECK(lba < DISK_SECTORS);
    memcpy(data, sh->disk[lba], 512);
    for (unsigned i = 0; i < pending_count; i++) {
        if (pending[i].lba == lba)
            memcpy(data, pending[i].data, 512);
    }
    return true;
}

bool disk_write(uint64_t lba, const void *data)
{
    event();
    CHECK(lba < DISK_SECTORS && pending_count < PENDING_MAX);
    pending[pending_count].lba = lba;
    memcpy(pending[pending_count++].data, data, 512);
    return true;
}

bool disk_flush(void)
{
    event();
    for (unsigned i = 0; i < pending_count; i++)
        memcpy(sh->disk[pending[i].lba], pending[i].data, 512);
    pending_count = 0;
    return true;
}

static int fill_object(uint64_t id, unsigned size, unsigned seed)
{
    static uint8_t buf[OBJECT_DATA_MAX];
    for (unsigned i = 0; i < size; i++)
        buf[i] = i * 31 + seed;
    return replace(id, buf, size);
}

static uint32_t digest(void)
{
    static uint8_t buf[OBJECT_DATA_MAX];
    uint32_t sum = 0;
    for (unsigned i = 0; i < OBJECT_COUNT; i++) {
        struct object *o = &state.objects[i];
        if (!o->id)
            continue;
        CHECK(store_read(o, buf) == OBJECT_OK);
        sum += crc32(buf, o->size) * 31 + crc32(o->name, sizeof(o->name)) + o->id * 977 + o->size;
    }
    return sum + crc32(state.attrs, sizeof(state.attrs)) * 3 + crc32(state.rels, sizeof(state.rels)) * 5;
}

static uint64_t nth(unsigned n)
{
    struct object_request q = { .op = OBJECT_FIND };
    struct object_reply r;
    do {
        CHECK(ask(q, &r) == OBJECT_OK);
        q.id = r.id;
    } while (n--);
    return r.id;
}

static void step(unsigned n)
{
    struct object_reply r;
    struct object_request q = {0};
    if (n < 4 || n % 12 == 11) {
        q.op = OBJECT_CREATE;
        q.args.create.type = n == 1 ? OBJECT_COLLECTION : OBJECT_DOCUMENT;
        snprintf(q.args.create.name, OBJECT_NAME_MAX, "object %u", n);
        CHECK(ask(q, &r) == OBJECT_OK);
        return;
    }
    q.id = nth(n % 4);
    switch (n % 6) {
    case 0:
        q.op = OBJECT_ATTR_SET;
        strcpy(q.args.attr.key, "tag");
        snprintf(q.args.attr.value, OBJECT_VALUE_MAX, "%u", n);
        CHECK(ask(q, &r) == OBJECT_OK);
        break;
    case 1:
        q.op = OBJECT_RESIZE;
        q.args.data.size = n * 50;
        CHECK(ask(q, &r) == OBJECT_OK);
        break;
    case 2:
        q.op = OBJECT_WRITE;
        q.args.data.size = 5;
        memcpy(q.args.data.bytes, "patch", 5);
        CHECK(ask(q, &r) == OBJECT_OK);
        break;
    case 3:
        if (n % 12 == 3) {
            q.op = OBJECT_DESTROY;
            CHECK(ask(q, &r) == OBJECT_OK);
            break;
        }
        __attribute__((fallthrough));
    default:
        CHECK(fill_object(q.id, (n * 977) % 14000, n) == OBJECT_OK);
    }
}

static void run(void (*fn)(void))
{
    fflush(NULL);
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (!pid) {
        fn();
        _exit(0);
    }
    int status;
    CHECK(waitpid(pid, &status, 0) == pid);
    if (status)
        exit(1);
}

static void workload(void)
{
    mount();
    sh->done = 0;
    for (int i = 0; i < STEPS; i++) {
        if (crash_at < 0)
            sh->digest[i] = digest();
        step(i);
        sh->done = i + 1;
    }
    if (crash_at < 0) {
        sh->digest[STEPS] = digest();
        sh->events = events;
    }
}

static void recovered(void)
{
    mount();
    uint32_t sum = digest();
    CHECK(sum == sh->digest[sh->done] || (sh->done < STEPS && sum == sh->digest[sh->done + 1]));
    struct object_request q = { .op = OBJECT_CREATE, .args.create = { .type = OBJECT_DOCUMENT, .name = "after" } };
    struct object_reply r;
    CHECK(ask(q, &r) == OBJECT_OK && fill_object(r.id, 3000, 1) == OBJECT_OK);
    digest();
}

static void fallback(void)
{
    static uint8_t saved[DISK_SECTORS][512];
    mount();
    for (int i = 0; i < STEPS; i++) {
        step(i);
        memcpy(saved, sh->disk, sizeof(saved));
        sh->disk[active_slot][20] ^= 1;
        fflush(NULL);
        pid_t pid = fork();
        if (!pid) {
            memset(&state, 0, sizeof(state));
            memset(known, 0, sizeof(known));
            mount();
            digest();
            _exit(0);
        }
        int status;
        CHECK(waitpid(pid, &status, 0) == pid && !status);
        memcpy(sh->disk, saved, sizeof(saved));
    }
}

static void fill(void)
{
    struct object_reply r;
    mount();
    unsigned full = 0;
    uint64_t first = 0;
    for (unsigned i = 0; i < 12; i++) {
        struct object_request q = { .op = OBJECT_CREATE, .args.create = { .type = OBJECT_DOCUMENT, .name = "big" } };
        CHECK(ask(q, &r) == OBJECT_OK);
        if (!first)
            first = r.id;
        int status = fill_object(r.id, OBJECT_DATA_MAX, i);
        CHECK(status == OBJECT_OK || status == OBJECT_FULL);
        full += status == OBJECT_FULL;
    }
    CHECK(full && full < 12);
    uint64_t last = r.id;
    CHECK(ask((struct object_request){ .op = OBJECT_DESTROY, .id = first }, &r) == OBJECT_OK);
    CHECK(fill_object(last, OBJECT_DATA_MAX, 99) == OBJECT_OK);
    digest();
}

static void damaged(void)
{
    struct object_reply r;
    mount();
    struct object_request q = { .op = OBJECT_CREATE, .args.create = { .type = OBJECT_DOCUMENT, .name = "x" } };
    CHECK(ask(q, &r) == OBJECT_OK && fill_object(r.id, 600, 1) == OBJECT_OK);
    uint64_t id = r.id;
    sh->disk[lookup(id)->start][3] ^= 1;
    q = (struct object_request) { .op = OBJECT_READ, .id = id, .args.data.size = 1 };
    CHECK(request(7, 1, &q, &r, true) == OBJECT_CORRUPT);
    CHECK(fill_object(id, 600, 2) == OBJECT_OK);
    CHECK(request(7, 1, &q, &r, true) == OBJECT_OK);
}

static void users(void)
{
    static const uint8_t abc_hash[32] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea,
        0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
        0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c,
        0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad
    };
    uint8_t digest[32];
    sha256((const uint8_t *)"abc", 3, digest);
    CHECK(memcmp(digest, abc_hash, sizeof(digest)) == 0);

    mount();
    struct object_reply r;
    struct object_request q = { .op = OBJECT_USER_ADD };
    strcpy(q.args.user.name, "alice");
    strcpy(q.args.user.password, "secret");
    CHECK(ask(q, &r) == OBJECT_OK && r.type == OBJECT_USER);

    q = (struct object_request) { .op = OBJECT_AUTH };
    strcpy(q.args.user.name, "alice");
    strcpy(q.args.user.password, "secret");
    CHECK(request(7, 0, &q, &r, true) == OBJECT_OK && r.id == 1);
    strcpy(q.args.user.password, "wrong");
    CHECK(request(7, 0, &q, &r, true) == OBJECT_DENIED);

    q = (struct object_request) { .op = OBJECT_CREATE };
    q.args.create.type = OBJECT_USER;
    strcpy(q.args.create.name, "bob");
    CHECK(ask(q, &r) == OBJECT_INVALID);

    q = (struct object_request) { .op = OBJECT_USER_ADD };
    strcpy(q.args.user.name, "alice");
    strcpy(q.args.user.password, "other");
    CHECK(ask(q, &r) == OBJECT_EXISTS);

    strcpy(q.args.user.name, "bob");
    strcpy(q.args.user.password, "hunter2");
    CHECK(request(7, 2, &q, &r, true) == OBJECT_DENIED);
    CHECK(ask(q, &r) == OBJECT_OK);

    q = (struct object_request) { .op = OBJECT_AUTH };
    strcpy(q.args.user.name, "bob");
    strcpy(q.args.user.password, "hunter2");
    CHECK(request(7, 0, &q, &r, true) == OBJECT_OK && r.id == 2);

    q = (struct object_request) { .op = OBJECT_USER_PASS };
    strcpy(q.args.user.name, "alice");
    strcpy(q.args.user.password, "changed");
    CHECK(ask(q, &r) == OBJECT_OK);
    q.op = OBJECT_AUTH;
    strcpy(q.args.user.password, "secret");
    CHECK(request(7, 0, &q, &r, true) == OBJECT_DENIED);
    strcpy(q.args.user.password, "changed");
    CHECK(request(7, 0, &q, &r, true) == OBJECT_OK);

    q = (struct object_request) { .op = OBJECT_USER_PASS };
    strcpy(q.args.user.name, "alice");
    strcpy(q.args.user.password, "hacked");
    CHECK(request(7, 2, &q, &r, true) == OBJECT_DENIED);
}

static void users_reload(void)
{
    mount();
    struct object_request q = { .op = OBJECT_AUTH };
    struct object_reply r;
    strcpy(q.args.user.name, "alice");
    strcpy(q.args.user.password, "changed");
    CHECK(request(7, 0, &q, &r, true) == OBJECT_OK && r.id == 1);
    strcpy(q.args.user.name, "bob");
    strcpy(q.args.user.password, "hunter2");
    CHECK(request(7, 0, &q, &r, true) == OBJECT_OK && r.id == 2);
}

static void format(void)
{
    memset(sh->disk, 0, sizeof(sh->disk));
    memcpy(sh->disk, "DOVEINIT", 8);
}

static struct shared *share(void)
{
    void *p = mmap(NULL, sizeof(*sh), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    CHECK(p != MAP_FAILED);
    return p;
}

static void crash_range(long first)
{
    struct shared *ref = sh;
    sh = share();
    memcpy(sh, ref, sizeof(*sh));
    for (long i = first; i < ref->events; i += WORKERS) {
        for (unsigned seed = 0; seed < 4; seed++) {
            format();
            srand(i * 4 + seed);
            crash_at = i;
            sh->done = 0;
            run(workload);
            crash_at = -1;
            run(recovered);
        }
    }
}

static void crashes(void)
{
    run(workload);
    fflush(NULL);
    for (long i = 0; i < WORKERS; i++) {
        pid_t pid = fork();
        CHECK(pid >= 0);
        if (!pid) {
            crash_range(i);
            _exit(0);
        }
    }
    int status, failed = 0;
    while (wait(&status) > 0)
        failed |= status;
    if (failed)
        exit(1);
    printf("%ld interruption points\n", sh->events);
}

int main(void)
{
    sh = share();
    format();
    run(fallback);
    format();
    run(fill);
    format();
    run(damaged);
    format();
    run(users);
    run(users_reload);
    format();
    crashes();
    puts("object store tests passed");
    return 0;
}
