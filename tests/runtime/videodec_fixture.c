// SPDX-License-Identifier: GPL-2.0-or-later
// Drives the libSceVideodec shims through guest-addressed structures with a
// synthetic H.264 stream encoded at run time by VideoToolbox (no game data).
//
// Modes:
//   videodec_fixture run            positive and negative API checks
//   videodec_fixture fatal-multi    two pictures in one access unit (must abort)
//   videodec_fixture fatal-avcc     length-prefixed instead of Annex-B input (must abort)
//   videodec_fixture fatal-nonidr   first picture after Reset is not IDR (must abort)
#include "ps4_videodec.h"
#include "ps4_videodec_h264.h"

#include <VideoToolbox/VideoToolbox.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

recomp_fn_t **g_dispatch_l1[DISPATCH_LEVEL_SIZE];
_Thread_local GuestContext *g_current_ctx;

#define W 352  // not a multiple of 64: pitch padding
#define H 200  // not a multiple of 16: SPS cropping (coded 208)
#define FRAMES 56
#define GOP 28  // longer than the 16-frame reorder depth: exercises bumping before Flush
#define PITCH 384
#define CODED_H 208
#define FRAME_BYTES ((uint64_t)PITCH * CODED_H * 3 / 2)

enum {
    CFG = 0x1000, RSRC = 0x1100, CTRL = 0x1200, INPUT = 0x1300, FBUF = 0x1400, PIC = 0x1500,
    STACK = 0x80000, AU = 0x100000, CPU_MEM = 0x400000, CPU_GPU_MEM = 0x1400000,
    FRAMES_BASE = 0x2000000, FRAME_STRIDE = 0x40000, MEM_SIZE = 0x4000000,
};

static GuestContext ctx;
static uint8_t src_y[FRAMES][H][W];
static uint8_t src_uv[FRAMES][H / 2][W];  // interleaved Cb Cr

typedef struct {
    uint8_t *data;
    size_t size;
    int64_t pts;  // presentation index of the source frame
    bool key;
} AccessUnit;

static AccessUnit units[FRAMES];
static int unit_count;
static uint8_t sps_nal[256], pps_nal[256];
static size_t sps_size, pps_size;

