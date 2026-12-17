// Compiled only in the isolated test package. The app that resolves a
// security-scoped bookmark must be the one that created it.
#include "probe_abi.h"
#include "darwin_objc.h"

HIRSEL_ABI_TEXT

uint32_t probe_seed(void) {
    void *pool = objc_autoreleasePoolPush();
    id bundle = app_bundle();
    id identifier = SEND0(id, bundle, "bundleIdentifier");
    if (!SEND1(BOOL, identifier, "hasPrefix:", id, ns("local.hirsel.native-fixture-"))) {
        objc_autoreleasePoolPop(pool);
        return 0;
    }
    id url = SEND3(id, bundle, "URLForResource:withExtension:subdirectory:", id, ns("test"),
                   id, ns("txt"), id, ns("assets"));
    id data = MSG4(id, url, sel_registerName("bookmarkDataWithOptions:includingResourceValuesForKeys:relativeToURL:error:"),
                   uint64_t, (1u << 11) | (1u << 12), id, NULL, id, NULL, id *, NULL);
    id store = SEND0(id, objc_getClass("NSUserDefaults"), "standardUserDefaults");
    if (data) SEND2(void, store, "setObject:forKey:", id, data, id, ns("hirsel.bookmark.v1.fixture"));
    id parent = SEND0(id, url, "URLByDeletingLastPathComponent");
    id folder = MSG4(id, parent, sel_registerName("bookmarkDataWithOptions:includingResourceValuesForKeys:relativeToURL:error:"),
                     uint64_t, (1u << 11) | (1u << 12), id, NULL, id, NULL, id *, NULL);
    if (folder) SEND2(void, store, "setObject:forKey:", id, folder, id, ns("hirsel.bookmark.v1.assets"));
    objc_autoreleasePoolPop(pool);
    return data != NULL && folder != NULL;
}
