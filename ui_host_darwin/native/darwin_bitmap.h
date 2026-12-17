// A private RGBA bitmap. AppKit owns the storage.
#pragma once
#include "darwin_objc.h"
extern id const NSDeviceRGBColorSpace;

static inline id new_bitmap(uint32_t width, uint32_t height) {
    return ((id (*)(id, SEL, uint8_t **, long, long, long, long, BOOL, BOOL, id, long, long))(void *)objc_msgSend)(
        SEND0(id, objc_getClass("NSBitmapImageRep"), "alloc"),
        sel_registerName("initWithBitmapDataPlanes:pixelsWide:pixelsHigh:bitsPerSample:samplesPerPixel:"
                         "hasAlpha:isPlanar:colorSpaceName:bytesPerRow:bitsPerPixel:"),
        NULL, width, height, 8, 4, 1, 0, NSDeviceRGBColorSpace, width * 4, 32);
}