#define CHECK(cond)                                                                   \
    do {                                                                              \
        if (!(cond)) {                                                                \
            fprintf(stderr, "CHECK failed %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
            exit(1);                                                                  \
        }                                                                             \
    } while (0)

static int32_t call(void (*shim)(GuestContext *), uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    ctx.rsp = STACK;
    ctx.rdi = a; ctx.rsi = b; ctx.rdx = c; ctx.rcx = d;
    ctx.rax = 0xdead;
    shim(&ctx);
    CHECK(ctx.rsp == STACK + 8);
    return (int32_t)ctx.rax;
}

static void *g(uint64_t addr) { return ctx.mem_base + addr; }

static void make_frames(void) {
    for (int i = 0; i < FRAMES; i++) {
        int sx = (i * 9) % (W - 48), sy = (i * 5) % (H - 48);
        for (int y = 0; y < H; y++) {
            for (int x = 0; x < W; x++) {
                int v = 40 + x * 140 / W + y * 30 / H;
                if (x >= sx && x < sx + 48 && y >= sy && y < sy + 48) {
                    v = 225;
                }
                src_y[i][y][x] = (uint8_t)v;
            }
        }
        for (int y = 0; y < H / 2; y++) {
            for (int x = 0; x < W / 2; x++) {
                src_uv[i][y][2 * x] = (uint8_t)(100 + x * 50 / (W / 2));
                src_uv[i][y][2 * x + 1] = (uint8_t)(150 - y * 40 / (H / 2) + (i % 6) * 2);
            }
        }
    }
}

static void encode_callback(void *refcon, void *frame_refcon, OSStatus status, VTEncodeInfoFlags flags,
                            CMSampleBufferRef sample) {
    (void)refcon; (void)frame_refcon; (void)flags;
    CHECK(status == noErr && sample);
    CHECK(unit_count < FRAMES);
    CMFormatDescriptionRef fd = CMSampleBufferGetFormatDescription(sample);
    if (sps_size == 0) {
        const uint8_t *p; size_t n; size_t count; int header;
        CHECK(CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fd, 0, &p, &n, &count, &header) == noErr);
        CHECK(count == 2 && header == 4 && n <= sizeof(sps_nal));
        memcpy(sps_nal, p, n); sps_size = n;
        CHECK(CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fd, 1, &p, &n, NULL, NULL) == noErr);
        CHECK(n <= sizeof(pps_nal));
        memcpy(pps_nal, p, n); pps_size = n;
    }
    bool key = true;
    CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sample, false);
    if (attachments && CFArrayGetCount(attachments) > 0) {
        CFDictionaryRef dict = CFArrayGetValueAtIndex(attachments, 0);
        CFBooleanRef not_sync = CFDictionaryGetValue(dict, kCMSampleAttachmentKey_NotSync);
        key = !(not_sync && CFBooleanGetValue(not_sync));
    }
    CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample);
    size_t length = CMBlockBufferGetDataLength(block);
    uint8_t *avcc = malloc(length);
    CHECK(CMBlockBufferCopyDataBytes(block, 0, length, avcc) == noErr);
    // Annex-B: AUD, SPS/PPS before key frames, then the picture's NAL units.
    uint8_t *out = malloc(length * 2 + 512);
    size_t o = 0;
    static const uint8_t aud[] = {0, 0, 0, 1, 0x09, 0xf0};
    memcpy(out + o, aud, sizeof(aud)); o += sizeof(aud);
    if (key) {
        static const uint8_t sc4[] = {0, 0, 0, 1};
        memcpy(out + o, sc4, 4); o += 4;
        memcpy(out + o, sps_nal, sps_size); o += sps_size;
        memcpy(out + o, sc4, 4); o += 4;
        memcpy(out + o, pps_nal, pps_size); o += pps_size;
    }
    int nal_index = 0;
    for (size_t i = 0; i + 4 <= length;) {
        uint32_t n = (uint32_t)avcc[i] << 24 | (uint32_t)avcc[i + 1] << 16 | (uint32_t)avcc[i + 2] << 8 | avcc[i + 3];
        i += 4;
        CHECK(n > 0 && i + n <= length);
        // Alternate 3- and 4-byte start codes to cover both forms.
        if (nal_index++ & 1) {
            out[o++] = 0; out[o++] = 0; out[o++] = 1;
        } else {
            out[o++] = 0; out[o++] = 0; out[o++] = 0; out[o++] = 1;
        }
        memcpy(out + o, avcc + i, n); o += n;
        i += n;
    }
    free(avcc);
    units[unit_count].data = out;
    units[unit_count].size = o;
    units[unit_count].pts = CMSampleBufferGetPresentationTimeStamp(sample).value;
    units[unit_count].key = key;
    unit_count++;
}

