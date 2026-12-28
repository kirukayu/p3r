/*
 * P3R fork: H.264 movies (nn::movie::Decoder type 1). P3R's CRI movies are
 * 1920 x 1080 H.264 at 29.97 fps, read back as NV12 in CPU mode (the client
 * configures 1920 x 1088). They are decoded by FFmpeg's H.264 decoder
 * (devkitPro's switch-ffmpeg portlib, libavcodec 61) with its nvtegra hwaccel
 * on the Switch's video decoder (NVDEC), or in software when NVDEC cannot
 * start. When no decoder opens at all, every picture is black, one per packet
 * at its time, as before this file: the movie runs for its length and the game
 * goes on.
 *
 * The worker thread (movie_vpx.c) calls o2n_h264_pump for a decoder of this
 * type in place of its own pump. MediaCodec's rules for the pictures:
 *  - a packet may give no picture (H.264 holds frames back to put B-frames in
 *    order) or, rarely, more than one: decoded pictures wait in pend[] and each
 *    packet's output slot takes the oldest one, with that picture's own time;
 *  - at the end of the stream the codec is drained: the pictures it still
 *    holds go out in slots of their own (o2n_mv_take_extra), then the
 *    end-of-stream packet completes with its flag and no picture, as the black
 *    pictures did.
 *
 * A picture reaches the CPU by FFmpeg's transfer, written straight into the
 * output slot. A 1920-byte pitch is not 256-aligned, so FFmpeg takes its CPU
 * path: it deswizzles NVDEC's block-linear surface into the slot (no VIC job,
 * no copy in between).
 *
 * Clocks and sessions: FFmpeg's nvtegra asks the multimedia service mm:u for
 * the NVDEC clock and scales it to the stream. mm:u is hosted by pcv, which has
 * a fixed number of sessions for the whole console, and sys-clk and its
 * overlays take many of them. So the runtime links stand-ins (app/Makefile,
 * --wrap): no mm:u session and no clock request; NVDEC runs at the clock the
 * system gives it. The reports log that clock (a read, nvhost's GET_CLK_RATE).
 *
 * Memory: nvtegra.o allocates surfaces with aligned_alloc / free. The runtime
 * links a copy of libavutil.a (libo2nav.a, app/Makefile) in which those two
 * calls of that object are o2n_av_map_alloc / o2n_av_map_free: blocks of
 * 64 KiB and more come from the GPU arena, as libvpx's do, so the runtime's
 * 64 MiB newlib heap keeps room (a 1080p surface is 3 MiB, a movie keeps
 * several).
 */
#include <switch.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "movie_priv.h"
#include "o2n/arena.h"
#include "o2n/log.h"
#include "o2n/yuv.h"

#include "libavcodec/avcodec.h"
#include "libavutil/hwcontext.h"
#include "libavutil/hwcontext_nvtegra.h"
#include "libavutil/log.h"
#include "libavutil/pixdesc.h"

/* The decoder itself, not avcodec_find_decoder, which would link every codec
   of the build. An FFCodec begins with its AVCodec. */
extern const AVCodec ff_h264_decoder;

/* libavcodec's codec list: allcodecs.o holds every codec of the build (and
   pulls in dav1d and libswresample), and options.o and avcodec.o reach it
   through these five. The runtime has one codec, so it defines all five and
   allcodecs.o is never linked. */
const AVCodec *av_codec_iterate(void **opaque)
{
    uintptr_t i = (uintptr_t)*opaque;
    if (i != 0) {
        return NULL;
    }
    *opaque = (void *)(i + 1);
    return &ff_h264_decoder;
}

const AVCodec *avcodec_find_decoder(enum AVCodecID id)
{
    return id == AV_CODEC_ID_H264 ? &ff_h264_decoder : NULL;
}

const AVCodec *avcodec_find_decoder_by_name(const char *name)
{
    return name && !strcmp(name, "h264") ? &ff_h264_decoder : NULL;
}

const AVCodec *avcodec_find_encoder(enum AVCodecID id)
{
    (void)id;
    return NULL;
}

const AVCodec *avcodec_find_encoder_by_name(const char *name)
{
    (void)name;
    return NULL;
}

