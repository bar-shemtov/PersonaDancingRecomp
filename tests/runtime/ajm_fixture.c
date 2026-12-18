// Synthetic check of the libSceAjm ATRAC9 shims (ps4_ajm.c).
// Build and run: tests/runtime/ajm_test.py
//
// No game data: the ATRAC9 stream is generated here from a fixed-seed PRNG.
// Candidate frames are kept only when libatrac9 decodes them and they fit in
// the superframe, so the stream is valid for the decoder. Random candidates are
// mostly invalid input, and libatrac9 946e05a reads and writes out of bounds on
// some of it (band extension: unpack.c ReadExtensionParams indexes BexGroupInfo
// and band_extension.c FillHighFrequencies writes past the spectrum; fine
// precision: quantization.c DequantizeQuantUnit), which corrupted memory
// silently or crashed depending on the memory layout. So each candidate is
// decoded first in a forked child, with libatrac9 built with AddressSanitizer
// (ajm_test.py): a candidate is kept only when that decode is memory-clean. The expected PCM is
// a plain frame-by-frame libatrac9 decode with explicit superframe padding
// skips; the shims are driven through guest-addressed batches the way the
// game's CRI code builds them (sceAjmBatchJobControlBufferRa,
// sceAjmBatchJobRunSplitBufferRa, sceAjmBatchStartBuffer, sceAjmBatchWait).
#include "recomp_runtime.h"
#include "ps4_ajm.h"
#include "libatrac9.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

recomp_fn_t **g_dispatch_l1[DISPATCH_LEVEL_SIZE];
_Thread_local GuestContext *g_current_ctx;

enum {
    MEM_SIZE = 1 << 22,
    STACK_TOP = 0x3F0000,
    FRAME_BYTES = 256,
    FRAMES_PER_SUPERFRAME = 4,
    SUPERFRAME_BYTES = FRAME_BYTES * FRAMES_PER_SUPERFRAME,
    SUPERFRAMES = 3,
    CHANNELS = 2,
    FRAME_SAMPLES = 256,
    FRAME_PCM_BYTES = FRAME_SAMPLES * CHANNELS * 2,
};

// Guest layout.
enum {
    G_BATCH = 0x10000,
    G_STREAM = 0x20000,
    G_PCM = 0x40000,
    G_SIDEBAND_IN = 0x80000,
    G_SIDEBAND_OUT = 0x80100,
    G_BUFS_IN = 0x80200,
    G_BUFS_OUT = 0x80300,
    G_U32 = 0x80400,
};

static uint8_t *g_mem;
static GuestContext g_ctx;
static int g_failures;

#define EXPECT(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); g_failures++; } } while (0)

static uint8_t g_config[4];
static uint8_t g_stream[SUPERFRAME_BYTES * SUPERFRAMES];
static int16_t g_reference[SUPERFRAMES * FRAMES_PER_SUPERFRAME * FRAME_SAMPLES * CHANNELS];
static size_t g_frame_offset[SUPERFRAMES * FRAMES_PER_SUPERFRAME + 1];

static uint64_t g_rng = 0x5eed1234abcdULL;
static uint8_t rnd8(void) {
    g_rng = g_rng * 6364136223846793005ULL + 1442695040888963407ULL;
    return (uint8_t)(g_rng >> 33);
}

// Decodes frames [0, count) of g_stream with a fresh decoder. Returns 0 when
// every frame decodes and stays inside its superframe; fills offsets and PCM.
static int reference_decode(int count, int16_t *pcm, size_t *offsets) {
    void *h = Atrac9GetHandle();
    if (Atrac9InitDecoder(h, g_config) != 0) { Atrac9ReleaseHandle(h); return -1; }
    size_t off = 0;
    for (int f = 0; f < count; f++) {
        size_t superframe_end = (size_t)(f / FRAMES_PER_SUPERFRAME + 1) * SUPERFRAME_BYTES;
        int used = 0;
        int16_t frame[FRAME_SAMPLES * CHANNELS];
        if (Atrac9Decode(h, g_stream + off, (int)(superframe_end - off), frame, &used, 0) != 0 ||
            used <= 0 || off + (size_t)used > superframe_end) {
            Atrac9ReleaseHandle(h);
            return -1;
        }
        if (offsets) offsets[f] = off;
        if (pcm) memcpy(pcm + (size_t)f * FRAME_SAMPLES * CHANNELS, frame, sizeof(frame));
        off += (size_t)used;
        if ((f + 1) % FRAMES_PER_SUPERFRAME == 0) off = superframe_end;
    }
    if (offsets) offsets[count] = off;
    Atrac9ReleaseHandle(h);
    return 0;
}