static void encode(bool reorder) {
    VTCompressionSessionRef session;
    CHECK(VTCompressionSessionCreate(NULL, W, H, kCMVideoCodecType_H264, NULL, NULL, NULL, encode_callback, NULL,
                                     &session) == noErr);
    VTSessionSetProperty(session, kVTCompressionPropertyKey_ProfileLevel, kVTProfileLevel_H264_High_AutoLevel);
    VTSessionSetProperty(session, kVTCompressionPropertyKey_AllowFrameReordering,
                         reorder ? kCFBooleanTrue : kCFBooleanFalse);
    VTSessionSetProperty(session, kVTCompressionPropertyKey_RealTime, kCFBooleanFalse);
    int gop = GOP, bitrate = 8000000;
    CFNumberRef gop_number = CFNumberCreate(NULL, kCFNumberIntType, &gop);
    CFNumberRef rate_number = CFNumberCreate(NULL, kCFNumberIntType, &bitrate);
    VTSessionSetProperty(session, kVTCompressionPropertyKey_MaxKeyFrameInterval, gop_number);
    VTSessionSetProperty(session, kVTCompressionPropertyKey_AverageBitRate, rate_number);
    CFRelease(gop_number);
    CFRelease(rate_number);
    for (int i = 0; i < FRAMES; i++) {
        CVPixelBufferRef pb;
        CHECK(CVPixelBufferCreate(NULL, W, H, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, NULL, &pb) ==
              kCVReturnSuccess);
        CVPixelBufferLockBaseAddress(pb, 0);
        uint8_t *y = CVPixelBufferGetBaseAddressOfPlane(pb, 0);
        size_t ys = CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
        uint8_t *uv = CVPixelBufferGetBaseAddressOfPlane(pb, 1);
        size_t uvs = CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
        for (int r = 0; r < H; r++) memcpy(y + r * ys, src_y[i][r], W);
        for (int r = 0; r < H / 2; r++) memcpy(uv + r * uvs, src_uv[i][r], W);
        CVPixelBufferUnlockBaseAddress(pb, 0);
        CHECK(VTCompressionSessionEncodeFrame(session, pb, CMTimeMake(i, 30), CMTimeMake(1, 30), NULL, NULL, NULL) ==
              noErr);
        CVPixelBufferRelease(pb);
    }
    CHECK(VTCompressionSessionCompleteFrames(session, kCMTimeInvalid) == noErr);
    VTCompressionSessionInvalidate(session);
    CFRelease(session);
    CHECK(unit_count == FRAMES);
    CHECK(units[0].key && units[0].pts == 0);
}

static void put_config(uint64_t this_size, uint32_t codec, int32_t w, int32_t h) {
    OrbisVideodecConfigInfo cfg = {this_size, codec, 100, 41, w, h, -1, 0};
    memcpy(g(CFG), &cfg, sizeof(cfg));
}

static uint64_t create(void) {
    put_config(sizeof(OrbisVideodecConfigInfo), 0, W, H);
    OrbisVideodecResourceInfo *r = g(RSRC);
    memset(r, 0, sizeof(*r));
    r->thisSize = sizeof(*r);
    CHECK(call(shim_sceVideodecQueryResourceInfo, CFG, RSRC, 0, 0) == 0);
    CHECK(r->frameBufferAlignment == 0x100 && r->maxFrameBufferSize >= FRAME_BYTES);
    CHECK(r->maxFrameBufferSize <= FRAME_STRIDE - 0x100);
    CHECK(r->cpuMemorySize <= CPU_GPU_MEM - CPU_MEM && r->cpuGpuMemorySize <= FRAMES_BASE - CPU_GPU_MEM);
    r->pCpuMemory = CPU_MEM;
    r->pCpuGpuMemory = CPU_GPU_MEM;
    OrbisVideodecCtrl *c = g(CTRL);
    memset(c, 0, sizeof(*c));
    c->thisSize = sizeof(*c);
    CHECK(call(shim_sceVideodecCreateDecoder, CFG, RSRC, CTRL, 0) == 0);
    CHECK(c->thisSize == sizeof(*c) && c->handle != 0 && c->version == 1);
    // The handle is an opaque guest value, not a host pointer.
    CHECK(c->handle >> 48 == 0x5644);
    return c->handle;
}

static void put_frame_buffer(uint64_t addr, uint64_t size) {
    OrbisVideodecFrameBuffer fb = {sizeof(fb), addr, size};
    memcpy(g(FBUF), &fb, sizeof(fb));
    OrbisVideodecPictureInfo *p = g(PIC);
    memset(p, 0xcc, sizeof(*p));
    p->thisSize = sizeof(*p);
}

static int32_t decode_unit(int index, uint64_t fb_addr, uint64_t fb_size) {
    memcpy(g(AU), units[index].data, units[index].size);
    OrbisVideodecInputData in = {sizeof(in), AU, units[index].size, 1000 + (uint64_t)index, 2000 + (uint64_t)index,
                                 0xa000 + (uint64_t)index};
    memcpy(g(INPUT), &in, sizeof(in));
    put_frame_buffer(fb_addr, fb_size);
    return call(shim_sceVideodecDecode, CTRL, INPUT, FBUF, PIC);
}