#define H264_PEND 8u
#define H264_REPORT 300u
#define H264_SW_THREADS 3
#define H264_LOG_MAX 24
#define BIG_AV_ALLOC (64u << 10)
#define NVDEC_MODULE 0x75u /* nvhost's NVDEC module id, for the clock read */

/* --- nvtegra.o's surface memory (libo2nav.a) --------------------------------- */

void *o2n_av_map_alloc(size_t align, size_t size);
void o2n_av_map_free(void *p);
volatile uint32_t g_o2n_movie_pics; /* (sf548) pictures given to the game, of all films (loadfast.c) */

void *o2n_av_map_alloc(size_t align, size_t size)
{
    if (size >= BIG_AV_ALLOC && align <= (64u << 10)) {
        void *p = o2n_gpu_arena_alloc(align, size);
        if (p) {
            return p;
        }
    }
    return memalign(align, size);
}

void o2n_av_map_free(void *p)
{
    if (p && o2n_gpu_arena_owns(p)) {
        o2n_gpu_arena_free(p);
    } else {
        free(p);
    }
}

/* --- stand-ins for mm:u and FFmpeg's clock scaling (app/Makefile --wrap) ------ */

Result __wrap_mmuInitialize(void);
void __wrap_mmuExit(void);
Result __wrap_mmuRequestInitialize(MmuRequest *request, MmuModuleId module, u32 unk,
                                   bool autoclear);
Result __wrap_mmuRequestFinalize(const MmuRequest *request);
Result __wrap_mmuRequestGet(const MmuRequest *request, u32 *out_freq_hz);
Result __wrap_mmuRequestSetAndWait(const MmuRequest *request, u32 freq_hz, s32 timeout);
int __wrap_av_nvtegra_dfs_init(AVHWDeviceContext *ctx, AVNVTegraChannel *channel, int width,
                               int height, double framerate_hz);
int __wrap_av_nvtegra_dfs_update(AVHWDeviceContext *ctx, AVNVTegraChannel *channel,
                                 int bitstream_len, int decode_cycles);
int __wrap_av_nvtegra_dfs_uninit(AVHWDeviceContext *ctx, AVNVTegraChannel *channel);

Result __wrap_mmuInitialize(void)
{
    return 0;
}

void __wrap_mmuExit(void)
{
}

Result __wrap_mmuRequestInitialize(MmuRequest *request, MmuModuleId module, u32 unk,
                                   bool autoclear)
{
    (void)unk;
    (void)autoclear;
    request->module = module;
    request->id = 0;
    return 0;
}

Result __wrap_mmuRequestFinalize(const MmuRequest *request)
{
    (void)request;
    return 0;
}

Result __wrap_mmuRequestGet(const MmuRequest *request, u32 *out_freq_hz)
{
    (void)request;
    *out_freq_hz = 0;
    return 0;
}

Result __wrap_mmuRequestSetAndWait(const MmuRequest *request, u32 freq_hz, s32 timeout)
{
    (void)request;
    (void)freq_hz;
    (void)timeout;
    return 0;
}

int __wrap_av_nvtegra_dfs_init(AVHWDeviceContext *ctx, AVNVTegraChannel *channel, int width,
                               int height, double framerate_hz)
{
    (void)ctx;
    (void)channel;
    (void)width;
    (void)height;
    (void)framerate_hz;
    return 0;
}

int __wrap_av_nvtegra_dfs_update(AVHWDeviceContext *ctx, AVNVTegraChannel *channel,
                                 int bitstream_len, int decode_cycles)
{
    (void)ctx;
    (void)channel;
    (void)bitstream_len;
    (void)decode_cycles;
    return 0;
}

int __wrap_av_nvtegra_dfs_uninit(AVHWDeviceContext *ctx, AVNVTegraChannel *channel)
{
    (void)ctx;
    (void)channel;
    return 0;
}

/* --- the decoders -------------------------------------------------------------- */

typedef struct {
    AVCodecContext *ctx;
    AVPacket *pkt;
    AVFrame *dst;             /* the transfer's view of an output slot */
    AVFrame *pend[H264_PEND]; /* decoded, not given out yet, oldest first */
    uint32_t npend;
    bool failed;   /* no decoder opened: black pictures */
    bool draining; /* the end-of-stream packet is taken: eos_pk / eos_slot wait */
    bool drained;  /* the codec has given every picture it held */
    O2nMvPacket eos_pk;
    int32_t eos_slot;
    uint64_t packets, pics, dec_ns, dec_max, xfer_ns, xfer_max;
} H264;

