// Finds out what the device lets an app do that could be faster than gadgets.
@import Foundation;
@import VideoToolbox;
@import CoreMedia;
#include <sys/mman.h>
#include <libkern/OSCacheControl.h>
#include <errno.h>

#define OUT(...) fprintf(stderr, "HWTEST " __VA_ARGS__)

static CVPixelBufferRef make_frame(int w, int h, int n) {
    CVPixelBufferRef buf = NULL;
    CVPixelBufferCreate(NULL, w, h, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, (__bridge CFDictionaryRef) @{(id) kCVPixelBufferIOSurfacePropertiesKey: @{}}, &buf);
    CVPixelBufferLockBaseAddress(buf, 0);
    for (int p = 0; p < 2; p++) {
        uint8_t *d = CVPixelBufferGetBaseAddressOfPlane(buf, p); size_t s = CVPixelBufferGetBytesPerRowOfPlane(buf, p);
        for (int y = 0; y < h >> p; y++) for (int x = 0; x < w; x++) d[y * s + x] = 16 + ((x * 3 + n * 7) ^ (y * 2 + n * 3)) % 200;
    }
    CVPixelBufferUnlockBaseAddress(buf, 0);
    return buf;
}
static size_t encoded_bytes; static int encoded_frames;
static void on_frame(void *a, void *b, OSStatus st, VTEncodeInfoFlags f, CMSampleBufferRef s) {
    if (st == noErr && s) { encoded_bytes += CMSampleBufferGetTotalSampleSize(s); encoded_frames++; }
}
static void encode(int w, int h, int count, CMVideoCodecType codec, const char *name) {
    CVPixelBufferRef fr[16]; for (int i = 0; i < 16; i++) fr[i] = make_frame(w, h, i);
    VTCompressionSessionRef s = NULL; encoded_bytes = 0; encoded_frames = 0;
    OSStatus st = VTCompressionSessionCreate(NULL, w, h, codec, NULL, NULL, NULL, on_frame, NULL, &s);
    if (st != noErr) { OUT("%s %dx%d: can't create encoder (%d)\n", name, w, h, (int) st); return; }
    VTSessionSetProperty(s, kVTCompressionPropertyKey_AverageBitRate, (__bridge CFTypeRef) @(w * h * 3));
    CFTimeInterval t = CFAbsoluteTimeGetCurrent();
    for (int i = 0; i < count; i++) VTCompressionSessionEncodeFrame(s, fr[i % 16], CMTimeMake(i, 25), CMTimeMake(1, 25), NULL, NULL, NULL);
    VTCompressionSessionCompleteFrames(s, kCMTimeInvalid);
    t = CFAbsoluteTimeGetCurrent() - t;
    OUT("encode %s %dx%d: %d frames in %.2f s = %.0f fps, %zu KB\n", name, w, h, encoded_frames, t, encoded_frames / t, encoded_bytes / 1024);
    VTCompressionSessionInvalidate(s); CFRelease(s); for (int i = 0; i < 16; i++) CVPixelBufferRelease(fr[i]);
}
void hardware_test(void) {
    encode(640, 360, 250, kCMVideoCodecType_H264, "h264"); encode(1920, 1080, 250, kCMVideoCodecType_H264, "h264"); encode(1920, 1080, 250, kCMVideoCodecType_HEVC, "hevc");
    const uint32_t code[] = {0x52800540, 0xd65f03c0}; // mov w0, 42; ret
    size_t sz = 16384;
    void *j = mmap(NULL, sz, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);
    OUT("jit: mmap with MAP_JIT: %s\n", j == MAP_FAILED ? strerror(errno) : "allowed");
    void *x = mmap(NULL, sz, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANON, -1, 0);
    OUT("jit: mmap writable and executable: %s\n", x == MAP_FAILED ? strerror(errno) : "allowed");
    void *p = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    memcpy(p, code, sizeof(code)); sys_icache_invalidate(p, sizeof(code));
    int e = mprotect(p, sz, PROT_READ | PROT_EXEC);
    OUT("jit: make written memory executable: %s\n", e < 0 ? strerror(errno) : "allowed");
    OUT("DONE, now trying to run it\n");
    if (e == 0) OUT("jit: running it returned %d\n", ((int (*)(void)) p)());
}
