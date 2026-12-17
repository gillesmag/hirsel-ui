// Files in Library/{Application Support,Caches}/<bundle-id>/Hirsel.
// All app-supplied names are single components, always relative to a
// pinned directory descriptor. Never truncate an existing file in place.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "hdars_abi.h"
#include "darwin_paths.h"
#define PAYLOAD_LIMIT (1u << 20)
#include "darwin_wire.h"

HIRSEL_ABI_TEXT

enum { UNAVAILABLE = -1, INVALID = -2, TOO_LARGE = -3, CHANGED = -4, MISSING = -5 };
#define FILE_LIMIT (64u << 20)

static int failure(void) { return errno == ENOENT ? MISSING : UNAVAILABLE; }

static int filename(const uint8_t *src, uint64_t len, char dst[256]) {
    if (!src || !len || len > 255 || src[0] == '.' || memchr(src, '/', len) ||
        memchr(src, ':', len) || memchr(src, '\0', len)) return 0;
    id text = make_nsstring(src, len);
    if (!text) return 0;
    SEND0(void, text, "release");
    memcpy(dst, src, len);
    dst[len] = '\0';
    return 1;
}

// Do not allow the bundle directory or the storage directory to redirect
// into an unrelated location. All created directories are user-private.
static int child_dir(int parent, const char *name, BOOL create) {
    if (parent < 0) return parent;
    int fd = UNAVAILABLE;
    if (!create || !mkdirat(parent, name, 0700) || errno == EEXIST) {
        fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0) fd = failure();
        else {
            struct stat s;
            if (fstat(fd, &s) || s.st_uid != geteuid() || (s.st_mode & 0022)) {
                close(fd);
                fd = UNAVAILABLE;
            }
        }
    }
    close(parent);
    return fd;
}

static int storage_dir(uint32_t kind, BOOL create) {
    if (kind != 13 && kind != 14) return UNAVAILABLE;
    const char *name = SEND0(const char *, storage_identifier(), "UTF8String");
    if (!name) return UNAVAILABLE;
    const char *path = SEND0(const char *, search_directory(kind, create), "fileSystemRepresentation");
    if (!path) return UNAVAILABLE;
    int base = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW_ANY | O_CLOEXEC);
    if (base < 0) return failure();
    return child_dir(child_dir(base, name, create), "Hirsel", create);
}

static int regular(const struct stat *info) {
    return S_ISREG(info->st_mode) && info->st_nlink == 1 && info->st_uid == geteuid();
}

static int inspect(int dir, const char *name) {
    struct stat s;
    if (fstatat(dir, name, &s, AT_SYMLINK_NOFOLLOW)) return failure();
    return regular(&s) ? 0 : UNAVAILABLE;
}

// fdopendir takes ownership on success. Skip private temporary files,
// symlinks, directories and names outside the public file API.
static int64_t catalog(int dir, uint8_t *dst, uint64_t cap) {
    DIR *handle = fdopendir(dir);
    if (!handle) { close(dir); return UNAVAILABLE; }
    WireOut out = {.ok = 1};
    uint32_t count = 0;
    out_u32(&out, 0);
    int status = 0;
    while (out.ok) {
        errno = 0;
        struct dirent *entry = readdir(handle);
        if (!entry) {
            if (errno) status = UNAVAILABLE;
            break;
        }
        char name[256];
        if (!filename((const uint8_t *)entry->d_name, entry->d_namlen, name) || inspect(dir, name)) continue;
        if (++count > 65536) { status = TOO_LARGE; break; }
        out_cstr(&out, name);
    }
    closedir(handle);
    if (!out.ok) status = TOO_LARGE;
    if (!status && dst && cap >= out.len) {
        memcpy(out.p, &count, sizeof(count)); // little-endian Apple Silicon
        memcpy(dst, out.p, out.len);
    }
    free(out.p);
    return status ? status : (int64_t)out.len;
}

static int64_t contents(int fd, uint8_t *dst, uint64_t cap) {
    struct stat s;
    if (fstat(fd, &s) || !regular(&s) || s.st_size < 0) return UNAVAILABLE;
    if (s.st_size > FILE_LIMIT) return TOO_LARGE;
    if ((uint64_t)s.st_size > cap || !dst) return s.st_size;
    int64_t at = 0;
    while (at < s.st_size) {
        ssize_t n = read(fd, dst + at, (size_t)(s.st_size - at));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return CHANGED;
        at += n;
    }
    return !fstat(fd, &s) && s.st_size == at ? at : CHANGED;
}

int64_t hdars_read(uint32_t kind, const uint8_t *key, uint64_t len, uint8_t *dst, uint64_t cap) {
    void *pool = objc_autoreleasePoolPush();
    char name[256];
    int dir = !len || filename(key, len, name) ? storage_dir(kind, 0) : INVALID;
    int64_t status = dir;
    if (dir >= 0 && !len) status = catalog(dir, dst, cap);
    else if (dir >= 0) {
        status = inspect(dir, name);
        if (!status) {
            int fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
            status = fd < 0 ? failure() : contents(fd, dst, cap);
            if (fd >= 0) close(fd);
        }
        close(dir);
    }
    objc_autoreleasePoolPop(pool);
    return status;
}

static int replace(int dir, const char *name, const uint8_t *src, uint64_t len) {
    int status = inspect(dir, name);
    if (status && status != MISSING) return status;
    id uuid = SEND0(id, objc_getClass("NSUUID"), "UUID");
    const char *s = SEND0(const char *, SEND0(id, uuid, "UUIDString"), "UTF8String");
    if (!s || strlen(s) != 36) return UNAVAILABLE;
    char tmp[38] = {'.'};
    memcpy(tmp + 1, s, 36);
    int fd = openat(dir, tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return UNAVAILABLE;
    uint64_t at = 0;
    while (at < len) {
        ssize_t n = write(fd, src + at, len - at);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        at += (uint64_t)n;
    }
    if (!close(fd) && at == len && !renameat(dir, tmp, dir, name)) return 0;
    unlinkat(dir, tmp, 0);
    return UNAVAILABLE;
}

int64_t hdars_write(uint32_t kind, const uint8_t *key, uint64_t len, const uint8_t *src, uint64_t n) {
    if (n > FILE_LIMIT || (n && !src)) return TOO_LARGE;
    void *pool = objc_autoreleasePoolPush();
    char name[256];
    int dir = filename(key, len, name) ? storage_dir(kind, 1) : INVALID;
    int status = dir;
    if (dir >= 0) {
        status = replace(dir, name, src, n);
        close(dir);
    }
    objc_autoreleasePoolPop(pool);
    return status;
}

int64_t hdars_remove(uint32_t kind, const uint8_t *key, uint64_t len) {
    void *pool = objc_autoreleasePoolPush();
    char name[256];
    int dir = filename(key, len, name) ? storage_dir(kind, 0) : INVALID;
    int status = dir;
    if (dir >= 0) {
        status = inspect(dir, name);
        if (!status && unlinkat(dir, name, 0)) status = failure();
        close(dir);
    }
    objc_autoreleasePoolPop(pool);
    return status;
}