static H264 g_h[MV_MAX_DEC];
static AVBufferRef *g_hwdev;
static bool g_hwdev_failed;
static uint32_t g_open; /* decoders with a codec open (worker thread) */
static int g_av_logs;

static uint64_t now_ns(void)
{
    return armTicksToNs(armGetSystemTick());
}

static const char *av_err(int e, char *b, size_t n)
{
    av_strerror(e, b, n);
    return b;
}

/* FFmpeg's messages: errors into the log (the first H264_LOG_MAX), the rest
   dropped (the CPU transfer warns at every picture). */
static void av_log_cb(void *avcl, int level, const char *fmt, va_list vl)
{
    (void)avcl;
    if (level > AV_LOG_ERROR ||
        __atomic_fetch_add(&g_av_logs, 1, __ATOMIC_RELAXED) >= H264_LOG_MAX) {
        return;
    }
    char b[256];
    vsnprintf(b, sizeof(b), fmt, vl);
    size_t n = strlen(b);
    while (n && (b[n - 1] == '\n' || b[n - 1] == '\r')) {
        b[--n] = 0;
    }
    O2N_ERR("movie: FFmpeg: %s", b);
}

static enum AVPixelFormat pick_format(AVCodecContext *ctx, const enum AVPixelFormat *fmts)
{
    (void)ctx;
    for (const enum AVPixelFormat *f = fmts; *f != AV_PIX_FMT_NONE; f++) {
        if (*f == AV_PIX_FMT_NVTEGRA) {
            return *f;
        }
    }
    return fmts[0];
}

/* NVDEC's clock in MHz (0 when unknown): a read, no request. */
static uint32_t nvdec_mhz(void)
{
    if (!g_hwdev) {
        return 0;
    }
    AVHWDeviceContext *dc = (AVHWDeviceContext *)g_hwdev->data;
    AVNVTegraDeviceContext *hc = dc->hwctx;
    uint32_t hz = 0;
    if (!hc->nvdec_version ||
        av_nvtegra_channel_get_clock_rate(&hc->nvdec_channel, NVDEC_MODULE, &hz) < 0) {
        return 0;
    }
    return hz / 1000000;
}

/* The NVDEC device while an H.264 movie is open: NULL when it cannot start
   (software then, and no further try). */
static AVBufferRef *hw_device(void)
{
    if (!g_hwdev && !g_hwdev_failed) {
        int e = av_hwdevice_ctx_create(&g_hwdev, AV_HWDEVICE_TYPE_NVTEGRA, NULL, NULL, 0);
        if (e < 0) {
            char b[96];
            g_hwdev = NULL;
            g_hwdev_failed = true;
            O2N_ERR("movie: NVDEC (FFmpeg's nvtegra device) does not start: %s; H.264 is "
                    "decoded in software, %d threads",
                    av_err(e, b, sizeof(b)), H264_SW_THREADS);
        } else {
            O2N_INFO("movie: NVDEC up (FFmpeg %s, nvtegra), clock %u MHz", av_version_info(),
                     nvdec_mhz());
        }
    }
    return g_hwdev;
}

static void drop_pend(H264 *h)
{
    for (uint32_t i = 0; i < h->npend; i++) {
        av_frame_free(&h->pend[i]);
    }
    h->npend = 0;
}

static void free_codec(H264 *h)
{
    drop_pend(h);
    avcodec_free_context(&h->ctx);
    av_packet_free(&h->pkt);
    av_frame_free(&h->dst);
}

void o2n_h264_close(uint32_t k)
{
    H264 *h = &g_h[k];
    O2nMovieDec *d = &g_o2n_movie.dec[k];
    o2n_spin_lock(&d->lk);
    d->wants_slot = false;
    o2n_spin_unlock(&d->lk);
    bool open = h->ctx != NULL;
    uint64_t pics = h->pics;
    free_codec(h);
    memset(h, 0, sizeof(*h));
    if (!open) {
        return;
    }
    O2N_INFO("movie: decoder %u: H.264 decoder closed after %lu pictures", k,
             (unsigned long)pics);
    if (g_open && --g_open == 0 && g_hwdev) {
        av_buffer_unref(&g_hwdev); /* its channels close; the next movie opens them again */
        O2N_INFO("movie: NVDEC closed (no H.264 movie open)");
    }
}

