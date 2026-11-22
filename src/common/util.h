#ifndef UTIL_H
#define UTIL_H

#include <stddef.h>
#include <stdint.h>

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

/* 0 = ok, 1 = clean EOF before any byte, -1 = error/timeout (errno set) */
int read_full(int fd, void *buf, size_t n);
int write_full(int fd, const void *buf, size_t n);

long long mono_ms(void);   /* CLOCK_MONOTONIC, comparable across processes */
long long wall_ms(void);
void sleep_ms(int ms);

void rand_hex(char *out, size_t nbytes);          /* writes 2*nbytes chars + NUL */
size_t pct_encode(const char *in, char *out, size_t cap);
size_t pct_decode(char *s);                       /* in place, returns new length */

int mkdir_p(const char *path);
char *str_trim(char *s);
void str_copy(char *dst, size_t cap, const char *src);

/* Parse "key = value" lines; calls cb for each pair. Returns 0 or -1. */
int conf_parse(const char *path, void (*cb)(const char *k, const char *v, void *ud), void *ud);

#endif