static double psnr(const uint8_t *a, size_t a_stride, const uint8_t *b, size_t b_stride, int w, int h) {
    double se = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            double d = (double)a[y * a_stride + x] - b[y * b_stride + x];
            se += d * d;
        }
    double mse = se / ((double)w * h);
    return mse == 0 ? 99.0 : 10.0 * log10(255.0 * 255.0 / mse);
}

static int outputs;
static int outputs_during_decode;
static double worst_y = 99, worst_uv = 99;

// Validates one returned picture against the source frame it must show.
static void check_picture(uint64_t fb_addr, int expected_frame) {
    const OrbisVideodecPictureInfo *p = g(PIC);
    CHECK(p->thisSize == sizeof(*p));
    CHECK(p->isValid == 1 && p->codecType == 0 && p->isErrorPic == 0);
    CHECK(p->frameWidth == W && p->framePitch == PITCH && p->frameHeight == CODED_H);
    CHECK(p->codec.avc.frameCropLeftOffset == 0 && p->codec.avc.frameCropTopOffset == 0);
    CHECK(p->codec.avc.frameCropRightOffset == 0 && p->codec.avc.frameCropBottomOffset == CODED_H - H);
    int decode_index = (int)(p->attachedData - 0xa000);
    CHECK(decode_index >= 0 && decode_index < unit_count);
    CHECK(p->ptsData == 1000 + (uint64_t)decode_index);
    if (units[decode_index].pts != expected_frame) {
        fprintf(stderr, "output %d shows source frame %lld, expected %d\n", outputs,
                (long long)units[decode_index].pts, expected_frame);
        exit(1);
    }
    const uint8_t *luma = g(fb_addr);
    const uint8_t *chroma = luma + (uint64_t)PITCH * CODED_H;
    double py = psnr(luma, PITCH, &src_y[expected_frame][0][0], W, W, H);
    double puv = psnr(chroma, PITCH, &src_uv[expected_frame][0][0], W, W, H / 2);
    if (py < worst_y) worst_y = py;
    if (puv < worst_uv) worst_uv = puv;
    if (py < 35.0 || puv < 35.0) {
        fprintf(stderr, "frame %d PSNR Y %.2f UV %.2f below 35 dB\n", expected_frame, py, puv);
        exit(1);
    }
    // The comparison distinguishes neighbouring frames (moving square).
    int other = expected_frame == 0 ? 1 : expected_frame - 1;
    double neighbour = psnr(luma, PITCH, &src_y[other][0][0], W, W, H);
    CHECK(neighbour + 6.0 < py);
    // Cropped rows replicate the last displayed row; bytes past the picture are untouched.
    for (int y = H; y < CODED_H; y++) CHECK(memcmp(luma + (uint64_t)y * PITCH, luma + (uint64_t)(H - 1) * PITCH, W) == 0);
    for (int y = H / 2; y < CODED_H / 2; y++)
        CHECK(memcmp(chroma + (uint64_t)y * PITCH, chroma + (uint64_t)(H / 2 - 1) * PITCH, W) == 0);
    const uint8_t *guard = luma + FRAME_BYTES;
    for (uint64_t i = 0; i < FRAME_STRIDE - FRAME_BYTES; i++) CHECK(guard[i] == 0xa5);
    outputs++;
}

static void reset_frame_memory(void) {
    memset(g(FRAMES_BASE), 0xa5, (size_t)FRAME_STRIDE * 8);
}