/* Flush (or Stop): the codec forgets its frames, the pictures not given out
   go, and a drain in progress ends (its slot went with the queues). */
void o2n_h264_flush(uint32_t k)
{
    H264 *h = &g_h[k];
    O2nMovieDec *d = &g_o2n_movie.dec[k];
    o2n_spin_lock(&d->lk);
    d->wants_slot = false;
    o2n_spin_unlock(&d->lk);
    drop_pend(h);
    if (h->ctx) {
        avcodec_flush_buffers(h->ctx);
    }
    h->draining = false;
    h->drained = false;
}

static bool open_codec(O2nMovieDec *d, uint32_t k)
{
    static bool cb_set;
    if (!cb_set) {
        cb_set = true;
        av_log_set_callback(av_log_cb);
    }
    H264 *h = &g_h[k];
    AVBufferRef *dev = hw_device();
    h->ctx = avcodec_alloc_context3(&ff_h264_decoder);
    h->pkt = av_packet_alloc();
    h->dst = av_frame_alloc();
    if (!h->ctx || !h->pkt || !h->dst) {
        O2N_ERR("movie: decoder %u: no memory for FFmpeg's H.264 decoder", k);
        free_codec(h);
        return false;
    }
    if (dev) {
        h->ctx->hw_device_ctx = av_buffer_ref(dev);
        h->ctx->get_format = pick_format;
        h->ctx->thread_count = 1;
    } else {
        h->ctx->thread_count = H264_SW_THREADS;
        h->ctx->thread_type = FF_THREAD_FRAME;
    }
    int e = (dev && !h->ctx->hw_device_ctx) ? AVERROR(ENOMEM)
                                             : avcodec_open2(h->ctx, &ff_h264_decoder, NULL);
    if (e < 0) {
        char b[96];
        O2N_ERR("movie: decoder %u: FFmpeg's H.264 decoder does not open: %s", k,
                av_err(e, b, sizeof(b)));
        free_codec(h);
        return false;
    }
    g_open++;
    O2N_INFO("movie: decoder %u: FFmpeg H.264 decoder open (%s); pictures into %d x %d NV12", k,
             dev ? "NVDEC" : "software", d->w, d->h);
    return true;
}

/* The codec's ready pictures into pend[], while there is room. While
   draining, anything but a picture ends the drain. */
static void receive_all(O2nMovieDec *d, uint32_t k)
{
    H264 *h = &g_h[k];
    while (h->npend < H264_PEND) {
        AVFrame *f = av_frame_alloc();
        if (!f) {
            return;
        }
        int e = avcodec_receive_frame(h->ctx, f);
        if (e >= 0) {
            h->pend[h->npend++] = f;
            continue;
        }
        av_frame_free(&f);
        if (e != AVERROR_EOF && e != AVERROR(EAGAIN) && !(d->once & (1u << 20))) {
            d->once |= 1u << 20;
            char b[96];
            O2N_ERR("movie: decoder %u: H.264 picture error (first case): %s", k,
                    av_err(e, b, sizeof(b)));
        }
        if (e == AVERROR_EOF || h->draining) {
            h->drained = true;
        }
        return;
    }
}

/* One packet into the codec (NULL: drain), then its ready pictures out. */
static void send_data(O2nMovieDec *d, uint32_t k, const O2nMvPacket *pk)
{
    H264 *h = &g_h[k];
    AVPacket *p = NULL;
    if (pk) {
        p = h->pkt;
        p->data = d->in[pk->in] + pk->off;
        p->size = pk->size;
        p->pts = pk->pts;
        p->dts = AV_NOPTS_VALUE;
    }
    uint64_t t0 = now_ns();
    int e = avcodec_send_packet(h->ctx, p);
    if (e == AVERROR(EAGAIN)) {
        receive_all(d, k); /* its pictures were not all taken: take them, send again */
        e = avcodec_send_packet(h->ctx, p);
    }
    if (e < 0 && e != AVERROR_EOF && !(d->once & (1u << 21))) {
        d->once |= 1u << 21;
        char b[96];
        O2N_ERR("movie: decoder %u: H.264 packet error (first case, %d bytes): %s", k,
                pk ? pk->size : 0, av_err(e, b, sizeof(b)));
    }
    receive_all(d, k);
    uint64_t dt = now_ns() - t0;
    h->dec_ns += dt;
    h->dec_max = dt > h->dec_max ? dt : h->dec_max;
}

