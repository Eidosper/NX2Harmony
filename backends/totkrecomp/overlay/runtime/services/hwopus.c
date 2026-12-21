// hwopus for OHOS: the Switch's Opus decoder service (nn::codec::HardwareOpusDecoder), backed by the bundled
// libopus (backends/prebuilt-ohos/native-opus, no FFmpeg). Keeps the work-buffer sizing TOTK's sound heap depends
// on and decodes the game's packets: a big-endian header {u32 size; u32 final_range} then size bytes of Opus, output
// 16-bit interleaved PCM at the decoder's rate (48 kHz, or averaged down for 24/16/12/8 kHz).
#include <opus.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../hle.h"
#include "../ipc.h"

#define R_CODEC_INVALID_ARGUMENT (111 | 32 << 9)
#define MAX_FRAME_48K 5760

static uint32_t celt_size(uint32_t ch) { return (0x2030 + 120 * 4) * ch + 21 * 16 + 0x50; }
static uint32_t work_buffer_size(uint32_t ch, int large_frame) {
    if (ch < 1 || ch > 255) return 0;
    uint32_t decoder = (0x4c + 0x2160 + celt_size(ch < 2 ? ch : 2) + 15) & ~15u;
    return decoder * ((ch + 1) / 2) + 0x600 + (large_frame ? MAX_FRAME_48K : 1920) * ch * 4;
}

typedef struct { OpusDecoder *dec; int rate, channels, step; int errors; } OpusDec;

static void opus_close(Service *s) {
    OpusDec *d = s->state;
    if (d) {
        if (d->dec) opus_decoder_destroy(d->dec);
        free(d);
    }
    s->state = NULL;
}

static OpusDec *opus_open(uint32_t rate, uint32_t channels) {
    if (channels < 1 || channels > 2 || !rate || 48000 % rate) {
        LOG("[hwopus] decoder %u Hz x%u: not supported\n", rate, channels);
        return NULL;
    }
    OpusDec *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->rate = (int)rate, d->channels = (int)channels, d->step = 48000 / (int)rate;
    int err = 0;
    d->dec = opus_decoder_create(48000, d->channels, &err);
    if (!d->dec || err != OPUS_OK) {
        LOG("[hwopus] libopus decoder create failed for %u Hz x%u: %d\n", rate, channels, err);
        if (d->dec) opus_decoder_destroy(d->dec);
        free(d);
        return NULL;
    }
    static int n;
    if (n++ < 8) LOG("[hwopus] decoder %u Hz x%u (libopus %s)\n", rate, channels, opus_get_version_string());
    return d;
}

static int opus_packet_samples(const uint8_t *p, uint32_t size) {
    if (!size) return 0;
    static const int dur[32] = {480, 960, 1920, 2880, 480, 960, 1920, 2880, 480, 960, 1920, 2880,
                                480, 960, 480, 960,
                                120, 240, 480, 960, 120, 240, 480, 960, 120, 240, 480, 960, 120, 240, 480, 960};
    int code = p[0] & 3, frames = code == 0 ? 1 : code < 3 ? 2 : size > 1 ? p[1] & 0x3F : 0;
    int n = dur[p[0] >> 3] * frames;
    return n <= MAX_FRAME_48K ? n : 0;
}

