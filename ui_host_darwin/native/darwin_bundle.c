// Read-only access to the current application's assets. Never treat a raw
// executable's working directory as a bundle. O_NOFOLLOW_ANY is Darwin's
// whole-path symlink check, including intermediate directories.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "hdarb_abi.h"
#include "darwin_objc.h"

HIRSEL_ABI_TEXT

#include "darwin_assets.h"

// A density is an ASCII decimal followed by x, independent of the user's
// locale. Accept e.g. 2x, 1.5x and 2.0x. Ignore unrelated directory names.
static float density(const char *s, size_t n) {
    if (n < 2 || n > 10 || s[n - 1] != 'x' || s[0] == '.' || s[n - 2] == '.') return 0;
    uint32_t number = 0, divisor = 1;
    BOOL fractional = 0;
    for (size_t i = 0; i + 1 < n; ++i) {
        if (s[i] == '.' && !fractional) { fractional = 1; continue; }
        if (s[i] < '0' || s[i] > '9') return 0;
        number = number * 10 + (s[i] - '0');
        if (fractional) divisor *= 10;
    }
    return (float)number / divisor;
}

static BOOL better(float target, float a, float b) {
    if (!b) return 1;
    if (a == b) return 0;
    if (a > b) return target > b && (target < 2 || target > (a + b) / 2);
    return target <= a || (target >= 2 && target <= (a + b) / 2);
}

static BOOL regular_asset(int dir, const char *name) {
    int fd = openat(dir, name, O_RDONLY | O_NOFOLLOW_ANY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return 0;
    struct stat s;
    BOOL ok = !fstat(fd, &s) && S_ISREG(s.st_mode);
    close(fd);
    return ok;
}

// Inspect just the requested asset's siblings, without enumerating the
// bundle into Hirsel. A later read repeats all the path and size checks.
uint32_t hdarb_variant(const uint8_t *name, uint64_t len, float target, uint8_t *dst, uint64_t cap) {
    if (!isfinite(target) || target <= 0 || !dst) return 0;
    char path[1024], best[1024] = {0};
    void *pool = objc_autoreleasePoolPush();
    int dir = bundle_directory(name, len, path);
    objc_autoreleasePoolPop(pool);
    if (dir < 0) return 0;
    char *file = strrchr(path, '/');
    if (file) {
        *file = 0;
        int parent = openat(dir, path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW_ANY | O_CLOEXEC);
        close(dir);
        if (parent < 0) return 0;
        *file++ = '/';
        dir = parent;
    } else file = path;
    DIR *handle = fdopendir(dir);
    if (!handle) { close(dir); return 0; }
    size_t prefix = file - path, length = len - prefix;
    const char *dot = strrchr(file, '.');
    size_t stem = dot && dot != file ? (size_t)(dot - file) : length;
    size_t ext = length - stem;
    float chosen = 0;
    unsigned priority = 0;
    if (regular_asset(dirfd(handle), file)) {
        memcpy(best, path, len + 1);
        chosen = 1;
        priority = 3;
    }
    struct dirent *entry;
    while ((entry = readdir(handle))) {
        const char *s = entry->d_name;
        size_t n = strlen(s);
        float scale;
        unsigned kind;
        char candidate[1024];
        memcpy(candidate, path, prefix);
        if (n > length + 1 && s[stem] == '@' && !memcmp(s, file, stem) &&
            !memcmp(s + n - ext, file + stem, ext)) {
            scale = density(s + stem + 1, n - length - 1);
            if (!scale || prefix + n >= sizeof(candidate)) continue;
            memcpy(candidate + prefix, s, n + 1);
            kind = 2;
        } else {
            scale = density(s, n);
            if (!scale || len + n + 1 >= sizeof(candidate)) continue;
            memcpy(candidate + prefix, s, n);
            candidate[prefix + n] = '/';
            memcpy(candidate + prefix + n + 1, file, length + 1);
            kind = 1;
        }
        if (scale == chosen) {
            if (kind < priority || (kind == priority && strcmp(candidate, best) >= 0)) continue;
        } else if (!better(target, scale, chosen)) continue;
        if (!regular_asset(dirfd(handle), candidate + prefix)) continue;
        memcpy(best, candidate, strlen(candidate) + 1);
        chosen = scale;
        priority = kind;
    }
    closedir(handle);
    uint32_t count = (uint32_t)strlen(best);
    if (!count || cap < count + 8) return 0;
    memcpy(dst, &chosen, 4);
    memcpy(dst + 4, &count, 4);
    memcpy(dst + 8, best, count);
    return count + 8;
}

int64_t hdarb_read(const uint8_t *name, uint64_t len, uint8_t *dst, uint64_t cap) {
    void *pool = objc_autoreleasePoolPush();
    int fd = open_asset(name, len);
    objc_autoreleasePoolPop(pool);
    if (fd < 0) return -1;
    struct stat s;
    int64_t result = -1;
    if (!fstat(fd, &s) && S_ISREG(s.st_mode) && s.st_size >= 0 && s.st_size <= (64 << 20)) {
        result = s.st_size;
        if (cap >= (uint64_t)result && dst) {
            uint64_t at = 0;
            while (at < (uint64_t)result) {
                ssize_t n = read(fd, dst + at, (uint64_t)result - at);
                if (n < 0 && errno == EINTR) continue;
                if (n <= 0) { result = -1; break; }
                at += (uint64_t)n;
            }
        }
    }
    close(fd);
    return result;
}