static void slot_buf_free(void *opaque, uint8_t *data)
{
    (void)opaque;
    (void)data; /* the slot stays the decoder's */
}

/* The oldest decoded picture into slot s as NV12 of w x h, and its time into
   *pts (unchanged when it has none); false when no picture. */
static bool put_picture(O2nMovieDec *d, uint32_t k, int32_t s, int w, int h, int64_t *pts)
{
    H264 *hh = &g_h[k];
    if (!hh->npend) {
        return false;
    }
    AVFrame *f = hh->pend[0];
    memmove(hh->pend, hh->pend + 1, (hh->npend - 1) * sizeof(hh->pend[0]));
    hh->npend--;
    uint32_t need = (uint32_t)o2n_nv12_size(w, h);
    if (d->frm_cap[s] < need) {
        o2n_gpu_arena_free(d->frm[s]);
        d->frm[s] = o2n_gpu_arena_alloc(0x1000, need);
        d->frm_cap[s] = d->frm[s] ? need : 0;
    }
    if (!d->frm[s]) {
        if (!(d->once & (1u << 19))) {
            d->once |= 1u << 19;
            O2N_ERR("movie: decoder %u: no memory for a %d x %d picture (slot %d)", k, w, h, s);
        }
        av_frame_free(&f);
        return false;
    }
    uint64_t t0 = now_ns();
    uint8_t *y = d->frm[s], *uv = d->frm[s] + (size_t)w * (size_t)h;
    int pw = f->width < w ? f->width : w, ph = (f->height < h ? f->height : h) & ~1;
    bool ok = false;
    if (f->format == AV_PIX_FMT_NVTEGRA) {
        AVFrame *t = hh->dst;
        av_frame_unref(t);
        t->format = AV_PIX_FMT_NV12;
        t->width = pw;
        t->height = ph;
        t->buf[0] = av_buffer_create(d->frm[s], need, slot_buf_free, NULL, 0);
        t->data[0] = y;
        t->linesize[0] = w;
        t->data[1] = uv;
        t->linesize[1] = w;
        int e = t->buf[0] ? av_hwframe_transfer_data(t, f, 0) : AVERROR(ENOMEM);
        av_frame_unref(t);
        if (e < 0) {
            if (!(d->once & (1u << 22))) {
                d->once |= 1u << 22;
                char b[96];
                O2N_ERR("movie: decoder %u: an NVDEC picture does not reach the CPU: %s", k,
                        av_err(e, b, sizeof(b)));
            }
        } else {
            ok = true;
        }
    } else if (f->format == AV_PIX_FMT_YUV420P || f->format == AV_PIX_FMT_YUVJ420P) {
        o2n_i420_to_nv12(f->data[0], f->linesize[0], f->data[1], f->linesize[1], f->data[2],
                         f->linesize[2], pw, ph, d->frm[s], w, h);
        ok = true;
    } else if (!(d->once & (1u << 23))) {
        d->once |= 1u << 23;
        O2N_ERR("movie: decoder %u: H.264 picture format %s is not NVDEC's or 8-bit 4:2:0; no "
                "picture",
                k, av_get_pix_fmt_name((enum AVPixelFormat)f->format));
    }
    if (ok) {
        /* Rows and columns past the picture (1080 rows in the client's 1088) are black. */
        if (pw < w) {
            for (int r = 0; r < ph; r++) {
                memset(y + (size_t)r * (size_t)w + pw, 16, (size_t)(w - pw));
            }
            for (int r = 0; r < ph / 2; r++) {
                memset(uv + (size_t)r * (size_t)w + pw, 128, (size_t)(w - pw));
            }
        }
        if (ph < h) {
            memset(y + (size_t)ph * (size_t)w, 16, (size_t)(h - ph) * (size_t)w);
            memset(uv + (size_t)(ph / 2) * (size_t)w, 128, (size_t)(h / 2 - ph / 2) * (size_t)w);
        }
        d->bt709 = f->colorspace == AVCOL_SPC_BT709 ||
                   (f->colorspace == AVCOL_SPC_UNSPECIFIED && h >= 720);
        d->full = f->color_range == AVCOL_RANGE_JPEG;
        if (f->pts != AV_NOPTS_VALUE) {
            *pts = f->pts;
        }
        uint64_t dt = now_ns() - t0;
        hh->xfer_ns += dt;
        hh->xfer_max = dt > hh->xfer_max ? dt : hh->xfer_max;
        hh->pics++;
        g_o2n_movie_pics++; /* (sf548) */
        d->dec_n++;
        if (hh->pics == 1) {
            O2N_INFO("movie: decoder %u: first H.264 picture: %d x %d %s, %s, %s range; into %d x "
                     "%d NV12 in %lu us",
                     k, f->width, f->height, av_get_pix_fmt_name((enum AVPixelFormat)f->format),
                     d->bt709 ? "BT.709" : "BT.601", d->full ? "full" : "video", w, h,
                     (unsigned long)(dt / 1000));
        } else if (hh->pics % H264_REPORT == 0) {
            uint64_t np = hh->packets ? hh->packets : 1;
            O2N_INFO("movie: decoder %u: %lu H.264 pictures: decode %lu.%02lu ms a packet "
                     "(longest %lu ms), to NV12 %lu.%02lu ms (longest %lu ms); NVDEC at %u MHz",
                     k, (unsigned long)hh->pics, (unsigned long)(hh->dec_ns / np / 1000000),
                     (unsigned long)(hh->dec_ns / np / 10000 % 100),
                     (unsigned long)(hh->dec_max / 1000000),
                     (unsigned long)(hh->xfer_ns / hh->pics / 1000000),
                     (unsigned long)(hh->xfer_ns / hh->pics / 10000 % 100),
                     (unsigned long)(hh->xfer_max / 1000000), nvdec_mhz());
        }
    }
    av_frame_free(&f);
    return ok;
}