// Decodes units [first, last) and flushes; checks display order from `first_frame`.
static void decode_range(int first, int last, int first_frame) {
    outputs = 0;
    int next_frame = first_frame;
    for (int i = first; i < last; i++) {
        uint64_t fb = FRAMES_BASE + (uint64_t)(i % 8) * FRAME_STRIDE;
        CHECK(decode_unit(i, fb, FRAME_STRIDE) == 0);
        if (((OrbisVideodecPictureInfo *)g(PIC))->isValid) {
            check_picture(fb, next_frame++);
            outputs_during_decode++;
        }
    }
    for (int i = 0;; i++) {
        uint64_t fb = FRAMES_BASE + (uint64_t)(i % 8) * FRAME_STRIDE;
        put_frame_buffer(fb, FRAME_STRIDE);
        CHECK(call(shim_sceVideodecFlush, CTRL, FBUF, PIC, 0) == 0);
        if (!((OrbisVideodecPictureInfo *)g(PIC))->isValid) {
            break;
        }
        check_picture(fb, next_frame++);
        CHECK(i < FRAMES);
    }
    CHECK(next_frame - first_frame == last - first);
}

static void run_stream(bool reorder) {
    unit_count = 0;
    sps_size = pps_size = 0;
    encode(reorder);
    bool reordered = false;
    for (int i = 0; i < unit_count; i++) reordered |= units[i].pts != i;
    CHECK(reordered == reorder);  // the encoder really produced B-frame reordering when asked
    H264Nal nal = {sps_nal, sps_size, sps_nal[0] & 0x1f, (sps_nal[0] >> 5) & 3};
    H264Sps sps;
    CHECK(h264_parse_sps(&nal, &sps) == NULL);
    CHECK(sps.coded_width == W && sps.coded_height == CODED_H && sps.crop_bottom == CODED_H - H);
    printf("stream reorder=%d: profile %u level %u poc_type %u reorder_depth %u, %d AUs\n", reorder,
           sps.profile_idc, sps.level_idc, sps.poc_type, h264_reorder_depth(&sps), unit_count);

    create();
    reset_frame_memory();
    worst_y = worst_uv = 99;
    outputs_during_decode = 0;
    decode_range(0, unit_count, 0);
    CHECK(outputs_during_decode >= unit_count - 2 * 16 - 2);
    printf("  decoded %d pictures in display order (%d returned by Decode, rest by Flush), worst PSNR Y %.2f dB "
           "UV %.2f dB\n", unit_count, outputs_during_decode, worst_y, worst_uv);

    // Reset discards state; decoding restarts from the second GOP's IDR.
    CHECK(call(shim_sceVideodecReset, CTRL, 0, 0, 0) == 0);
    int second_idr = -1;
    for (int i = 1; i < unit_count; i++) {
        if (units[i].key) { second_idr = i; break; }
    }
    CHECK(second_idr > 0);
    reset_frame_memory();
    decode_range(second_idr, unit_count, (int)units[second_idr].pts);
    printf("  after Reset: %d pictures from IDR at decode index %d\n", unit_count - second_idr, second_idr);

    CHECK(call(shim_sceVideodecDeleteDecoder, CTRL, 0, 0, 0) == 0);
    put_frame_buffer(FRAMES_BASE, FRAME_STRIDE);
    CHECK(decode_unit(0, FRAMES_BASE, FRAME_STRIDE) == ORBIS_VIDEODEC_ERROR_HANDLE);
    CHECK(call(shim_sceVideodecDeleteDecoder, CTRL, 0, 0, 0) == ORBIS_VIDEODEC_ERROR_HANDLE);
    for (int i = 0; i < unit_count; i++) free(units[i].data);
}