// Decodes frames [0, count) like reference_decode, in a forked child whose output is discarded:
// a decoder memory error (an AddressSanitizer report) ends only the child. Returns 1 when the
// child decoded every frame and frame count - 1 ends at or before limit (0: no limit).
static int candidate_decodes_cleanly(int count, size_t limit) {
    fflush(stdout);
    pid_t child = fork();
    if (child < 0) { printf("FAIL fork\n"); exit(1); }
    if (child == 0) {
        int null = open("/dev/null", O_WRONLY);
        if (null >= 0) { dup2(null, 1); dup2(null, 2); }
        size_t check[SUPERFRAMES * FRAMES_PER_SUPERFRAME + 1];
        _exit(reference_decode(count, NULL, check) == 0 && (!limit || check[count] <= limit) ? 0 : 1);
    }
    int status = 0;
    if (waitpid(child, &status, 0) != child) { printf("FAIL waitpid\n"); exit(1); }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static void build_stream(void) {
    // 0xFE | sample rate index 7 (48 kHz), channel config 1 (stereo) | frame bytes - 1 (11 bits),
    // superframe index 2 (4 frames).
    const uint32_t bits = ((uint32_t)(FRAME_BYTES - 1) << 5) | (2u << 3);
    g_config[0] = 0xFE;
    g_config[1] = (uint8_t)((7 << 4) | (1 << 1));
    g_config[2] = (uint8_t)(bits >> 8);
    g_config[3] = (uint8_t)bits;
    memset(g_stream, 0xA5, sizeof(g_stream));  // superframe padding pattern
    size_t offsets[SUPERFRAMES * FRAMES_PER_SUPERFRAME + 1];
    for (int f = 0; f < SUPERFRAMES * FRAMES_PER_SUPERFRAME; f++) {
        if (reference_decode(f, NULL, offsets) != 0) { printf("FAIL stream prefix\n"); exit(1); }
        size_t start = offsets[f];
        size_t end = (size_t)(f / FRAMES_PER_SUPERFRAME + 1) * SUPERFRAME_BYTES;
        int found = 0;
        for (int attempt = 0; attempt < 200000 && !found; attempt++) {
            // Keep the candidate short enough that the remaining frames still fit.
            size_t span = (end - start) / (size_t)(FRAMES_PER_SUPERFRAME - f % FRAMES_PER_SUPERFRAME);
            for (size_t i = start; i < end; i++) g_stream[i] = i < start + span ? rnd8() : 0xA5;
            const int last_in_superframe = f % FRAMES_PER_SUPERFRAME == FRAMES_PER_SUPERFRAME - 1;
            if (candidate_decodes_cleanly(f + 1, last_in_superframe ? 0 : start + span)) found = 1;
        }
        if (!found) { printf("FAIL could not synthesize frame %d\n", f); exit(1); }
    }
    if (reference_decode(SUPERFRAMES * FRAMES_PER_SUPERFRAME, g_reference, g_frame_offset) != 0) {
        printf("FAIL reference decode\n");
        exit(1);
    }
}

// Calls a shim with SysV integer arguments; args beyond six go on the guest stack.
static uint64_t call_shim(void (*fn)(GuestContext *), int nargs, const uint64_t *args) {
    GuestContext *ctx = &g_ctx;
    uint64_t sp = STACK_TOP - 0x100;
    memset(g_mem + sp, 0, 0x100);
    for (int i = 6; i < nargs; i++) MEM_U64(sp + 8 + (uint64_t)(i - 6) * 8) = args[i];
    uint64_t *regs[6] = {&ctx->rdi, &ctx->rsi, &ctx->rdx, &ctx->rcx, &ctx->r8, &ctx->r9};
    for (int i = 0; i < 6; i++) *regs[i] = i < nargs ? args[i] : 0;
    ctx->rsp = sp;
    fn(ctx);
    if (ctx->rsp != sp + 8) { printf("FAIL shim did not return like RET\n"); exit(1); }
    return ctx->rax;
}

#define CALL(fn, ...) call_shim(fn, (int)(sizeof((uint64_t[]){__VA_ARGS__}) / sizeof(uint64_t)), (uint64_t[]){__VA_ARGS__})

static uint32_t g_context, g_instance;

static void run_batch(uint64_t batch_end, uint32_t expect_rc) {
    GuestContext *ctx = &g_ctx;
    uint64_t rc = CALL(shim_sceAjmBatchStartBuffer, g_context, G_BATCH, batch_end - G_BATCH, 0x5a, 0, G_U32);
    EXPECT((uint32_t)rc == expect_rc, "start rc 0x%llx", (unsigned long long)rc);
    if (rc != 0) return;
    rc = CALL(shim_sceAjmBatchWait, g_context, MEM_U32(G_U32), 0xFFFFFFFFu, 0);
    EXPECT(rc == 0, "wait rc 0x%llx", (unsigned long long)rc);
}

static void initialize_instance(void) {
    GuestContext *ctx = &g_ctx;
    memset(g_mem + G_SIDEBAND_IN, 0, 8);
    memcpy(g_mem + G_SIDEBAND_IN, g_config, 4);
    memset(g_mem + G_SIDEBAND_OUT, 0xEE, 0x40);
    uint64_t end = CALL(shim_sceAjmBatchJobControlBufferRa, G_BATCH, g_instance, 0x4001, G_SIDEBAND_IN, 8,
                        G_SIDEBAND_OUT, 8, 0x1234);
    run_batch(end, 0);
    EXPECT(MEM_U32(G_SIDEBAND_OUT) == 0 && MEM_U32(G_SIDEBAND_OUT + 4) == 0, "initialize result 0x%x",
           MEM_U32(G_SIDEBAND_OUT));
}

typedef struct {
    int32_t result, internal;
    int32_t consumed, written;
    uint64_t total;
    uint32_t frames;
} RunResult;

// One RunSplit job like the game's CRI decoder: flags 0x800000001001 (multiple frames,
// Stream sideband), sideband out = Result + Stream + MFrame.
static RunResult run_split(uint64_t flags, const uint64_t *in, int nin, const uint64_t *out, int nout) {
    GuestContext *ctx = &g_ctx;
    for (int i = 0; i < nin; i++) { MEM_U64(G_BUFS_IN + i * 16) = in[2 * i]; MEM_U64(G_BUFS_IN + i * 16 + 8) = in[2 * i + 1]; }
    for (int i = 0; i < nout; i++) { MEM_U64(G_BUFS_OUT + i * 16) = out[2 * i]; MEM_U64(G_BUFS_OUT + i * 16 + 8) = out[2 * i + 1]; }
    memset(g_mem + G_SIDEBAND_OUT, 0xEE, 0x40);
    uint64_t end = CALL(shim_sceAjmBatchJobRunSplitBufferRa, G_BATCH, g_instance, flags, G_BUFS_IN, (uint64_t)nin,
                        G_BUFS_OUT, (uint64_t)nout, G_SIDEBAND_OUT, 0x20, 0x5678);
    run_batch(end, 0);
    RunResult r;
    memcpy(&r.result, g_mem + G_SIDEBAND_OUT, 4);
    memcpy(&r.internal, g_mem + G_SIDEBAND_OUT + 4, 4);
    memcpy(&r.consumed, g_mem + G_SIDEBAND_OUT + 8, 4);
    memcpy(&r.written, g_mem + G_SIDEBAND_OUT + 12, 4);
    memcpy(&r.total, g_mem + G_SIDEBAND_OUT + 16, 8);
    memcpy(&r.frames, g_mem + G_SIDEBAND_OUT + 24, 4);
    return r;
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_ctx.mem_base = g_mem;
    g_ctx.mem_size = MEM_SIZE;
    GuestContext *ctx = &g_ctx;
    build_stream();
    memcpy(g_mem + G_STREAM, g_stream, sizeof(g_stream));
    printf("synthetic stream: %d superframes, frame ends", SUPERFRAMES);
    for (int f = 1; f <= SUPERFRAMES * FRAMES_PER_SUPERFRAME; f++) printf(" %zu", g_frame_offset[f]);
    printf("\n");

    EXPECT(CALL(shim_sceAjmInitialize, 0, G_U32) == 0, "initialize");
    g_context = MEM_U32(G_U32);
    EXPECT(CALL(shim_sceAjmModuleRegister, g_context, AJM_CODEC_AT9_DEC, 0) == 0, "register");
    EXPECT((uint32_t)CALL(shim_sceAjmInstanceCreate, g_context, AJM_CODEC_AT9_DEC, 0, G_U32) ==
               ORBIS_AJM_ERROR_WRONG_REVISION_FLAG, "revision 0 must be rejected");
    EXPECT(CALL(shim_sceAjmInstanceCreate, g_context, AJM_CODEC_AT9_DEC, 1, G_U32) == 0, "create");
    g_instance = MEM_U32(G_U32);
    EXPECT((g_instance >> 14) == AJM_CODEC_AT9_DEC, "instance id codec bits 0x%x", g_instance);

    // Decoding before initialization reports NOT_INITIALIZED.
    {
        uint64_t in[] = {G_STREAM, SUPERFRAME_BYTES};
        uint64_t out[] = {G_PCM, FRAME_PCM_BYTES * 4};
        RunResult r = run_split(0x800000001001ULL, in, 1, out, 1);
        EXPECT(r.result == ORBIS_AJM_RESULT_NOT_INITIALIZED && r.consumed == 0 && r.written == 0 && r.frames == 0,
               "uninitialized: result 0x%x consumed %d written %d frames %u", r.result, r.consumed, r.written, r.frames);
    }

    initialize_instance();

    // Whole stream split over two input chunks (ring-buffer wrap inside superframe 1) and
    // two output chunks (split inside a frame). All 12 frames must decode.
    {
        const uint64_t split_in = SUPERFRAME_BYTES + 100;
        uint64_t in[] = {G_STREAM, split_in, G_STREAM + split_in, sizeof(g_stream) - split_in};
        const uint64_t total_pcm = (uint64_t)SUPERFRAMES * FRAMES_PER_SUPERFRAME * FRAME_PCM_BYTES;
        const uint64_t split_out = FRAME_PCM_BYTES * 5 + 64;
        uint64_t out[] = {G_PCM, split_out, G_PCM + 0x20000, total_pcm - split_out};
        memset(g_mem + G_PCM, 0, 0x40000);
        RunResult r = run_split(0x800000001001ULL, in, 2, out, 2);
        EXPECT(r.frames == SUPERFRAMES * FRAMES_PER_SUPERFRAME, "frames %u", r.frames);
        EXPECT(r.consumed == (int32_t)sizeof(g_stream), "consumed %d", r.consumed);
        EXPECT(r.written == (int32_t)total_pcm, "written %d", r.written);
        EXPECT(r.total == (uint64_t)SUPERFRAMES * FRAMES_PER_SUPERFRAME * FRAME_SAMPLES, "total %llu",
               (unsigned long long)r.total);
        // Multi-frame decode stops when input and output are both used up; like shadPS4,
        // the stop reasons are reported (PARTIAL_INPUT | NOT_ENOUGH_ROOM).
        EXPECT(r.result == (ORBIS_AJM_RESULT_PARTIAL_INPUT | ORBIS_AJM_RESULT_NOT_ENOUGH_ROOM), "result 0x%x", r.result);
        uint8_t *got = malloc(total_pcm);
        memcpy(got, g_mem + G_PCM, split_out);
        memcpy(got + split_out, g_mem + G_PCM + 0x20000, total_pcm - split_out);
        EXPECT(memcmp(got, g_reference, total_pcm) == 0, "PCM differs from the reference decode");
        free(got);
    }

    // Reset + single frame per job: consumed is exactly that frame's bytes, then the
    // fourth frame also skips the superframe padding.
    {
        GuestContext *c = &g_ctx;
        uint64_t end = CALL(shim_sceAjmBatchJobControlBufferRa, G_BATCH, g_instance, 0x2001, 0, 0, G_SIDEBAND_OUT, 8, 0);
        run_batch(end, 0);
        (void)c;
        size_t pos = 0;
        for (int f = 0; f < FRAMES_PER_SUPERFRAME; f++) {
            uint64_t in[] = {G_STREAM + pos, sizeof(g_stream) - pos};
            uint64_t out[] = {G_PCM, FRAME_PCM_BYTES};
            RunResult r = run_split(0x800000000001ULL, in, 1, out, 1);
            size_t expect_end = f == FRAMES_PER_SUPERFRAME - 1 ? SUPERFRAME_BYTES : g_frame_offset[f + 1];
            EXPECT(r.result == 0 && r.consumed == (int32_t)(expect_end - pos) && r.written == FRAME_PCM_BYTES,
                   "single frame %d: result 0x%x consumed %d (want %zu) written %d", f, r.result, r.consumed,
                   expect_end - pos, r.written);
            EXPECT(memcmp(g_mem + G_PCM, g_reference + (size_t)f * FRAME_SAMPLES * CHANNELS, FRAME_PCM_BYTES) == 0,
                   "single frame %d PCM", f);
            pos = expect_end;
        }
    }

    // Output smaller than one frame: NOT_ENOUGH_ROOM, nothing consumed.
    {
        uint64_t in[] = {G_STREAM + SUPERFRAME_BYTES, SUPERFRAME_BYTES};
        uint64_t out[] = {G_PCM, FRAME_PCM_BYTES - 4};
        RunResult r = run_split(0x800000001001ULL, in, 1, out, 1);
        EXPECT(r.result == ORBIS_AJM_RESULT_NOT_ENOUGH_ROOM && r.consumed == 0 && r.written == 0 && r.frames == 0,
               "small output: result 0x%x consumed %d written %d", r.result, r.consumed, r.written);
    }

    // Input shorter than the rest of the superframe: PARTIAL_INPUT before decoding.
    {
        uint64_t in[] = {G_STREAM + SUPERFRAME_BYTES, 100};
        uint64_t out[] = {G_PCM, FRAME_PCM_BYTES * 4};
        RunResult r = run_split(0x800000001001ULL, in, 1, out, 1);
        EXPECT(r.result == ORBIS_AJM_RESULT_PARTIAL_INPUT && r.consumed == 0 && r.frames == 0,
               "short input: result 0x%x consumed %d", r.result, r.consumed);
    }

    // Malformed batch (unknown chunk inside a job) is rejected at submission.
    {
        uint64_t end = CALL(shim_sceAjmBatchJobControlBufferRa, G_BATCH, g_instance, 0x4001, G_SIDEBAND_IN, 8,
                            G_SIDEBAND_OUT, 8, 0);
        MEM_U32(G_BATCH) = (MEM_U32(G_BATCH) & ~0x3Fu) | 9u;  // job chunk ident 9 is not a job
        run_batch(end, ORBIS_AJM_ERROR_MALFORMED_BATCH);
    }

    EXPECT(CALL(shim_sceAjmInstanceDestroy, g_context, g_instance) == 0, "destroy");
    if (g_failures) {
        printf("%d failure(s)\n", g_failures);
        return 1;
    }
    printf("PASS ajm fixture\n");
    return 0;
}
