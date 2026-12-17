// Read-only user-selected folders. No directory represented here can be
// constructed from a string, incoming URL, OpenFile or SaveFile panel.
#include <dirent.h>
#include "hdarfo_abi.h"
#include "darwin_scope.h"
#define PAYLOAD_LIMIT (1u << 20)
#include "darwin_wire.h"

HIRSEL_ABI_TEXT

#define FOLDER_FILE_LIMIT (64u << 20)
enum { UNAVAILABLE = -1, INVALID = -2, MISSING = -3, TOO_LARGE = -4 };

void *hdarfo_selected(uint32_t window_id, uint32_t request, uint32_t index) {
    void *pool = objc_autoreleasePoolPush();
    const DarwinServicesV1 *host = window_services();
    id url = host ? host->copy_folder(window_id, request, index) : NULL;
    ScopedItem *folder = open_item(url, 0, 0, 1);
    objc_autoreleasePoolPop(pool);
    return folder;
}

void hdarfo_release(void *folder) { release_item(folder); }

uint32_t hdarfo_bookmark(void *folder, uint8_t *dst, uint64_t cap) {
    return item_bookmark(folder, dst, cap);
}

void *hdarfo_reopen(const uint8_t *src, uint64_t n, uint32_t *stale, uint64_t words) {
    return reopen_item(src, n, stale, words, 1);
}

// A list owns its encoded bytes. A file owns the descriptor checked
// during the size query. Neither needs to look up the same path again.
typedef struct {
    int fd;
    struct stat identity;
    uint8_t *entries;
    uint64_t len;
} FolderData;

void hdarfo_close_snapshot(void *handle) {
    FolderData *data = handle;
    if (!data) return;
    if (data->fd >= 0) close(data->fd);
    free(data->entries);
    free(data);
}

static BOOL relative_name(const uint8_t *src, uint64_t len, BOOL listing, char path[1024]) {
    if (!len && listing) { strcpy(path, "."); return 1; }
    if (!src || !len || len >= 1024 || memchr(src, 0, len)) return 0;
    memcpy(path, src, len);
    path[len] = '\0';
    for (const char *s = path; ; ) {
        size_t n = strcspn(s, "/");
        if (!n || (s[0] == '.' && (n == 1 || (n == 2 && s[1] == '.')))) return 0;
        if (!s[n]) return 1;
        s += n + 1;
    }
}

static BOOL admissible(const struct stat *info, dev_t volume, BOOL directory) {
    if (info->st_dev != volume) return 0;
    if (directory) return S_ISDIR(info->st_mode);
    return S_ISREG(info->st_mode) && info->st_nlink == 1 && info->st_size >= 0;
}

static int64_t entries(FolderData *data, dev_t volume, size_t prefix, uint64_t limit) {
    // openat rather than dup gives each walk its own directory position.
    DIR *handle = fdopendir(data->fd);
    if (!handle) return UNAVAILABLE;
    int fd = data->fd;
    data->fd = -1;
    WireOut out = {.ok = 1};
    uint32_t count = 0;
    int status = 0;
    out_u32(&out, 0);
    while (out.ok) {
        errno = 0;
        struct dirent *entry = readdir(handle);
        if (!entry) {
            if (errno) status = UNAVAILABLE;
            break;
        }
        const char *name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..") || prefix + entry->d_namlen >= 1024) continue;
        struct stat info;
        if (fstatat(fd, name, &info, AT_SYMLINK_NOFOLLOW)) continue;
        BOOL directory = S_ISDIR(info.st_mode);
        if (!admissible(&info, volume, directory)) continue;
        id text = make_nsstring((const uint8_t *)name, entry->d_namlen);
        if (!text) continue;
        SEND0(void, text, "release");
        if (++count > 65536) { status = TOO_LARGE; break; }
        out_cstr(&out, name);
        out_u32(&out, directory ? 2 : 1);
        if (!directory) {
            out_u32(&out, (uint32_t)info.st_size);
            out_u32(&out, (uint32_t)((uint64_t)info.st_size >> 32));
        }
    }
    closedir(handle);
    if (!out.ok || out.len > limit) status = TOO_LARGE;
    if (status) { free(out.p); return status; }
    memcpy(out.p, &count, sizeof(count)); // little-endian Apple Silicon
    data->entries = out.p;
    return (int64_t)out.len;
}

static int64_t inspect(FolderData *data, ScopedItem *folder, const char *path,
                       BOOL listing, uint64_t limit, size_t prefix) {
    struct stat root, before;
    if (fstat(folder->fd, &root)) return UNAVAILABLE;
    // Reject links along the entire walk. Check the type before opening
    // to skip devices and FIFOs, then verify the exact object we received.
    if (fstatat(folder->fd, path, &before, AT_SYMLINK_NOFOLLOW_ANY | AT_RESOLVE_BENEATH))
        return errno == ENOENT ? MISSING : UNAVAILABLE;
    if (!admissible(&before, root.st_dev, listing)) return UNAVAILABLE;
    int flags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW_ANY | O_RESOLVE_BENEATH | O_NONBLOCK | O_NOCTTY;
    data->fd = openat(folder->fd, path, flags | (listing ? O_DIRECTORY : 0));
    if (data->fd < 0 || fstat(data->fd, &data->identity) ||
        data->identity.st_ino != before.st_ino || !admissible(&data->identity, root.st_dev, listing))
        return UNAVAILABLE;
    if (listing) return entries(data, root.st_dev, prefix, limit);
    int64_t size = data->identity.st_size;
    return size > FOLDER_FILE_LIMIT || (uint64_t)size > limit ? TOO_LARGE : size;
}

void *hdarfo_snapshot(void *folder, const uint8_t *src, uint64_t len, uint32_t listing,
                       uint64_t max_bytes, int64_t *size, uint64_t words) {
    if (!folder || !size || !words || listing > 1) return NULL;
    char path[1024];
    if (!relative_name(src, len, listing, path)) { *size = INVALID; return NULL; }
    *size = UNAVAILABLE;
    FolderData *data = calloc(1, sizeof(*data));
    if (!data) return NULL;
    data->fd = -1;
    void *pool = objc_autoreleasePoolPush();
    *size = inspect(data, folder, path, listing, max_bytes, len ? len + 1 : 0);
    objc_autoreleasePoolPop(pool);
    if (*size < 0) { hdarfo_close_snapshot(data); return NULL; }
    data->len = (uint64_t)*size;
    return data;
}

int64_t hdarfo_read(void *handle, uint8_t *out, uint64_t cap) {
    FolderData *data = handle;
    if (!data || cap != data->len || (cap && !out)) return -1;
    if (data->entries) {
        memcpy(out, data->entries, cap);
        return (int64_t)cap;
    }
    int64_t n = read_item(data->fd, out, cap);
    struct stat s;
    if (n < 0 || fstat(data->fd, &s)) return n == -2 ? -2 : -1;
    if (s.st_size != data->identity.st_size || s.st_nlink != 1 ||
        s.st_mtimespec.tv_sec != data->identity.st_mtimespec.tv_sec ||
        s.st_mtimespec.tv_nsec != data->identity.st_mtimespec.tv_nsec) return -2;
    return n;
}