/* No decoder: one black picture (Y 16, UV 128) per packet that is not a
   parameter set, so the client's player keeps its pace and ends the movie as
   it would. A slot is filled only when it holds no black picture of this size
   yet. */
static bool black_picture(O2nMovieDec *d, uint32_t k, const O2nMvPacket *pk, int32_t s, int w,
                          int h)
{
    if (pk->flags & O2N_MV_FLAG_CONFIG) {
        return false;
    }
    uint32_t need = (uint32_t)o2n_nv12_size(w, h);
    if (d->black_w != w || d->black_h != h) {
        d->black_mask = 0;
        d->black_w = w;
        d->black_h = h;
    }
    if (d->frm_cap[s] < need) {
        o2n_gpu_arena_free(d->frm[s]);
        d->frm[s] = o2n_gpu_arena_alloc(0x1000, need);
        d->frm_cap[s] = d->frm[s] ? need : 0;
        d->black_mask &= ~(1u << s);
    }
    if (!d->frm[s]) {
        if (!(d->once & (1u << 19))) {
            d->once |= 1u << 19;
            O2N_ERR("movie: decoder %u: no memory for a %d x %d picture (slot %d)", k, w, h, s);
        }
        return false;
    }
    if (!(d->black_mask & (1u << s))) {
        memset(d->frm[s], 16, (size_t)w * (size_t)h);
        memset(d->frm[s] + (size_t)w * (size_t)h, 128, need - (size_t)w * (size_t)h);
        d->black_mask |= 1u << s;
    }
    d->bt709 = true;
    d->full = false;
    g_o2n_movie_pics++;
    d->dec_n++;
    if (d->dec_n == 1 || d->dec_n % H264_REPORT == 0) {
        O2N_INFO("movie: decoder %u: H.264 packet %lu (%d bytes, pts %ld): black %d x %d picture",
                 k, (unsigned long)d->dec_n, pk->size, (long)pk->pts, w, h);
    }
    return true;
}

static void post(O2nMovieDec *d, uint32_t ev)
{
    uint64_t now = o2n_movie_now();
    if (ev & (1u << O2N_MV_EV_INPUT)) {
        o2n_movie_post(d, O2N_MV_EV_INPUT, now);
    }
    if (ev & (1u << O2N_MV_EV_OUTPUT)) {
        o2n_movie_post(d, O2N_MV_EV_OUTPUT, now);
    }
}

