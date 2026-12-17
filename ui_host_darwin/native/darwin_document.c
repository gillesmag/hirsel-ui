// Optional DarwinDocuments authority. Only the Open and Save panel
// selections published by darwin_win.c can mint a Document.
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "hdard_abi.h"

HIRSEL_ABI_TEXT

typedef void *id;
typedef void *SEL;
typedef signed char BOOL;
extern id objc_getClass(const char *);
extern SEL sel_registerName(const char *);
extern void objc_msgSend(void);
extern void *objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void *);
extern void *hdarw_copy_selected_url(uint32_t, uint32_t, uint32_t, uint32_t *);

#define SEND0(r, o, s) ((r (*)(id, SEL))(void *)objc_msgSend)(o, sel_registerName(s))

typedef struct {
    id url;
    BOOL scoped;
    uint32_t writable;
    int fd;
} Document;

static void finish(Document *doc) {
    if (doc->fd >= 0) close(doc->fd);
    if (doc->scoped) SEND0(void, doc->url, "stopAccessingSecurityScopedResource");
    SEND0(void, doc->url, "release");
    free(doc);
}

void *hdard_selected(uint32_t window_id, uint32_t request, uint32_t index) {
    void *pool = objc_autoreleasePoolPush();
    Document *doc = calloc(1, sizeof(*doc));
    if (doc) {
        doc->fd = -1;
        doc->url = hdarw_copy_selected_url(window_id, request, index, &doc->writable);
        doc->scoped = SEND0(BOOL, doc->url, "startAccessingSecurityScopedResource");
        if (doc->url && !doc->writable) {
            // Bind an open selection to the file, not just its name. Do not
            // follow a replacement symlink or block on a device or FIFO.
            const char *path = SEND0(const char *, doc->url, "fileSystemRepresentation");
            if (path) doc->fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        }
        struct stat info;
        if (!doc->url || (!doc->writable && (doc->fd < 0 || fstat(doc->fd, &info) || !S_ISREG(info.st_mode)))) {
            finish(doc);
            doc = NULL;
        }
    }
    objc_autoreleasePoolPop(pool);
    return doc;
}

void hdard_release(void *handle) {
    void *pool = objc_autoreleasePoolPush();
    if (handle) finish(handle);
    objc_autoreleasePoolPop(pool);
}

uint32_t hdard_writable(void *handle) {
    Document *doc = handle;
    return doc && doc->writable;
}

int64_t hdard_size(void *handle) {
    Document *doc = handle;
    struct stat info;
    if (!doc || doc->fd < 0 || fstat(doc->fd, &info)) return -1;
    return info.st_size;
}

int64_t hdard_read(void *handle, uint8_t *out, uint64_t cap) {
    Document *doc = handle;
    if (!doc || doc->fd < 0 || cap > INT64_MAX) return -1;
    uint64_t at = 0;
    for (;;) {
        uint8_t extra;
        uint64_t n = cap - at;
        if (n > (1u << 20)) n = 1u << 20;
        ssize_t got = pread(doc->fd, n ? out + at : &extra, n ? n : 1, (off_t)at);
        if (got < 0 && errno == EINTR) continue;
        if (got < 0) return -1;
        if (!got) return (int64_t)at;
        if (!n) return -2; // grew since the size check
        at += (uint64_t)got;
    }
}

uint32_t hdard_write(void *handle, const uint8_t *src, uint64_t len) {
    Document *doc = handle;
    if (!doc || !doc->writable) return 0;
    void *pool = objc_autoreleasePoolPush();
    id data = ((id (*)(id, SEL, const void *, uint64_t))(void *)objc_msgSend)(
        objc_getClass("NSData"), sel_registerName("dataWithBytes:length:"), src, len);
    // NSDataWritingAtomic. A failed write must not truncate an existing document.
    BOOL written = ((BOOL (*)(id, SEL, id, uint64_t, id *))(void *)objc_msgSend)(
        data, sel_registerName("writeToURL:options:error:"), doc->url, 1, NULL);
    objc_autoreleasePoolPop(pool);
    return written;
}
