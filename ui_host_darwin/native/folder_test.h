// Isolate the folder panel from the OpenFile and SaveFile grant paths.
#include <sys/stat.h>
#include <unistd.h>

static void *folderSnapshot(void *folder, const char *path, BOOL listing, uint64_t cap, int64_t *n) {
    return hdarfo_snapshot(folder, (const uint8_t *)path, strlen(path), listing, cap, n, 1);
}

static void folderTests(NSString *scratch) {
    Fixture f = {0};
    NSWindow *win = create(&f, @"Folders", 0);
    uint32_t window = (uint32_t)f.meta[3];
    NSFileManager *fm = NSFileManager.defaultManager;
    NSString *root = [scratch stringByAppendingPathComponent:@"Folder"];
    NSString *child = [root stringByAppendingPathComponent:@"child"];
    NSString *name = [child stringByAppendingPathComponent:@"🙂.txt"];
    NSString *outside = [scratch stringByAppendingPathComponent:@"outside"];
    assert([fm createDirectoryAtPath:child withIntermediateDirectories:YES attributes:nil error:nil]);
    assert([utf8(@"hello") writeToFile:name atomically:YES]);
    assert([utf8(@"secret") writeToFile:outside atomically:YES]);
    assert(!symlink("../outside", [root stringByAppendingPathComponent:@"link"].fileSystemRepresentation));
    assert(!symlink("child", [root stringByAppendingPathComponent:@"alias"].fileSystemRepresentation));
    assert(!link(outside.fileSystemRepresentation, [root stringByAppendingPathComponent:@"other"].fileSystemRepresentation));
    assert(!mkfifo([root stringByAppendingPathComponent:@"pipe"].fileSystemRepresentation, 0600));

    temporaryURL = [NSURL fileURLWithPath:root isDirectory:YES];
    selectFile(&f, win, 201, 1);
    assert(!hdarfo_selected(window, 201, 0)); // Type mismatch even if the URL is a folder.
    selectFile(&f, win, 202, 2);
    assert(!hdard_selected(window, 202, 0));
    assert(!hdarfo_selected(window, 202, 1) && !hdarfo_selected(window + 1, 202, 0));
    void *folder = hdarfo_selected(window, 202, 0);
    assert(folder);
    drain(&f);
    assert(!hdarfo_selected(window, 202, 0));
    temporaryURL = [NSURL fileURLWithPath:name];
    selectFile(&f, win, 203, 2);
    assert(!hdarfo_selected(window, 203, 0));
    hdarw_close(f.host);
    temporaryURL = nil;

    int64_t n;
    uint8_t bytes[8192];
    for (int i = 0; i < 2; ++i) {
        void *list = folderSnapshot(folder, "", YES, sizeof bytes, &n);
        assert(list && n == 17 && hdarfo_read(list, bytes, n) == n);
        assert(!memcmp(bytes, "\1\0\0\0\5\0\0\0child\2\0\0\0", n)); // Link, hard link and FIFO omitted.
        hdarfo_close_snapshot(list);
    }
    void *list = folderSnapshot(folder, "child", YES, sizeof bytes, &n);
    assert(list && n > 20 && hdarfo_read(list, bytes, n) == n && bytes[0] == 1);
    hdarfo_close_snapshot(list);
    assert(!folderSnapshot(folder, "", YES, 8, &n) && n == -4);
    assert(!folderSnapshot(folder, "child/🙂.txt", NO, 4, &n) && n == -4);
    assert(!folderSnapshot(folder, "missing", NO, 128, &n) && n == -3);
    const char *bad[] = {"", "..", "/outside", "child/../outside", "./child", "child//file",
                         "child/", "pipe", "link", "other", "alias/🙂.txt", "child"};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i)
        assert(!folderSnapshot(folder, bad[i], NO, 128, &n));
    assert(!hdarfo_snapshot(folder, (const uint8_t *)"child\0/🙂.txt", 15, 0, 100, &n, 1) && n == -2);
    assert(!folderSnapshot(folder, "alias", YES, 1024, &n));

    uint32_t len = hdarfo_bookmark(folder, bytes, sizeof bytes);
    assert(len && len <= sizeof bytes);
    if (NSBundle.mainBundle.bundleIdentifier) {
        uint32_t stale;
        assert(!hdard_reopen(bytes, len, &stale, 1));
        void *again = hdarfo_reopen(bytes, len, &stale, 1);
        assert(again);
        hdarfo_release(again);
    }
    void *read = folderSnapshot(folder, "child/🙂.txt", NO, 5, &n);
    assert(read && n == 5 && hdarfo_read(read, bytes, 4) < 0);
    assert([utf8(@"size grows") writeToFile:name atomically:NO]);
    assert(hdarfo_read(read, bytes, 5) == -2);
    hdarfo_close_snapshot(read);

    // Replacing the selected directory by name cannot redirect its descriptor.
    assert([fm moveItemAtPath:root toPath:[scratch stringByAppendingPathComponent:@"moved"] error:nil]);
    assert([fm createDirectoryAtPath:child withIntermediateDirectories:YES attributes:nil error:nil]);
    assert([utf8(@"impostor") writeToFile:name atomically:YES]);
    assert(!hdarfo_bookmark(folder, bytes, sizeof bytes));
    read = folderSnapshot(folder, "child/🙂.txt", NO, 20, &n);
    assert(read && n == 10 && hdarfo_read(read, bytes, n) == n && !memcmp(bytes, "size grows", n));
    hdarfo_close_snapshot(read);
    hdarfo_release(folder);
}
