#include <stdbool.h>
#include <stddef.h>
#include "call.h"
#include "object.h"

#include "store.h"

static struct store_state state;
static struct {
    uint64_t client, object;
    uint32_t size, received;
    uint8_t data[OBJECT_DATA_MAX];
} staged;
static uint64_t cached;
static uint8_t cache[OBJECT_DATA_MAX];

static uint64_t now(void)
{
    uint64_t seconds = (uint64_t)call(DOVE_TIME, 0, 0, 0);
    if (!seconds)
        seconds = (uint64_t)call(DOVE_TICKS, 0, 0, 0);
    if (seconds > state.last_time)
        state.last_time = seconds;
    return state.last_time;
}

static bool text_valid(const char *s, size_t cap, bool empty)
{
    if (!empty && !s[0])
        return false;
    for (size_t i = 0; i < cap; i++) {
        unsigned char ch = s[i];
        if (!ch)
            return true;
        if (ch < 32 || ch == 127)
            return false;
    }
    return false;
}

static bool text_equal(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static void text_copy(char *dst, const char *src, size_t cap)
{
    size_t i = 0;
    while (i < cap && src[i]) {
        dst[i] = src[i];
        i++;
    }
    while (i < cap)
        dst[i++] = 0;
}

struct user_record {
    uint64_t uid;
    uint8_t salt[8];
    uint8_t hash[32];
};

_Static_assert(sizeof(struct user_record) == 48, "Invalid user record size");

static uint32_t rotr32(uint32_t value, unsigned count)
{
    return (value >> count) | (value << (32 - count));
}

static void sha256_block(uint32_t state[8], const uint8_t block[64])
{
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5,
        0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
        0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
        0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
        0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
        0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
        0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
        0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
        0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
    };
    uint32_t w[64];
    for (unsigned i = 0; i < 16; i++) {
        w[i] = (uint32_t)block[i * 4] << 24 |
               (uint32_t)block[i * 4 + 1] << 16 |
               (uint32_t)block[i * 4 + 2] << 8 |
               block[i * 4 + 3];
    }
    for (unsigned i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (unsigned i = 0; i < 64; i++) {
        uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + s1 + ch + k[i] + w[i];
        uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

static void sha256(const uint8_t *data, size_t size, uint8_t out[32])
{
    uint32_t state[8] = {
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19
    };
    size_t total = size;
    while (size >= 64) {
        sha256_block(state, data);
        data += 64;
        size -= 64;
    }
    uint8_t block[64] = {0};
    __builtin_memcpy(block, data, size);
    block[size] = 0x80;
    if (size >= 56) {
        sha256_block(state, block);
        __builtin_memset(block, 0, sizeof(block));
    }
    uint64_t bits = (uint64_t)total * 8;
    for (unsigned i = 0; i < 8; i++)
        block[56 + i] = (uint8_t)(bits >> (56 - i * 8));
    sha256_block(state, block);
    for (unsigned i = 0; i < 8; i++) {
        out[i * 4] = (uint8_t)(state[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(state[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(state[i] >> 8);
        out[i * 4 + 3] = (uint8_t)state[i];
    }
}

static void hash_password(const uint8_t salt[8], const char *password, uint8_t hash[32])
{
    uint8_t input[8 + OBJECT_PASSWORD_MAX];
    __builtin_memcpy(input, salt, 8);
    size_t length = 0;
    while (password[length])
        length++;
    __builtin_memcpy(input + 8, password, length);
    sha256(input, 8 + length, hash);
}

static void make_salt(uint64_t uid, uint64_t id, uint8_t salt[8])
{
    uint64_t seed = (now() << 16) ^ (uid << 32) ^ id ^
                    (uint64_t)call(DOVE_TICKS, 0, 0, 0);
    __builtin_memcpy(salt, &seed, sizeof(seed));
}

static int load_user(const struct object *o, struct user_record *record)
{
    if (o->size != sizeof(*record))
        return OBJECT_CORRUPT;
    return store_read(o, (uint8_t *)record);
}

static struct object *find_user(const char *name, bool *ambiguous)
{
    struct object *found = NULL;
    *ambiguous = false;
    for (unsigned i = 0; i < OBJECT_COUNT; i++) {
        struct object *o = &state.objects[i];
        if (!o->id || o->type != OBJECT_USER || !text_equal(o->name, name))
            continue;
        if (found) {
            *ambiguous = true;
            return found;
        }
        found = o;
    }
    return found;
}

static struct object *lookup(uint64_t id)
{
    if (id) {
        for (unsigned i = 0; i < OBJECT_COUNT; i++) {
            if (state.objects[i].id == id)
                return &state.objects[i];
        }
    }
    return NULL;
}

static bool readable(const struct object *o, uint64_t sender)
{
    return o->owner == sender || (o->permissions & OBJECT_PUBLIC_READ);
}

static void info(struct object_reply *r, const struct object *o)
{
    r->id = o->id;
    r->type = o->type;
    r->permissions = o->permissions;
    r->data_size = o->size;
    r->result.info.owner = o->owner;
    r->result.info.created = o->created;
    r->result.info.modified = o->modified;
    text_copy(r->result.info.name, o->name, sizeof(o->name));
}

static int add_user(uint64_t sender, const struct object_request *q,
                    struct object_reply *r, bool durable)
{
    if (sender != 1)
        return OBJECT_DENIED;
    if (!text_valid(q->args.user.name, OBJECT_NAME_MAX, false) ||
        !text_valid(q->args.user.password, OBJECT_PASSWORD_MAX, false))
        return OBJECT_INVALID;
    bool ambiguous;
    if (find_user(q->args.user.name, &ambiguous))
        return OBJECT_EXISTS;

    struct object *slot = NULL;
    uint64_t uid = 1;
    for (unsigned i = 0; i < OBJECT_COUNT; i++) {
        struct object *o = &state.objects[i];
        if (!o->id) {
            if (!slot)
                slot = o;
            continue;
        }
        if (o->type != OBJECT_USER)
            continue;
        struct user_record record;
        int status = load_user(o, &record);
        if (status != OBJECT_OK)
            return status;
        if (record.uid >= uid) {
            if (record.uid == UINT64_MAX)
                return OBJECT_FULL;
            uid = record.uid + 1;
        }
    }
    if (!slot || !state.next_id)
        return OBJECT_FULL;
    uint64_t id = state.next_id++;
    if (durable && !store_commit(&state))
        return OBJECT_IO;
    uint64_t time = now();
    *slot = (struct object) {
        .id = id, .owner = sender, .created = time, .modified = time,
        .type = OBJECT_USER
    };
    text_copy(slot->name, q->args.user.name, sizeof(slot->name));
    struct user_record record = { .uid = uid };
    make_salt(uid, id, record.salt);
    hash_password(record.salt, q->args.user.password, record.hash);
    int status = store_write(&state, slot, (const uint8_t *)&record, sizeof(record));
    if (status != OBJECT_OK) {
        *slot = (struct object){0};
        return status;
    }
    info(r, slot);
    return OBJECT_OK;
}

static int authenticate(const struct object_request *q, struct object_reply *r)
{
    if (!text_valid(q->args.user.name, OBJECT_NAME_MAX, false) ||
        !text_valid(q->args.user.password, OBJECT_PASSWORD_MAX, false))
        return OBJECT_DENIED;
    bool ambiguous;
    struct object *o = find_user(q->args.user.name, &ambiguous);
    if (!o || ambiguous)
        return OBJECT_DENIED;
    struct user_record record;
    int status = load_user(o, &record);
    if (status != OBJECT_OK)
        return status == OBJECT_CORRUPT ? OBJECT_DENIED : status;
    uint8_t hash[32];
    hash_password(record.salt, q->args.user.password, hash);
    uint8_t diff = 0;
    for (unsigned i = 0; i < sizeof(hash); i++)
        diff |= hash[i] ^ record.hash[i];
    if (diff)
        return OBJECT_DENIED;
    r->id = record.uid;
    r->type = OBJECT_USER;
    text_copy(r->result.info.name, o->name, sizeof(o->name));
    return OBJECT_OK;
}

static int change_password(uint64_t sender, const struct object_request *q,
                           struct object_reply *r)
{
    if (!sender)
        return OBJECT_DENIED;
    if (!text_valid(q->args.user.name, OBJECT_NAME_MAX, false) ||
        !text_valid(q->args.user.password, OBJECT_PASSWORD_MAX, false))
        return OBJECT_INVALID;
    bool ambiguous;
    struct object *o = find_user(q->args.user.name, &ambiguous);
    if (!o || ambiguous)
        return OBJECT_DENIED;
    struct user_record record;
    int status = load_user(o, &record);
    if (status != OBJECT_OK)
        return status == OBJECT_CORRUPT ? OBJECT_DENIED : status;
    if (sender != 1 && sender != record.uid)
        return OBJECT_DENIED;
    make_salt(record.uid, o->id, record.salt);
    hash_password(record.salt, q->args.user.password, record.hash);
    status = store_write(&state, o, (const uint8_t *)&record, sizeof(record));
    if (status != OBJECT_OK)
        return status;
    if (cached == o->id)
        cached = 0;
    o->modified = now();
    info(r, o);
    return OBJECT_OK;
}

static struct attribute *attr_find(uint64_t id, const char *key)
{
    for (unsigned i = 0; i < ATTR_COUNT; i++) {
        if (state.attrs[i].object == id && text_equal(state.attrs[i].key, key))
            return &state.attrs[i];
    }
    return NULL;
}

static int create(uint64_t sender, const struct object_request *q,
                  struct object_reply *r, bool durable)
{
    if (q->args.create.type < OBJECT_DOCUMENT || q->args.create.type >= OBJECT_USER ||
        (q->args.create.permissions & ~OBJECT_PUBLIC_READ) ||
        !text_valid(q->args.create.name, OBJECT_NAME_MAX, false))
        return OBJECT_INVALID;
    if (!state.next_id)
        return OBJECT_FULL;
    for (unsigned i = 0; i < OBJECT_COUNT; i++) {
        struct object *o = &state.objects[i];
        if (o->id)
            continue;
        uint64_t id = state.next_id++;
        if (durable && !store_commit(&state))
            return OBJECT_IO;
        uint64_t time = now();
        *o = (struct object) {
            .id = id, .owner = sender, .created = time, .modified = time,
            .type = q->args.create.type, .permissions = q->args.create.permissions
        };
        text_copy(o->name, q->args.create.name, sizeof(o->name));
        info(r, o);
        return OBJECT_OK;
    }
    return OBJECT_FULL;
}

static int find(uint64_t sender, const struct object_request *q,
                struct object_reply *r)
{
    if (q->args.find.type > OBJECT_USER ||
        !text_valid(q->args.find.key, OBJECT_KEY_MAX, true) ||
        !text_valid(q->args.find.value, OBJECT_VALUE_MAX, true) ||
        (!q->args.find.key[0] && q->args.find.value[0]))
        return OBJECT_INVALID;
    struct object *best = NULL;
    for (unsigned i = 0; i < OBJECT_COUNT; i++) {
        struct object *o = &state.objects[i];
        if (o->id <= q->id || (best && o->id >= best->id) || !readable(o, sender) ||
            (q->args.find.type && o->type != q->args.find.type))
            continue;
        if (q->args.find.key[0]) {
            struct attribute *a = attr_find(o->id, q->args.find.key);
            if (!a || !text_equal(a->value, q->args.find.value))
                continue;
        }
        best = o;
    }
    if (!best)
        return OBJECT_END;
    info(r, best);
    return OBJECT_OK;
}

static void destroy(struct object *o)
{
    for (unsigned i = 0; i < ATTR_COUNT; i++) {
        if (state.attrs[i].object == o->id)
            state.attrs[i] = (struct attribute){0};
    }
    uint64_t time = now();
    for (unsigned i = 0; i < REL_COUNT; i++) {
        if (state.rels[i].source == o->id || (state.rels[i].source && state.rels[i].target == o->id)) {
            struct object *source = lookup(state.rels[i].source);
            source->modified = time;
            state.rels[i] = (struct relationship){0};
        }
    }
    if (staged.object == o->id)
        staged.object = 0;
    *o = (struct object){0};
}

static int attribute_op(struct object *o, const struct object_request *q,
                        struct object_reply *r)
{
    if (q->op == OBJECT_ATTR_NEXT) {
        if (q->args.cursor > ATTR_COUNT)
            return OBJECT_INVALID;
        for (unsigned i = q->args.cursor; i < ATTR_COUNT; i++) {
            if (state.attrs[i].object != o->id)
                continue;
            r->result.attr.cursor = i + 1;
            text_copy(r->result.attr.key, state.attrs[i].key, OBJECT_KEY_MAX);
            text_copy(r->result.attr.value, state.attrs[i].value, OBJECT_VALUE_MAX);
            return OBJECT_OK;
        }
        return OBJECT_END;
    }
    if (!text_valid(q->args.attr.key, OBJECT_KEY_MAX, false))
        return OBJECT_INVALID;
    struct attribute *a = attr_find(o->id, q->args.attr.key);
    if (q->op == OBJECT_ATTR_SET) {
        if (!text_valid(q->args.attr.value, OBJECT_VALUE_MAX, true))
            return OBJECT_INVALID;
        if (!a) {
            for (unsigned i = 0; i < ATTR_COUNT; i++) {
                if (!state.attrs[i].object) {
                    a = &state.attrs[i];
                    break;
                }
            }
            if (!a)
                return OBJECT_FULL;
            a->object = o->id;
            text_copy(a->key, q->args.attr.key, sizeof(a->key));
        }
        text_copy(a->value, q->args.attr.value, sizeof(a->value));
        o->modified = now();
        return OBJECT_OK;
    }
    if (!a)
        return OBJECT_MISSING;
    if (q->op == OBJECT_ATTR_REMOVE) {
        *a = (struct attribute){0};
        o->modified = now();
    } else {
        text_copy(r->result.attr.key, a->key, sizeof(a->key));
        text_copy(r->result.attr.value, a->value, sizeof(a->value));
    }
    return OBJECT_OK;
}

static int relationship_op(uint64_t sender, struct object *o,
                           const struct object_request *q, struct object_reply *r)
{
    if (q->op == OBJECT_REL_NEXT || q->op == OBJECT_REL_IN_NEXT) {
        bool incoming = q->op == OBJECT_REL_IN_NEXT;
        if (q->args.relation.cursor > REL_COUNT)
            return OBJECT_INVALID;
        for (unsigned i = q->args.relation.cursor; i < REL_COUNT; i++) {
            const struct relationship *rel = &state.rels[i];
            if (!rel->source || (incoming ? rel->target : rel->source) != o->id)
                continue;
            uint64_t peer = incoming ? rel->source : rel->target;
            if ((incoming || o->owner != sender) && !readable(lookup(peer), sender))
                continue;
            r->result.relation.target = peer;
            r->result.relation.cursor = i + 1;
            text_copy(r->result.relation.name, state.rels[i].name, OBJECT_NAME_MAX);
            return OBJECT_OK;
        }
        return OBJECT_END;
    }
    if (!q->args.relation.target || !text_valid(q->args.relation.name, OBJECT_NAME_MAX, false))
        return OBJECT_INVALID;
    struct relationship *slot = NULL;
    for (unsigned i = 0; i < REL_COUNT; i++) {
        struct relationship *rel = &state.rels[i];
        if (!rel->source && !slot)
            slot = rel;
        if (rel->source == o->id && rel->target == q->args.relation.target &&
            text_equal(rel->name, q->args.relation.name)) {
            if (q->op == OBJECT_RELATE)
                return OBJECT_EXISTS;
            *rel = (struct relationship){0};
            o->modified = now();
            return OBJECT_OK;
        }
    }
    if (q->op == OBJECT_UNLINK)
        return OBJECT_MISSING;
    struct object *target = lookup(q->args.relation.target);
    if (!target)
        return OBJECT_MISSING;
    if (!readable(target, sender))
        return OBJECT_DENIED;
    if (!slot)
        return OBJECT_FULL;
    slot->source = o->id;
    slot->target = target->id;
    text_copy(slot->name, q->args.relation.name, sizeof(slot->name));
    o->modified = now();
    return OBJECT_OK;
}

static int load(const struct object *o)
{
    if (cached == o->id)
        return OBJECT_OK;
    cached = 0;
    int status = store_read(o, cache);
    if (status == OBJECT_OK)
        cached = o->id;
    return status;
}

static int data_op(struct object *o, const struct object_request *q,
                   struct object_reply *r)
{
    uint32_t size = q->args.data.size;
    uint32_t offset = q->args.data.offset;
    if (q->op == OBJECT_RESIZE ? size > OBJECT_DATA_MAX :
        size > OBJECT_CHUNK || offset > o->size)
        return OBJECT_INVALID;
    if (q->op == OBJECT_WRITE && size > OBJECT_DATA_MAX - offset)
        return OBJECT_INVALID;
    int status = load(o);
    if (status != OBJECT_OK)
        return status;
    if (q->op == OBJECT_READ) {
        if (size > o->size - offset)
            size = o->size - offset;
        r->result.data.size = size;
        __builtin_memcpy(r->result.data.bytes, cache + offset, size);
        return OBJECT_OK;
    }
    cached = 0;
    if (q->op == OBJECT_RESIZE) {
        if (size > o->size)
            __builtin_memset(cache + o->size, 0, size - o->size);
    } else {
        __builtin_memcpy(cache + offset, q->args.data.bytes, size);
        size = offset + size > o->size ? offset + size : o->size;
    }
    status = store_write(&state, o, cache, size);
    if (status != OBJECT_OK)
        return status;
    cached = o->id;
    if (staged.object == o->id)
        staged.object = 0;
    o->modified = now();
    return OBJECT_OK;
}

static int replacement_op(uint64_t client, struct object *o, const struct object_request *q)
{
    uint32_t size = q->args.data.size;
    if (q->op == OBJECT_REPLACE_BEGIN) {
        if (size > OBJECT_DATA_MAX)
            return OBJECT_INVALID;
        staged.client = client;
        staged.object = o->id;
        staged.size = size;
        staged.received = 0;
        return OBJECT_OK;
    }
    if (staged.object != o->id || staged.client != client)
        return OBJECT_MISSING;
    if (q->op == OBJECT_REPLACE_CHUNK) {
        if (q->args.data.offset != staged.received || size > OBJECT_CHUNK ||
            size > staged.size - staged.received)
            return OBJECT_INVALID;
        __builtin_memcpy(staged.data + staged.received, q->args.data.bytes, size);
        staged.received += size;
        return OBJECT_OK;
    }
    if (staged.received != staged.size)
        return OBJECT_INVALID;
    int status = store_write(&state, o, staged.data, staged.size);
    if (status != OBJECT_OK)
        return status;
    if (cached == o->id)
        cached = 0;
    staged.object = 0;
    o->modified = now();
    return OBJECT_OK;
}

static int request(uint64_t client, uint64_t sender, const struct object_request *q,
                   struct object_reply *r, bool durable)
{
    if (q->reserved)
        return OBJECT_INVALID;
    if (q->op == OBJECT_AUTH)
        return authenticate(q, r);
    if (!sender)
        return OBJECT_DENIED;
    if (q->op == OBJECT_CREATE)
        return create(sender, q, r, durable);
    if (q->op == OBJECT_FIND)
        return find(sender, q, r);
    if (q->op == OBJECT_USER_ADD)
        return add_user(sender, q, r, durable);
    if (q->op == OBJECT_USER_PASS)
        return change_password(sender, q, r);
    struct object *o = lookup(q->id);
    if (!o)
        return OBJECT_MISSING;
    switch (q->op) {
    case OBJECT_INFO: case OBJECT_ATTR_GET: case OBJECT_ATTR_NEXT:
    case OBJECT_REL_NEXT: case OBJECT_REL_IN_NEXT: case OBJECT_READ:
        if (!readable(o, sender))
            return OBJECT_DENIED;
        break;
    default:
        if (o->owner != sender)
            return OBJECT_DENIED;
        break;
    }
    int status = OBJECT_OK;
    switch (q->op) {
    case OBJECT_INFO:
        info(r, o);
        break;
    case OBJECT_RENAME:
        if (!text_valid(q->args.name, OBJECT_NAME_MAX, false))
            return OBJECT_INVALID;
        text_copy(o->name, q->args.name, sizeof(o->name));
        o->modified = now();
        break;
    case OBJECT_DESTROY:
        destroy(o);
        r->id = q->id;
        return OBJECT_OK;
    case OBJECT_PERMISSIONS:
        if (q->args.permissions & ~OBJECT_PUBLIC_READ)
            return OBJECT_INVALID;
        o->permissions = q->args.permissions;
        o->modified = now();
        break;
    case OBJECT_ATTR_SET: case OBJECT_ATTR_GET: case OBJECT_ATTR_REMOVE: case OBJECT_ATTR_NEXT:
        status = attribute_op(o, q, r);
        break;
    case OBJECT_RELATE: case OBJECT_UNLINK: case OBJECT_REL_NEXT: case OBJECT_REL_IN_NEXT:
        status = relationship_op(sender, o, q, r);
        break;
    case OBJECT_READ: case OBJECT_WRITE: case OBJECT_RESIZE:
        status = data_op(o, q, r);
        break;
    case OBJECT_REPLACE_BEGIN: case OBJECT_REPLACE_CHUNK: case OBJECT_REPLACE_COMMIT:
        status = replacement_op(client, o, q);
        break;
    default:
        return OBJECT_INVALID;
    }
    if (status == OBJECT_OK) {
        r->id = o->id;
        r->type = o->type;
        r->permissions = o->permissions;
        r->data_size = o->size;
    }
    return status;
}

static bool state_valid(void)
{
    for (unsigned i = 0; i < sizeof(state.reserved); i++) {
        if (state.reserved[i])
            return false;
    }
    for (unsigned i = 0; i < OBJECT_COUNT; i++) {
        const struct object *o = &state.objects[i];
        if (!o->id)
            continue;
        if (!o->owner || o->type < OBJECT_DOCUMENT || o->type > OBJECT_USER ||
            (o->permissions & ~OBJECT_PUBLIC_READ) || o->size > OBJECT_DATA_MAX ||
            o->reserved || o->created > o->modified || o->modified > state.last_time ||
            (state.next_id && o->id >= state.next_id) ||
            !text_valid(o->name, OBJECT_NAME_MAX, false))
            return false;
        for (unsigned j = 0; j < i; j++) {
            if (state.objects[j].id == o->id)
                return false;
        }
    }
    for (unsigned i = 0; i < ATTR_COUNT; i++) {
        const struct attribute *a = &state.attrs[i];
        if (!a->object)
            continue;
        if (!lookup(a->object) || !text_valid(a->key, OBJECT_KEY_MAX, false) ||
            !text_valid(a->value, OBJECT_VALUE_MAX, true))
            return false;
        for (unsigned j = 0; j < i; j++) {
            if (state.attrs[j].object == a->object && text_equal(state.attrs[j].key, a->key))
                return false;
        }
    }
    for (unsigned i = 0; i < REL_COUNT; i++) {
        const struct relationship *r = &state.rels[i];
        if (!r->source)
            continue;
        if (!lookup(r->source) || !lookup(r->target) || !text_valid(r->name, OBJECT_NAME_MAX, false))
            return false;
        for (unsigned j = 0; j < i; j++) {
            const struct relationship *old = &state.rels[j];
            if (old->source == r->source && old->target == r->target && text_equal(old->name, r->name))
                return false;
        }
    }
    return store_extents_valid(&state);
}

static bool mutates(uint32_t op)
{
    switch (op) {
    case OBJECT_CREATE: case OBJECT_RENAME: case OBJECT_DESTROY: case OBJECT_PERMISSIONS:
    case OBJECT_ATTR_SET: case OBJECT_ATTR_REMOVE: case OBJECT_RELATE: case OBJECT_UNLINK:
    case OBJECT_WRITE: case OBJECT_RESIZE: case OBJECT_REPLACE_COMMIT:
    case OBJECT_USER_ADD: case OBJECT_USER_PASS:
        return true;
    default:
        return false;
    }
}

_Noreturn void user_main(void)
{
    enum store_result mode = store_open(&state);
    if (mode == STORE_ERROR || !state_valid()) {
        mode = STORE_ERROR;
        debug("storage: object store invalid or unavailable\r\n", sizeof("storage: object store invalid or unavailable\r\n") - 1);
    } else {
        debug("object: registry initialized\r\n", sizeof("object: registry initialized\r\n") - 1);
        if (mode == STORE_READY)
            debug("storage: object store mounted\r\n", sizeof("storage: object store mounted\r\n") - 1);
        else
            debug("storage: using volatile object store\r\n", sizeof("storage: using volatile object store\r\n") - 1);
    }
    for (;;) {
        struct dove_message msg;
        struct object_reply reply = {0};
        if (receive(&msg) != 0)
            exit(1);
        if (mode == STORE_ERROR) {
            reply.status = OBJECT_IO;
        } else if (msg.size == sizeof(struct object_request)) {
            struct object_request q;
            __builtin_memcpy(&q, msg.data, sizeof(q));
            reply.status = request(msg.sender, msg.principal, &q, &reply, mode == STORE_READY);
            if (mode == STORE_READY && (reply.status == OBJECT_IO ||
                (reply.status == OBJECT_OK && mutates(q.op) && !store_commit(&state)))) {
                reply = (struct object_reply){ .status = OBJECT_IO };
                mode = STORE_ERROR;
                debug("Dove object store commit failed\r\n", sizeof("Dove object store commit failed\r\n") - 1);
            }
        } else
            reply.status = OBJECT_INVALID;
        send(msg.sender, &reply, sizeof(reply));
    }
}