static void negative_cases(void) {
    OrbisVideodecResourceInfo *r = g(RSRC);
    r->thisSize = sizeof(*r);
    put_config(0x30, 0, W, H);
    CHECK(call(shim_sceVideodecQueryResourceInfo, CFG, RSRC, 0, 0) == ORBIS_VIDEODEC_ERROR_STRUCT_SIZE);
    put_config(sizeof(OrbisVideodecConfigInfo), 1, W, H);
    CHECK(call(shim_sceVideodecQueryResourceInfo, CFG, RSRC, 0, 0) == ORBIS_VIDEODEC_ERROR_CODEC_TYPE);
    put_config(sizeof(OrbisVideodecConfigInfo), 0, 0, H);
    CHECK(call(shim_sceVideodecQueryResourceInfo, CFG, RSRC, 0, 0) == ORBIS_VIDEODEC_ERROR_CONFIG_INFO);
    put_config(sizeof(OrbisVideodecConfigInfo), 0, W, H);
    ((OrbisVideodecConfigInfo *)g(CFG))->maxLevel = 43;
    CHECK(call(shim_sceVideodecQueryResourceInfo, CFG, RSRC, 0, 0) == ORBIS_VIDEODEC_ERROR_CONFIG_INFO);
    put_config(sizeof(OrbisVideodecConfigInfo), 0, W, H);
    ((OrbisVideodecConfigInfo *)g(CFG))->videodecFlags = 1;
    CHECK(call(shim_sceVideodecQueryResourceInfo, CFG, RSRC, 0, 0) == ORBIS_VIDEODEC_ERROR_CONFIG_INFO);
    put_config(sizeof(OrbisVideodecConfigInfo), 0, W, H);
    CHECK(call(shim_sceVideodecQueryResourceInfo, 0, RSRC, 0, 0) == ORBIS_VIDEODEC_ERROR_ARGUMENT_POINTER);
    CHECK(call(shim_sceVideodecQueryResourceInfo, MEM_SIZE - 8, RSRC, 0, 0) == ORBIS_VIDEODEC_ERROR_ARGUMENT_POINTER);
    // Create: CPU memory missing or too small.
    CHECK(call(shim_sceVideodecQueryResourceInfo, CFG, RSRC, 0, 0) == 0);
    OrbisVideodecCtrl *c = g(CTRL);
    c->thisSize = sizeof(*c);
    c->handle = 0;
    r->pCpuMemory = 0;
    r->pCpuGpuMemory = CPU_GPU_MEM;
    CHECK(call(shim_sceVideodecCreateDecoder, CFG, RSRC, CTRL, 0) == ORBIS_VIDEODEC_ERROR_CPU_MEMORY_POINTER);
    r->pCpuMemory = CPU_MEM;
    r->cpuGpuMemorySize -= 1;
    CHECK(call(shim_sceVideodecCreateDecoder, CFG, RSRC, CTRL, 0) == ORBIS_VIDEODEC_ERROR_CPU_GPU_MEMORY_SIZE);
    c->thisSize = 0x10;
    CHECK(call(shim_sceVideodecQueryResourceInfo, CFG, RSRC, 0, 0) == 0);
    r->pCpuMemory = CPU_MEM;
    r->pCpuGpuMemory = CPU_GPU_MEM;
    CHECK(call(shim_sceVideodecCreateDecoder, CFG, RSRC, CTRL, 0) == ORBIS_VIDEODEC_ERROR_STRUCT_SIZE);
    CHECK(c->handle == 0);

    // Decode argument checks with a live decoder.
    create();
    OrbisVideodecInputData *in = g(INPUT);
    *in = (OrbisVideodecInputData){sizeof(*in), AU, 100, 0, 0, 0};
    put_frame_buffer(FRAMES_BASE, FRAME_BYTES - 1);
    CHECK(call(shim_sceVideodecDecode, CTRL, INPUT, FBUF, PIC) == ORBIS_VIDEODEC_ERROR_FRAME_BUFFER_SIZE);
    put_frame_buffer(FRAMES_BASE + 0x40, FRAME_STRIDE);
    CHECK(call(shim_sceVideodecDecode, CTRL, INPUT, FBUF, PIC) == ORBIS_VIDEODEC_ERROR_FRAME_BUFFER_ALIGNMENT);
    put_frame_buffer(0, FRAME_STRIDE);
    CHECK(call(shim_sceVideodecDecode, CTRL, INPUT, FBUF, PIC) == ORBIS_VIDEODEC_ERROR_FRAME_BUFFER_POINTER);
    put_frame_buffer(MEM_SIZE - 0x100, FRAME_STRIDE);
    CHECK(call(shim_sceVideodecDecode, CTRL, INPUT, FBUF, PIC) == ORBIS_VIDEODEC_ERROR_FRAME_BUFFER_POINTER);
    put_frame_buffer(FRAMES_BASE, FRAME_STRIDE);
    *in = (OrbisVideodecInputData){sizeof(*in), 0, 100, 0, 0, 0};
    CHECK(call(shim_sceVideodecDecode, CTRL, INPUT, FBUF, PIC) == ORBIS_VIDEODEC_ERROR_AU_POINTER);
    *in = (OrbisVideodecInputData){sizeof(*in), AU, 0, 0, 0, 0};
    CHECK(call(shim_sceVideodecDecode, CTRL, INPUT, FBUF, PIC) == ORBIS_VIDEODEC_ERROR_AU_SIZE);
    *in = (OrbisVideodecInputData){sizeof(*in), MEM_SIZE - 16, 100, 0, 0, 0};
    CHECK(call(shim_sceVideodecDecode, CTRL, INPUT, FBUF, PIC) == ORBIS_VIDEODEC_ERROR_AU_POINTER);
    *in = (OrbisVideodecInputData){0x28, AU, 100, 0, 0, 0};
    CHECK(call(shim_sceVideodecDecode, CTRL, INPUT, FBUF, PIC) == ORBIS_VIDEODEC_ERROR_STRUCT_SIZE);
    ((OrbisVideodecPictureInfo *)g(PIC))->thisSize = 0x68;
    *in = (OrbisVideodecInputData){sizeof(*in), AU, 100, 0, 0, 0};
    CHECK(call(shim_sceVideodecDecode, CTRL, INPUT, FBUF, PIC) == ORBIS_VIDEODEC_ERROR_STRUCT_SIZE);
    uint64_t saved = c->handle;
    c->handle = saved + 1;
    CHECK(call(shim_sceVideodecFlush, CTRL, FBUF, PIC, 0) == ORBIS_VIDEODEC_ERROR_HANDLE);
    c->handle = 0x12345678;
    CHECK(call(shim_sceVideodecReset, CTRL, 0, 0, 0) == ORBIS_VIDEODEC_ERROR_HANDLE);
    c->handle = saved;
    // A frame with no picture yet leaves isValid 0.
    put_frame_buffer(FRAMES_BASE, FRAME_STRIDE);
    CHECK(call(shim_sceVideodecFlush, CTRL, FBUF, PIC, 0) == 0);
    CHECK(((OrbisVideodecPictureInfo *)g(PIC))->isValid == 0);
    CHECK(call(shim_sceVideodecDeleteDecoder, CTRL, 0, 0, 0) == 0);
    printf("negative cases: PASS\n");
}

