#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool sysfs_read_line(const char *path, char *buf, size_t len) {
    if (!path || !buf || len == 0) return false;
    FILE *f = fopen(path, "r");
    if (!f) return false;
    bool ok = (fgets(buf, (int)len, f) != NULL);
    fclose(f);
    if (!ok) return false;
    size_t n = strlen(buf);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' ')) {
        buf[--n] = '\0';
    }
    return true;
}

bool sysfs_read_long(const char *path, long *out) {
    if (!out) return false;
    char buf[64];
    if (!sysfs_read_line(path, buf, sizeof(buf))) return false;
    char *end = NULL;
    long v = strtol(buf, &end, 10);
    if (end == buf) return false;
    *out = v;
    return true;
}