static inline uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static uint32_t hwopus_decode(OpusDec *d, const uint8_t *in, uint64_t in_size, int16_t *out, uint64_t out_size,
                              uint32_t *consumed, uint32_t *samples) {
    *consumed = *samples = 0;
    if (in_size < 8 || 8 + (uint64_t)be32(in) > in_size) return R_CODEC_INVALID_ARGUMENT;
    uint32_t size = be32(in);
    *consumed = 8 + size;
    if (!d->dec) {  // (no decoder: silence of the packet's length)
        uint64_t n = (uint64_t)opus_packet_samples(in + 8, size) / d->step;
        if (n * d->channels * 2 > out_size) n = out_size / 2 / d->channels;
        memset(out, 0, n * d->channels * 2);
        *samples = (uint32_t)n;
        return 0;
    }
    static int16_t pcm48[MAX_FRAME_48K * 2];
    int n48 = opus_decode(d->dec, in + 8, (opus_int32)size, pcm48, MAX_FRAME_48K, 0);
    if (n48 < 0) {
        if (d->errors++ < 8) LOG("[hwopus] packet of %u bytes not decoded (%d)\n", size, n48);
        return 0;
    }
    int ch = d->channels, step = d->step;
    int n = n48 / step;
    if ((uint64_t)n * ch * 2 > out_size) n = (int)(out_size / 2 / ch);
    if (step == 1) {
        memcpy(out, pcm48, (size_t)n * ch * 2);
    } else {
        for (int i = 0; i < n; i++)
            for (int c = 0; c < ch; c++) {
                int sum = 0;
                for (int k = 0; k < step; k++) sum += pcm48[(i * step + k) * ch + c];
                out[i * ch + c] = (int16_t)(sum / step);
            }
    }
    *samples = (uint32_t)n;
    static int log_opus = -1, decoded;
    if (log_opus < 0) log_opus = getenv("LARECOMP_LOG_OPUS") != NULL;
    if (log_opus && decoded++ % 200 == 0) {
        int peak = 0;
        for (int i = 0; i < n * ch; i++) peak = abs(out[i]) > peak ? abs(out[i]) : peak;
        LOG("[hwopus] packet %d: %u bytes -> %d samples x%d at %d Hz, peak %d\n", decoded, size, n, ch, d->rate, peak);
    }
    return 0;
}

// IHardwareOpusDecoder
static void opus_decoder(Service *s, IpcReq *req, IpcResp *resp) {
    OpusDec *d = s->state;
    switch (req->cmd) {
    case 0: case 4: case 6: case 8: {
        if ((req->cmd == 6 || req->cmd == 8) && IN(uint8_t, 0) && d->dec) opus_decoder_ctl(d->dec, OPUS_RESET_STATE);
        IpcBuf *in = in_buf(req, 0), *out = out_buf(req, 0);
        uint32_t consumed = 0, samples = 0;
        resp->result = in && out ? hwopus_decode(d, (const uint8_t *)(uintptr_t)in->addr, in->size,
                                                 (int16_t *)(uintptr_t)out->addr, out->size, &consumed, &samples)
                                 : R_CODEC_INVALID_ARGUMENT;
        OUT(uint32_t, 0) = consumed;
        OUT(uint32_t, 4) = samples;
        OUT(uint64_t, 8) = 0;
        resp_size(resp, req->cmd == 0 ? 8 : 16);
        break;
    }
    case 1: break;  // SetContext
    default:
        resp->result = R_CODEC_INVALID_ARGUMENT;
    }
}

static void return_decoder(IpcResp *resp, uint32_t rate, uint32_t channels) {
    OpusDec *d = opus_open(rate, channels);
    if (!d) { resp->result = R_CODEC_INVALID_ARGUMENT; return; }
    Service *svc = service_new("IHardwareOpusDecoder", opus_decoder, d);
    svc->on_close = opus_close;
    ipc_return_object(resp, svc);
}

static uint32_t multistream_size(IpcReq *req, int large_frame) {
    IpcBuf *b = in_buf(req, 0);
    if (!b || b->size < 16) return 0;
    const uint32_t *p = (const uint32_t *)(uintptr_t)b->addr;
    uint32_t streams = p[2], stereo = p[3];
    if (streams < stereo) return 0;
    return work_buffer_size(2, large_frame) * stereo + work_buffer_size(1, large_frame) * (streams - stereo);
}

SERVICE("hwopus", hwopus) {
    (void)s;
    uint32_t rate = IN(uint32_t, 0), channels = IN(uint32_t, 4);
    switch (req->cmd) {
    case 0: case 4: return_decoder(resp, rate, channels); break;
    case 1:
        OUT(uint32_t, 0) = work_buffer_size(channels, 0);
        resp_size(resp, 4);
        break;
    case 5: case 8:
        OUT(uint32_t, 0) = work_buffer_size(channels, IN(uint32_t, 8) & 1);
        resp_size(resp, 4);
        break;
    case 3: case 7: case 9:
        OUT(uint32_t, 0) = multistream_size(req, req->cmd != 3);
        resp_size(resp, 4);
        break;
    default:
        resp->result = R_CODEC_INVALID_ARGUMENT;
    }
}