// Included from plugin_test.h. Each draw uses two ordinary 1x1 posters,
// so we can see whether binding one changed an unrelated atlas region.
static const uint32_t posterDims = (1 << 16) | 1;
static const uint32_t green = 0xff00ff00, white = 0xffffffff;
static const uint32_t redPixel = 0xff0000ff, bluePixel = 0xffff0000;

static void *posterRenderer(Fixture *f) {
    void *gpu = hdarg_create(f->meta[0], 360, 240, NULL, 0);
    uint32_t atlas[10] = {0, green, white};
    assert(gpu && !hdarg_upload_images(gpu, atlas, 10));
    return gpu;
}

static uint32_t samplePosters(void *gpu, uint32_t expectedSecond) {
    union { uint32_t u[64]; float f[64]; } scene = {0};
    for (int i = 0; i < 2; ++i) {
        float *f = &scene.f[i * 32];
        uint32_t *u = &scene.u[i * 32];
        f[0] = i * 12;
        f[2] = f[3] = 12;
        f[8] = f[9] = f[10] = f[11] = 1;
        u[17] = 7; // KIND_IMAGE
        u[19] = i + 1;
        f[22] = f[23] = 1;
        f[26] = 24;
        f[27] = 12;
        u[28] = i + 1;
        u[29] = posterDims;
    }
    uint32_t pixels[24 * 12] = {0};
    assert(!hdarg_render_offscreen(gpu, scene.u, 64, 24, 12, 1, 0xff,
                                   (uint8_t *)pixels, sizeof(pixels)));
    assert(pixels[24 * 6 + 18] == expectedSecond);
    return pixels[24 * 6 + 6];
}

static void publishSurface(uint64_t token, uint32_t pixel) {
    NSDictionary *attrs = @{
        (__bridge NSString *)kCVPixelBufferIOSurfacePropertiesKey: @{},
        (__bridge NSString *)kCVPixelBufferMetalCompatibilityKey: @YES
    };
    CVPixelBufferRef buffer = NULL;
    assert(!CVPixelBufferCreate(NULL, 16, 16, kCVPixelFormatType_32BGRA, (__bridge CFDictionaryRef)attrs, &buffer));
    assert(!CVPixelBufferLockBaseAddress(buffer, 0));
    uint8_t *base = CVPixelBufferGetBaseAddress(buffer);
    for (int y = 0; y < 16; ++y) {
        uint32_t *row = (uint32_t *)(base + y * CVPixelBufferGetBytesPerRow(buffer));
        for (int x = 0; x < 16; ++x)
            row[x] = (pixel & 0xff00ff00) | ((pixel & 255) << 16) | ((pixel >> 16) & 255);
    }
    CVPixelBufferUnlockBaseAddress(buffer, 0);
    assert(hdarw_plugin_frame(token, buffer));
    CVPixelBufferRelease(buffer); // No caller reference spans the render.
}

static void nv12Frames(Fixture *f, void *gpu, uint64_t token) {
    // Encodings of saturated red in BT.601 and BT.709, full and video
    // ranges. A black/white test alone misses swapped Cr and Cb.
    const uint8_t colors[][3] = {{76, 85, 255}, {81, 90, 240}, {54, 99, 255}, {63, 102, 240}};
    NSDictionary *attrs = @{
        (__bridge NSString *)kCVPixelBufferIOSurfacePropertiesKey: @{},
        (__bridge NSString *)kCVPixelBufferMetalCompatibilityKey: @YES
    };
    for (int i = 0; i < 5; ++i) {
        CVPixelBufferRef buffer = NULL;
        OSType format = i % 2 ? kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange
                              : kCVPixelFormatType_420YpCbCr8BiPlanarFullRange;
        assert(!CVPixelBufferCreate(NULL, 16, 16, format, (__bridge CFDictionaryRef)attrs, &buffer));
        if (i) CVBufferSetAttachment(buffer, kCVImageBufferYCbCrMatrixKey,
                    i == 4 ? kCVImageBufferYCbCrMatrix_ITU_R_2020 :
                    i >= 2 ? kCVImageBufferYCbCrMatrix_ITU_R_709_2 : kCVImageBufferYCbCrMatrix_ITU_R_601_4,
                    kCVAttachmentMode_ShouldPropagate);
        assert(!CVPixelBufferLockBaseAddress(buffer, 0));
        for (int plane = 0; plane < 2; ++plane) {
            uint8_t *base = CVPixelBufferGetBaseAddressOfPlane(buffer, plane);
            for (int y = 0; y < (plane ? 8 : 16); ++y) {
                uint8_t *row = base + y * CVPixelBufferGetBytesPerRowOfPlane(buffer, plane);
                for (int x = 0; x < 16; ++x) row[x] = colors[i % 4][plane ? 1 + x % 2 : 0];
            }
        }
        CVPixelBufferUnlockBaseAddress(buffer, 0);
        assert(hdarw_plugin_frame(token, buffer));
        CVPixelBufferRelease(buffer);
        if (i == 4) {
            // An unsupported matrix must leave the buffer available to
            // the color-managed Core Image path and keep the last texture.
            assert(!hdarw_take_texture(f->host, 10, 16, 16, 1, posterDims));
            assert((samplePosters(gpu, white) & 255) > 250);
            uint32_t converted[256];
            assert(hdarw_take_frame(f->host, 10, 16, 16, 0, converted, 256));
            assert(samplePosters(gpu, white) == green);
        } else {
            assert(hdarw_take_texture(f->host, 10, 16, 16, 1, posterDims));
            uint32_t color = samplePosters(gpu, white);
            assert((color & 255) > 250 && ((color >> 8) & 255) < 4 &&
                   ((color >> 16) & 255) < 4 && color >> 24 == 255);
        }
    }
}