static void fatal_mode(const char *mode) {
    unit_count = 0;
    sps_size = pps_size = 0;
    encode(true);
    create();
    if (strcmp(mode, "fatal-multi") == 0) {
        // Two complete pictures in one access unit.
        size_t total = units[0].size + units[1].size;
        uint8_t *both = malloc(total);
        memcpy(both, units[0].data, units[0].size);
        memcpy(both + units[0].size, units[1].data, units[1].size);
        memcpy(g(AU), both, total);
        OrbisVideodecInputData in = {sizeof(in), AU, total, 0, 0, 0};
        memcpy(g(INPUT), &in, sizeof(in));
        put_frame_buffer(FRAMES_BASE, FRAME_STRIDE);
        call(shim_sceVideodecDecode, CTRL, INPUT, FBUF, PIC);
    } else if (strcmp(mode, "fatal-avcc") == 0) {
        uint8_t *au = g(AU);
        size_t n = units[0].size;
        memcpy(au + 4, units[0].data + 6, n - 6);  // drop the AUD and its start code
        au[0] = 0; au[1] = 0; au[2] = 0x10; au[3] = 0x00;  // length prefix instead of a start code
        OrbisVideodecInputData in = {sizeof(in), AU, n - 2, 0, 0, 0};
        memcpy(g(INPUT), &in, sizeof(in));
        put_frame_buffer(FRAMES_BASE, FRAME_STRIDE);
        call(shim_sceVideodecDecode, CTRL, INPUT, FBUF, PIC);
    } else if (strcmp(mode, "fatal-nonidr") == 0) {
        CHECK(decode_unit(0, FRAMES_BASE, FRAME_STRIDE) == 0);
        CHECK(call(shim_sceVideodecReset, CTRL, 0, 0, 0) == 0);
        decode_unit(1, FRAMES_BASE, FRAME_STRIDE);
    }
    printf("fatal mode %s returned without aborting\n", mode);
    exit(3);
}

