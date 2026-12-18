// A panel result and a restored bookmark each own a URL and security
// scope. Retain the descriptor as the identity of the selected object.
// The separate document and folder grants never exchange raw handles.
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "darwin_services.h"

typedef struct {
    id url;
    BOOL scoped;
    uint32_t writable;
    int fd;
} ScopedItem;

static void finish_item(ScopedItem *doc) {
    if (doc->fd >= 0) close(doc->fd);
    if (doc->scoped) SEND0(void, doc->url, "stopAccessingSecurityScopedResource");
    SEND0(void, doc->url, "release");
    free(doc);
}

static ScopedItem *open_item(id owned_url, uint32_t writable, BOOL restoring, BOOL folder) {
    if (!owned_url) return NULL;
    ScopedItem *doc = calloc(1, sizeof(*doc));
    if (!doc) { SEND0(void, owned_url, "release"); return NULL; }
    doc->fd = -1;
    doc->url = owned_url;
    doc->writable = writable;
    doc->scoped = SEND0(BOOL, doc->url, "startAccessingSecurityScopedResource");
    if (restoring && !doc->scoped) { finish_item(doc); return NULL; }
    if (!writable) {
        // Bind to the expected item kind. Reject a replacement symlink and never
        // block on a device or FIFO.
        const char *path = SEND0(const char *, doc->url, "fileSystemRepresentation");
        if (path) doc->fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK |
                                   (folder ? O_DIRECTORY : 0));
        struct stat info;
        if (doc->fd < 0 || fstat(doc->fd, &info) ||
            !(folder ? S_ISDIR(info.st_mode) : S_ISREG(info.st_mode))) {
            finish_item(doc);
            return NULL;
        }
    }
    return doc;
}

static BOOL same_item(ScopedItem *doc) {
    const char *path = SEND0(const char *, doc->url, "fileSystemRepresentation");
    struct stat original, current;
    return path && !fstat(doc->fd, &original) && !lstat(path, &current) &&
           (current.st_mode & S_IFMT) == (original.st_mode & S_IFMT) &&
           original.st_dev == current.st_dev && original.st_ino == current.st_ino;
}

static inline uint32_t item_bookmark(void *handle, uint8_t *dst, uint64_t cap) {
    ScopedItem *doc = handle;
    if (!doc || doc->writable || doc->fd < 0) return 0;
    void *pool = objc_autoreleasePoolPush();
    // NSURLBookmarkCreationWithSecurityScope | SecurityScopeAllowOnlyReadAccess.
    id data = same_item(doc) ? MSG4(id, doc->url, sel_registerName(
        "bookmarkDataWithOptions:includingResourceValuesForKeys:relativeToURL:error:"),
        uint64_t, (1u << 11) | (1u << 12), id, NULL, id, NULL, id *, NULL) : NULL;
    uint64_t n = SEND0(uint64_t, data, "length");
    if (n > (1u << 20) || !same_item(doc)) n = 0;
    if (n && n <= cap && dst) memcpy(dst, SEND0(const void *, data, "bytes"), n);
    objc_autoreleasePoolPop(pool);
    return (uint32_t)n;
}

static inline void *reopen_item(const uint8_t *src, uint64_t len, uint32_t *stale, uint64_t words, BOOL folder) {
    if (!src || !len || len > (1u << 20) || !stale || !words) return NULL;
    void *pool = objc_autoreleasePoolPush();
    BOOL outdated = 0;
    // WithoutUI | WithoutMounting | WithSecurityScope.
    id url = ((id (*)(id, SEL, id, uint64_t, id, BOOL *, id *))(void *)objc_msgSend)(
        foundation_class("NSURL"), sel_registerName(
            "URLByResolvingBookmarkData:options:relativeToURL:bookmarkDataIsStale:error:"),
        data_of(src, len), (1u << 8) | (1u << 9) | (1u << 10), NULL, &outdated, NULL);
    ScopedItem *doc = SEND0(BOOL, url, "isFileURL") ? open_item(SEND0(id, url, "retain"), 0, 1, folder) : NULL;
    *stale = !!outdated;
    objc_autoreleasePoolPop(pool);
    return doc;
}

static inline void release_item(void *handle) {
    void *pool = objc_autoreleasePoolPush();
    if (handle) finish_item(handle);
    objc_autoreleasePoolPop(pool);
}

static int64_t read_item(int fd, uint8_t *out, uint64_t cap) {
    if (fd < 0 || cap > INT64_MAX || (cap && !out)) return -1;
    uint64_t at = 0;
    for (;;) {
        uint8_t extra;
        uint64_t n = cap - at;
        if (n > (1u << 20)) n = 1u << 20;
        ssize_t got = pread(fd, n ? out + at : &extra, n ? n : 1, (off_t)at);
        if (got < 0 && errno == EINTR) continue;
        if (got < 0) return -1;
        if (!got) return (int64_t)at;
        if (!n) return -2; // grew since the size check
        at += (uint64_t)got;
    }
}