static void metalFrames(Fixture *a, Fixture *b, uint64_t ta, uint64_t tb) {
    void *first = posterRenderer(a), *second = posterRenderer(b);
    assert(samplePosters(first, white) == green);
    publishSurface(ta, redPixel);
    assert(!hdarw_take_texture(a->host, 10, 15, 16, 1, posterDims));
    assert(!hdarw_take_texture(a->host, 10, 16, 16, 1, 0));
    assert(!hdarw_take_texture(b->host, 10, 16, 16, 1, posterDims));
    assert(hdarw_take_texture(a->host, 10, 16, 16, 1, posterDims));
    assert(!hdarw_take_texture(a->host, 10, 16, 16, 1, posterDims));
    assert(samplePosters(first, white) == redPixel && samplePosters(second, white) == green);
    publishSurface(tb, bluePixel);
    assert(hdarw_take_texture(b->host, 10, 16, 16, 1, posterDims));
    assert(samplePosters(first, white) == redPixel && samplePosters(second, white) == bluePixel);
    assert(hdarw_release_texture(b->host, 10) && !hdarw_release_texture(b->host, 10));
    assert(samplePosters(second, white) == green);

    PluginProbe probes[8] = {0};
    for (uint32_t i = 0; i < 8; ++i) {
        HirselPluginV1 desc = {&probes[i], NULL, probeCall, NULL, probeDispose};
        uint64_t token = hdarw_register_plugin_v1(a->meta[3], 40 + i, &desc);
        assert(token);
        publishSurface(token, bluePixel);
        assert(!hdarw_take_texture(a->host, 40 + i, 16, 16, 1, posterDims)); // duplicate
        assert(hdarw_take_texture(a->host, 40 + i, 16, 16, i + 2, posterDims) == (i < 7));
    }
    assert(samplePosters(first, bluePixel) == redPixel);
    assert(hdarw_plugin_remove(a->host, 40) && probes[0].disposed);
    assert(samplePosters(first, white) == redPixel);
    // The ninth frame stayed available after the limit was hit.
    assert(hdarw_take_texture(a->host, 47, 16, 16, 2, posterDims));
    assert(samplePosters(first, bluePixel) == redPixel);
    for (uint32_t i = 1; i < 8; ++i) assert(hdarw_plugin_remove(a->host, 40 + i) && probes[i].disposed);
    assert(hdarw_plugin_frame(ta, NULL));
    assert(samplePosters(first, white) == green);

    // Non-IOSurface buffers fall back to the CPU route without consuming
    // the frame. A successful CPU read switches off the previous override.
    publishSurface(ta, redPixel);
    assert(hdarw_take_texture(a->host, 10, 16, 16, 1, posterDims));
    CVPixelBufferRef cpu = makeFrame(kCVPixelFormatType_32BGRA);
    assert(!CVPixelBufferGetIOSurface(cpu) && hdarw_plugin_frame(ta, cpu));
    CVPixelBufferRelease(cpu);
    assert(!hdarw_take_texture(a->host, 10, 2, 2, 1, posterDims));
    assert(samplePosters(first, white) == redPixel);
    uint32_t copied[4];
    assert(hdarw_take_frame(a->host, 10, 2, 2, 0, copied, 4));
    assert(copied[0] == 0x80020304 && samplePosters(first, white) == green);
    nv12Frames(a, first, ta);
    hdarg_destroy(first);
    hdarg_destroy(second);
    drain(a); drain(b);
}