// Picture order count against hand-computed H.264 8.2.1 values.
static void poc_cases(void) {
    H264Sps sps = {0};
    sps.valid = true;
    sps.poc_type = 0;
    sps.log2_max_poc_lsb = 4;  // MaxPicOrderCntLsb 16
    H264PocState state = {0};
    struct { bool idr; uint8_t ref; uint32_t lsb; int64_t expect; } t0[] = {
        {true, 1, 0, 0}, {false, 1, 8, 8}, {false, 0, 4, 4}, {false, 1, 14, 14},
        {false, 1, 2, 18},   // lsb wrapped: msb += 16
        {false, 0, 15, 15},  // non-reference picture just before the wrap point
        {false, 1, 10, 26}, {true, 1, 6, 6},
    };
    for (size_t i = 0; i < sizeof(t0) / sizeof(t0[0]); i++) {
        H264SliceHeader sh = {0};
        sh.idr = t0[i].idr; sh.ref_idc = t0[i].ref; sh.poc_lsb = t0[i].lsb;
        int64_t poc = -1;
        CHECK(h264_compute_poc(&state, &sps, &sh, &poc) == NULL);
        if (poc != t0[i].expect) {
            fprintf(stderr, "POC type 0 case %zu: got %lld expected %lld\n", i, (long long)poc, (long long)t0[i].expect);
            exit(1);
        }
    }
    sps.poc_type = 2;
    sps.log2_max_frame_num = 4;  // MaxFrameNum 16
    memset(&state, 0, sizeof(state));
    struct { bool idr; uint8_t ref; uint32_t frame_num; int64_t expect; } t2[] = {
        {true, 1, 0, 0}, {false, 1, 1, 2}, {false, 0, 2, 3}, {false, 1, 2, 4}, {false, 1, 15, 30},
        {false, 1, 0, 32},  // frame_num wrapped: FrameNumOffset += 16
        {false, 0, 1, 33},
    };
    for (size_t i = 0; i < sizeof(t2) / sizeof(t2[0]); i++) {
        H264SliceHeader sh = {0};
        sh.idr = t2[i].idr; sh.ref_idc = t2[i].ref; sh.frame_num = t2[i].frame_num;
        int64_t poc = -1;
        CHECK(h264_compute_poc(&state, &sps, &sh, &poc) == NULL);
        if (poc != t2[i].expect) {
            fprintf(stderr, "POC type 2 case %zu: got %lld expected %lld\n", i, (long long)poc, (long long)t2[i].expect);
            exit(1);
        }
    }
    sps.poc_type = 1;
    H264SliceHeader sh = {0};
    int64_t poc;
    CHECK(h264_compute_poc(&state, &sps, &sh, &poc) != NULL);
    printf("POC cases: PASS\n");
}

int main(int argc, char **argv) {
    CHECK(argc == 2);
    ctx.mem_size = MEM_SIZE;
    ctx.mem_base = calloc(1, ctx.mem_size);
    CHECK(ctx.mem_base);
    make_frames();
    if (strncmp(argv[1], "fatal-", 6) == 0) {
        fatal_mode(argv[1]);
    }
    CHECK(strcmp(argv[1], "run") == 0);
    poc_cases();
    negative_cases();
    run_stream(true);
    run_stream(false);
    printf("PASS videodec fixture\n");
    return 0;
}