static void finish(O2nMovieDec *d, const O2nMvPacket *pk, int32_t s, bool got)
{
    o2n_spin_lock(&d->lk);
    uint32_t ev = o2n_mv_done(&d->c, pk, s, got);
    o2n_spin_unlock(&d->lk);
    post(d, ev);
}

/* The end of the stream: the pictures the codec held go out in slots of their
   own, then the end-of-stream packet completes. true when anything was done;
   false while it waits for the client to give a slot back. */
static bool drain_step(O2nMovieDec *d, uint32_t k, int w, int h)
{
    H264 *hh = &g_h[k];
    bool did = false;
    for (;;) {
        if (!hh->drained && hh->npend < H264_PEND) {
            receive_all(d, k);
        }
        if (!hh->npend) {
            break;
        }
        int32_t s;
        o2n_spin_lock(&d->lk);
        bool slot = o2n_mv_take_extra(&d->c, &s);
        d->wants_slot = !slot; /* under the lock a release reads it with: no wake is lost */
        o2n_spin_unlock(&d->lk);
        if (!slot) {
            return did;
        }
        int64_t pts = hh->eos_pk.pts;
        bool pic = put_picture(d, k, s, w, h, &pts);
        o2n_spin_lock(&d->lk);
        uint32_t ev = o2n_mv_done_extra(&d->c, s, pic, pts);
        o2n_spin_unlock(&d->lk);
        post(d, ev);
        did = true;
    }
    if (!hh->drained) {
        return did;
    }
    finish(d, &hh->eos_pk, hh->eos_slot, false);
    O2N_INFO("movie: decoder %u: H.264 end of stream after %lu pictures", k,
             (unsigned long)hh->pics);
    hh->draining = false;
    hh->drained = false;
    avcodec_flush_buffers(hh->ctx); /* the stream may start again without a Flush */
    return true;
}

bool o2n_h264_pump(O2nMovieDec *d, uint32_t k)
{
    H264 *hh = &g_h[k];
    o2n_spin_lock(&d->lk);
    bool live = d->key && !__atomic_load_n(&d->req, __ATOMIC_ACQUIRE) && d->in[0];
    int w = d->w > 0 ? d->w : 1920, h = d->h > 0 ? d->h : 1088;
    o2n_spin_unlock(&d->lk);
    if (!live) {
        return false;
    }
    if (hh->draining) {
        return drain_step(d, k, w, h);
    }
    O2nMvPacket pk;
    int32_t s;
    o2n_spin_lock(&d->lk);
    bool ok = o2n_mv_take(&d->c, &pk, &s);
    o2n_spin_unlock(&d->lk);
    if (!ok) {
        return false;
    }
    if (!hh->ctx && !hh->failed && !open_codec(d, k)) {
        hh->failed = true;
        O2N_ERR("movie: decoder %u: no H.264 decoder: black pictures at the movie's pace", k);
    }
    if (hh->failed) {
        finish(d, &pk, s, pk.size > 0 && black_picture(d, k, &pk, s, w, h));
        return true;
    }
    if (++hh->packets <= 3 && pk.size > 0) {
        const uint8_t *b = d->in[pk.in] + pk.off;
        int n = pk.size;
        O2N_INFO("movie: decoder %u: H.264 packet %lu: %d bytes, flags 0x%x, pts %ld: %02x %02x "
                 "%02x %02x %02x %02x %02x %02x",
                 k, (unsigned long)hh->packets, n, pk.flags, (long)pk.pts, b[0],
                 n > 1 ? b[1] : 0, n > 2 ? b[2] : 0, n > 3 ? b[3] : 0, n > 4 ? b[4] : 0,
                 n > 5 ? b[5] : 0, n > 6 ? b[6] : 0, n > 7 ? b[7] : 0);
    }
    if (pk.flags & O2N_MV_FLAG_EOS) {
        if (pk.size > 0) {
            send_data(d, k, &pk);
        }
        hh->eos_pk = pk;
        hh->eos_slot = s;
        hh->draining = true;
        hh->drained = false;
        send_data(d, k, NULL);
        drain_step(d, k, w, h);
        return true;
    }
    if (pk.size > 0) {
        send_data(d, k, &pk);
    }
    O2nMvPacket out = pk;
    bool pic = !(pk.flags & O2N_MV_FLAG_CONFIG) && put_picture(d, k, s, w, h, &out.pts);
    finish(d, &out, s, pic);
    return true;
}
