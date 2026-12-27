#ifndef DOVE_LIB_H
#define DOVE_LIB_H

#include <stdbool.h>
#include "call.h"
#include "object.h"

#define LINE_CAP 256

extern uint64_t server;

void read_argument(char *s);

void put(const char *s);
void put_number(uint64_t n);
void put_data(const uint8_t *data, size_t size);
bool equal(const char *a, const char *b);
bool copy_text(char *dst, size_t cap, const char *src);
int read_line(char *line, size_t cap);
int read_secret(char *line, size_t cap);

int object_call(const struct object_request *q, struct object_reply *r);
int object_find(const char *name, struct object_reply *r);
int64_t object_read(uint64_t id, uint8_t *data);
int object_write(uint64_t id, const uint8_t *data, size_t size);
void object_error(int status);

#endif
