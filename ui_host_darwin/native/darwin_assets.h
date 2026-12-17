// Shared by the read-only resource and media grants. Return a descriptor
// only after checking every relative component. The caller closes it.
#pragma once
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "darwin_objc.h"

static int bundle_directory(const uint8_t *name, uint64_t len, char relative[1024]) {
    if (!name || !len || len >= 1024 || memchr(name, 0, len)) return -1;
    memcpy(relative, name, len);
    relative[len] = '\0';
    for (const char *p = relative; ; ) {
        size_t n = strcspn(p, "/");
        if (!n || (p[0] == '.' && (n == 1 || (n == 2 && p[1] == '.')))) return -1;
        if (!p[n]) break;
        p += n + 1;
    }
    id url = SEND0(id, app_bundle(), "resourceURL");
    const char *path = SEND0(const char *, url, "fileSystemRepresentation");
    if (!path) return -1;
    return open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
}

static int open_asset(const uint8_t *name, uint64_t len) {
    char relative[1024];
    int dir = bundle_directory(name, len, relative);
    if (dir < 0) return -1;
    int fd = openat(dir, relative, O_RDONLY | O_NOFOLLOW_ANY | O_NONBLOCK | O_CLOEXEC);
    close(dir);
    return fd;
}
