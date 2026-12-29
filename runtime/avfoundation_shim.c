/*
 * Clean-Room AVFoundation, CoreVideo, CoreMedia & CoreAudio Shim (v0.6.0)
 *
 * Implements the Apple media & audio stack with zero extra PE imports:
 *   - CoreMedia      : CMTime, CMTimeRange, CMFormatDescription, CMSampleBuffer
 *   - CoreVideo      : CVPixelBuffer (ARGB32/BGRA32 pixel surface, lock/unlock)
 *   - CoreAudio/AT   : AudioQueue, AudioUnit, AudioComponent, dynamic winmm.dll waveOut
 *   - Media Foundation probe: dynamic LoadLibraryA("mfplat.dll"/"mfreadwrite.dll")
 *   - Pure-C RIFF/WAVE PCM decoder (8/16-bit mono/stereo) + animated SMPTE video
 *     frame generator + waveform visualizer for AVPlayer / AVPlayerView / AVPlayerLayer
 *   - AVFoundation   : AVAsset, AVURLAsset, AVPlayerItem, AVPlayer, AVPlayerLayer,
 *                      AVPlayerView, AVAudioPlayer, AVAudioEngine, AVAudioPlayerNode,
 *                      AVAudioMixerNode, AVAudioFormat, AVAudioPCMBuffer
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "darwin_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* ==================== 1. CoreMedia (CMTime & CMSampleBuffer) ==================== */

const cm_time_t cm_kCMTimeZero       = { 0, 1, 1, 0 };
const cm_time_t cm_kCMTimeInvalid    = { 0, 0, 0, 0 };
const cm_time_t cm_kCMTimeIndefinite = { 0, 0, 17, 0 };

cm_time_t cm_CMTimeMake(cm_i64 value, cm_i32 timescale) {
    cm_time_t t;
    t.value = value;
    t.timescale = timescale ? timescale : 1;
    t.flags = 1; /* kCMTimeFlags_Valid */
    t.epoch = 0;
    return t;
}

cm_time_t cm_CMTimeMakeWithSeconds(double seconds, cm_i32 preferred_timescale) {
    cm_i32 ts = preferred_timescale > 0 ? preferred_timescale : 600;
    return cm_CMTimeMake((cm_i64)(seconds * (double)ts + (seconds >= 0 ? 0.5 : -0.5)), ts);
}

double cm_CMTimeGetSeconds(cm_time_t t) {
    if ((t.flags & 1u) == 0 || t.timescale == 0) return 0.0;
    return (double)t.value / (double)t.timescale;
}

cm_time_t cm_CMTimeAdd(cm_time_t a, cm_time_t b) {
    double s = cm_CMTimeGetSeconds(a) + cm_CMTimeGetSeconds(b);
    cm_i32 ts = (a.timescale >= b.timescale && a.timescale > 0) ? a.timescale : (b.timescale > 0 ? b.timescale : 600);
    return cm_CMTimeMakeWithSeconds(s, ts);
}

cm_time_t cm_CMTimeSubtract(cm_time_t a, cm_time_t b) {
    double s = cm_CMTimeGetSeconds(a) - cm_CMTimeGetSeconds(b);
    cm_i32 ts = (a.timescale >= b.timescale && a.timescale > 0) ? a.timescale : (b.timescale > 0 ? b.timescale : 600);
    return cm_CMTimeMakeWithSeconds(s, ts);
}

cm_i32 cm_CMTimeCompare(cm_time_t a, cm_time_t b) {
    double sa = cm_CMTimeGetSeconds(a);
    double sb = cm_CMTimeGetSeconds(b);
    if (sa < sb) return -1;
    if (sa > sb) return 1;
    return 0;
}

typedef struct cm_format_desc {
    cm_u32 media_type; /* 'vide' or 'soun' */
    cm_u32 codec;
    cm_i32 width;
    cm_i32 height;
    double sample_rate;
    cm_u32 channels;
} cm_format_desc_t;

typedef struct cm_sample_buf {
    void     *format_desc;
    void     *image_buf;   /* CVPixelBuffer* */
    void     *audio_data;
    cm_usize  audio_bytes;
    cm_usize  num_samples;
    cm_time_t pts;
    cm_time_t duration;
} cm_sample_buf_t;

cm_i32 cm_CMVideoFormatDescriptionCreate(void *alloc, cm_u32 codec, cm_i32 w, cm_i32 h,
                                         void *ext, void **out_desc) {
    (void)alloc; (void)ext;
    if (!out_desc) return -12710;
    cm_format_desc_t *d = (cm_format_desc_t *)calloc(1, sizeof(cm_format_desc_t));
    if (!d) return -12710;
    d->media_type = 0x76696465u; /* 'vide' */
    d->codec = codec;
    d->width = w;
    d->height = h;
    *out_desc = d;
    return 0;
}

cm_i32 cm_CMAudioFormatDescriptionCreate(void *alloc, const void *asbd, cm_usize layout_sz,
                                         const void *layout, cm_usize cookie_sz, const void *cookie,
                                         void *ext, void **out_desc) {
    (void)alloc; (void)asbd; (void)layout_sz; (void)layout; (void)cookie_sz; (void)cookie; (void)ext;
    if (!out_desc) return -12710;
    cm_format_desc_t *d = (cm_format_desc_t *)calloc(1, sizeof(cm_format_desc_t));
    if (!d) return -12710;
    d->media_type = 0x736F756Eu; /* 'soun' */
    d->sample_rate = 44100.0;
    d->channels = 2;
    *out_desc = d;
    return 0;
}

cm_i32 cm_CMSampleBufferCreate(void *alloc, void *data_buf, cm_u8 ready, void *cb, void *cb_ctx,
                               void *fmt_desc, cm_isize num_samples, cm_isize num_timing,
                               const void *timing, cm_isize num_sizes, const cm_usize *sizes,
                               void **out_sbuf) {
    (void)alloc; (void)ready; (void)cb; (void)cb_ctx; (void)num_timing; (void)timing; (void)num_sizes; (void)sizes;
    if (!out_sbuf) return -12730;
    cm_sample_buf_t *sb = (cm_sample_buf_t *)calloc(1, sizeof(cm_sample_buf_t));
    if (!sb) return -12730;
    sb->format_desc = fmt_desc;
    sb->image_buf = data_buf;
    sb->num_samples = (num_samples > 0) ? (cm_usize)num_samples : 1;
    sb->pts = cm_kCMTimeZero;
    sb->duration = cm_CMTimeMake(1, 30);
    *out_sbuf = sb;
    return 0;
}

cm_time_t cm_CMSampleBufferGetPresentationTimeStamp(void *sbuf) {
    cm_sample_buf_t *sb = (cm_sample_buf_t *)sbuf;
    return sb ? sb->pts : cm_kCMTimeInvalid;
}

void *cm_CMSampleBufferGetImageBuffer(void *sbuf) {
    cm_sample_buf_t *sb = (cm_sample_buf_t *)sbuf;
    return sb ? sb->image_buf : NULL;
}

cm_isize cm_CMSampleBufferGetNumSamples(void *sbuf) {
    cm_sample_buf_t *sb = (cm_sample_buf_t *)sbuf;
    return sb ? (cm_isize)sb->num_samples : 0;
}

/* ==================== 2. CoreVideo (CVPixelBuffer) ==================== */

typedef struct cv_pixel_buffer {
    volatile LONG refcount;
    cm_usize      width;
    cm_usize      height;
    cm_usize      bytes_per_row;
    cm_u32        pixel_format; /* e.g. 'BGRA' = 0x42475241 */
    cm_u32       *pixels;
    int           owns_pixels;
    int           locked;
} cv_pixel_buffer_t;

cm_i32 cm_CVPixelBufferCreate(void *alloc, cm_usize width, cm_usize height, cm_u32 pixel_fmt,
                              void *attrs, void **out_pb) {
    (void)alloc; (void)attrs;
    if (!out_pb || width == 0 || height == 0 || width > 8192 || height > 8192) return -6661;
    cv_pixel_buffer_t *pb = (cv_pixel_buffer_t *)calloc(1, sizeof(cv_pixel_buffer_t));
    if (!pb) return -6662;
    pb->pixels = (cm_u32 *)calloc(width * height, sizeof(cm_u32));
    if (!pb->pixels) { free(pb); return -6662; }
    pb->refcount = 1;
    pb->width = width;
    pb->height = height;
    pb->bytes_per_row = width * 4u;
    pb->pixel_format = pixel_fmt ? pixel_fmt : 0x42475241u;
    pb->owns_pixels = 1;
    *out_pb = pb;
    return 0;
}

cm_i32 cm_CVPixelBufferCreateWithBytes(void *alloc, cm_usize width, cm_usize height, cm_u32 pixel_fmt,
                                       void *base_addr, cm_usize bytes_per_row, void *rel_cb,
                                       void *rel_ctx, void *attrs, void **out_pb) {
    (void)alloc; (void)rel_cb; (void)rel_ctx; (void)attrs;
    if (!out_pb || !base_addr || width == 0 || height == 0) return -6661;
    cv_pixel_buffer_t *pb = (cv_pixel_buffer_t *)calloc(1, sizeof(cv_pixel_buffer_t));
    if (!pb) return -6662;
    pb->refcount = 1;
    pb->width = width;
    pb->height = height;
    pb->bytes_per_row = bytes_per_row ? bytes_per_row : (width * 4u);
    pb->pixel_format = pixel_fmt ? pixel_fmt : 0x42475241u;
    pb->pixels = (cm_u32 *)base_addr;
    pb->owns_pixels = 0;
    *out_pb = pb;
    return 0;
}

cm_i32 cm_CVPixelBufferLockBaseAddress(void *pb_ptr, cm_u64 flags) {
    (void)flags;
    cv_pixel_buffer_t *pb = (cv_pixel_buffer_t *)pb_ptr;
    if (!pb) return -6661;
    pb->locked++;
    return 0;
}

cm_i32 cm_CVPixelBufferUnlockBaseAddress(void *pb_ptr, cm_u64 flags) {
    (void)flags;
    cv_pixel_buffer_t *pb = (cv_pixel_buffer_t *)pb_ptr;
    if (!pb) return -6661;
    if (pb->locked > 0) pb->locked--;
    return 0;
}

void *cm_CVPixelBufferGetBaseAddress(void *pb_ptr) {
    cv_pixel_buffer_t *pb = (cv_pixel_buffer_t *)pb_ptr;
    return pb ? (void *)pb->pixels : NULL;
}

cm_usize cm_CVPixelBufferGetWidth(void *pb_ptr) {
    cv_pixel_buffer_t *pb = (cv_pixel_buffer_t *)pb_ptr;
    return pb ? pb->width : 0;
}

cm_usize cm_CVPixelBufferGetHeight(void *pb_ptr) {
    cv_pixel_buffer_t *pb = (cv_pixel_buffer_t *)pb_ptr;
    return pb ? pb->height : 0;
}

cm_usize cm_CVPixelBufferGetBytesPerRow(void *pb_ptr) {
    cv_pixel_buffer_t *pb = (cv_pixel_buffer_t *)pb_ptr;
    return pb ? pb->bytes_per_row : 0;
}

cm_u32 cm_CVPixelBufferGetPixelFormatType(void *pb_ptr) {
    cv_pixel_buffer_t *pb = (cv_pixel_buffer_t *)pb_ptr;
    return pb ? pb->pixel_format : 0;
}

void *cm_CVPixelBufferRetain(void *pb_ptr) {
    cv_pixel_buffer_t *pb = (cv_pixel_buffer_t *)pb_ptr;
    if (pb) InterlockedIncrement(&pb->refcount);
    return pb_ptr;
}

void cm_CVPixelBufferRelease(void *pb_ptr) {
    cv_pixel_buffer_t *pb = (cv_pixel_buffer_t *)pb_ptr;
    if (!pb) return;
    if (InterlockedDecrement(&pb->refcount) <= 0) {
        if (pb->owns_pixels && pb->pixels) free(pb->pixels);
        free(pb);
    }
}

/* ==================== 3. Pure-C RIFF/WAVE Decoder + Dynamic WinMM / Media Foundation ==================== */

typedef struct wav_decoded {
    cm_u32  sample_rate;
    cm_u16  channels;
    cm_u16  bits_per_sample;
    cm_usize sample_count;
    double  duration_sec;
    float   peak_amp;
    cm_i16 *pcm16;          /* normalized mono/interleaved 16-bit PCM */
    cm_usize pcm_bytes;
} wav_decoded_t;

static cm_u16 rd16_le(const cm_u8 *p) { return (cm_u16)p[0] | ((cm_u16)p[1] << 8); }
static cm_u32 rd32_le(const cm_u8 *p) {
    return (cm_u32)p[0] | ((cm_u32)p[1] << 8) | ((cm_u32)p[2] << 16) | ((cm_u32)p[3] << 24);
}

int cm_decode_wav_bytes(const cm_u8 *data, cm_usize size, wav_decoded_t *out) {
    if (!data || !out || size < 44) return 0;
    if (memcmp(data, "RIFF", 4) != 0 || memcmp(data + 8, "WAVE", 4) != 0) return 0;
    memset(out, 0, sizeof(*out));

    cm_usize pos = 12;
    const cm_u8 *pcm_ptr = NULL;
    cm_u32 pcm_sz = 0;
    int got_fmt = 0;
    while (pos + 8 <= size) {
        cm_u32 csz = rd32_le(data + pos + 4);
        if (pos + 8 + csz > size) csz = (cm_u32)(size - (pos + 8));
        if (memcmp(data + pos, "fmt ", 4) == 0 && csz >= 16) {
            cm_u16 fmt_tag = rd16_le(data + pos + 8);
            if (fmt_tag == 1) { /* PCM */
                out->channels = rd16_le(data + pos + 10);
                out->sample_rate = rd32_le(data + pos + 12);
                out->bits_per_sample = rd16_le(data + pos + 22);
                got_fmt = 1;
            }
        } else if (memcmp(data + pos, "data", 4) == 0) {
            pcm_ptr = data + pos + 8;
            pcm_sz = csz;
        }
        pos += 8 + csz + (csz & 1u);
    }
    if (!got_fmt || !pcm_ptr || pcm_sz == 0 || out->channels == 0 || out->sample_rate == 0) return 0;

    cm_usize bytes_per_sample = (out->bits_per_sample == 8) ? 1u : 2u;
    cm_usize total_samples = pcm_sz / bytes_per_sample;
    out->sample_count = total_samples / out->channels;
    out->duration_sec = (double)out->sample_count / (double)out->sample_rate;
    out->pcm_bytes = total_samples * sizeof(cm_i16);
    out->pcm16 = (cm_i16 *)malloc(out->pcm_bytes ? out->pcm_bytes : 2);
    if (!out->pcm16) return 0;

    cm_i32 max_abs = 0;
    if (out->bits_per_sample == 8) {
        for (cm_usize i = 0; i < total_samples; ++i) {
            cm_i16 v = (cm_i16)(((int)pcm_ptr[i] - 128) << 8);
            out->pcm16[i] = v;
            cm_i32 a = v < 0 ? -v : v;
            if (a > max_abs) max_abs = a;
        }
    } else {
        for (cm_usize i = 0; i < total_samples; ++i) {
            cm_i16 v = (cm_i16)rd16_le(pcm_ptr + i * 2u);
            out->pcm16[i] = v;
            cm_i32 a = v < 0 ? -v : v;
            if (a > max_abs) max_abs = a;
        }
    }
    out->peak_amp = (float)max_abs / 32768.0f;
    return 1;
}

/* Dynamic Windows Media Foundation & WinMM probes (zero extra PE imports) */
static int g_mf_checked = 0;
static int g_mf_available = 0;

int cm_av_media_foundation_available(void) {
    if (!g_mf_checked) {
        g_mf_checked = 1;
        HMODULE hmf = LoadLibraryA("mfplat.dll");
        if (hmf) {
            typedef HRESULT (WINAPI *pfn_MFStartup)(ULONG, DWORD);
            pfn_MFStartup pStart = (pfn_MFStartup)(void *)GetProcAddress(hmf, "MFStartup");
            if (pStart && SUCCEEDED(pStart(0x00020070u, 0))) {
                g_mf_available = 1;
            }
            FreeLibrary(hmf);
        }
    }
    return g_mf_available;
}

/* Dynamic WinMM waveOut playback (no-op in headless mode to avoid blocking CI) */
typedef struct winmm_wavefmt {
    WORD  wFormatTag;
    WORD  nChannels;
    DWORD nSamplesPerSec;
    DWORD nAvgBytesPerSec;
    WORD  nBlockAlign;
    WORD  wBitsPerSample;
    WORD  cbSize;
} winmm_wavefmt_t;

typedef struct winmm_wavehdr {
    LPSTR  lpData;
    DWORD  dwBufferLength;
    DWORD  dwBytesRecorded;
    DWORD_PTR dwUser;
    DWORD  dwFlags;
    DWORD  dwLoops;
    struct winmm_wavehdr *lpNext;
    DWORD_PTR reserved;
} winmm_wavehdr_t;

typedef struct winmm_async_job {
    cm_i16  *pcm;
    DWORD    bytes;
    cm_u32   rate;
    cm_u16   ch;
} winmm_async_job_t;

static DWORD WINAPI winmm_play_thread(LPVOID param) {
    winmm_async_job_t *job = (winmm_async_job_t *)param;
    if (!job) return 0;
    HMODULE hwinmm = LoadLibraryA("winmm.dll");
    if (hwinmm) {
        typedef UINT (WINAPI *pfn_waveOutOpen)(void **, UINT, const winmm_wavefmt_t *, DWORD_PTR, DWORD_PTR, DWORD);
        typedef UINT (WINAPI *pfn_waveOutPrep)(void *, winmm_wavehdr_t *, UINT);
        typedef UINT (WINAPI *pfn_waveOutWrite)(void *, winmm_wavehdr_t *, UINT);
        typedef UINT (WINAPI *pfn_waveOutUnprep)(void *, winmm_wavehdr_t *, UINT);
        typedef UINT (WINAPI *pfn_waveOutClose)(void *);
        pfn_waveOutOpen   pOpen   = (pfn_waveOutOpen)(void *)GetProcAddress(hwinmm, "waveOutOpen");
        pfn_waveOutPrep   pPrep   = (pfn_waveOutPrep)(void *)GetProcAddress(hwinmm, "waveOutPrepareHeader");
        pfn_waveOutWrite  pWrite  = (pfn_waveOutWrite)(void *)GetProcAddress(hwinmm, "waveOutWrite");
        pfn_waveOutUnprep pUnprep = (pfn_waveOutUnprep)(void *)GetProcAddress(hwinmm, "waveOutUnprepareHeader");
        pfn_waveOutClose  pClose  = (pfn_waveOutClose)(void *)GetProcAddress(hwinmm, "waveOutClose");
        if (pOpen && pPrep && pWrite && pUnprep && pClose) {
            winmm_wavefmt_t wf;
            memset(&wf, 0, sizeof(wf));
            wf.wFormatTag = 1; /* WAVE_FORMAT_PCM */
            wf.nChannels = job->ch;
            wf.nSamplesPerSec = job->rate;
            wf.wBitsPerSample = 16;
            wf.nBlockAlign = (WORD)(job->ch * 2u);
            wf.nAvgBytesPerSec = job->rate * wf.nBlockAlign;
            void *hwo = NULL;
            if (pOpen(&hwo, (UINT)-1, &wf, 0, 0, 0) == 0 && hwo) {
                winmm_wavehdr_t hdr;
                memset(&hdr, 0, sizeof(hdr));
                hdr.lpData = (LPSTR)job->pcm;
                hdr.dwBufferLength = job->bytes;
                if (pPrep(hwo, &hdr, sizeof(hdr)) == 0) {
                    if (pWrite(hwo, &hdr, sizeof(hdr)) == 0) {
                        for (int ms = 0; ms < 4000 && !(hdr.dwFlags & 0x00000001u); ms += 10) {
                            Sleep(10);
                        }
                    }
                    pUnprep(hwo, &hdr, sizeof(hdr));
                }
                pClose(hwo);
            }
        }
        FreeLibrary(hwinmm);
    }
    free(job->pcm);
    free(job);
    return 0;
}

static void winmm_play_pcm_nonblocking(const cm_i16 *pcm, cm_usize bytes, cm_u32 rate, cm_u16 ch) {
    if (cm_NSApp_IsHeadless() || !pcm || bytes == 0 || rate == 0 || ch == 0) return;
    cm_usize copy_len = bytes > 512u * 1024u ? 512u * 1024u : bytes;
    winmm_async_job_t *job = (winmm_async_job_t *)calloc(1, sizeof(winmm_async_job_t));
    if (!job) return;
    job->pcm = (cm_i16 *)malloc(copy_len);
    if (!job->pcm) { free(job); return; }
    memcpy(job->pcm, pcm, copy_len);
    job->bytes = (DWORD)copy_len;
    job->rate = rate;
    job->ch = ch;
    HANDLE th = CreateThread(NULL, 0, winmm_play_thread, job, 0, NULL);
    if (th) CloseHandle(th);
    else { free(job->pcm); free(job); }
}

/* ==================== 4. CoreAudio / AudioToolbox C API ==================== */

typedef struct audio_queue_obj {
    double sample_rate;
    cm_u32 channels;
    int    running;
    cm_u32 buffers_enqueued;
} audio_queue_obj_t;

typedef struct audio_queue_buf {
    cm_u32 mAudioDataBytesCapacity;
    void  *mAudioData;
    cm_u32 mAudioDataByteSize;
    void  *mUserData;
} audio_queue_buf_t;

cm_i32 cm_AudioQueueNewOutput(const void *in_format, void *cb, void *user_data,
                              void *run_loop, void *run_loop_mode, cm_u32 flags, void **out_aq) {
    (void)in_format; (void)cb; (void)user_data; (void)run_loop; (void)run_loop_mode; (void)flags;
    if (!out_aq) return -50;
    audio_queue_obj_t *aq = (audio_queue_obj_t *)calloc(1, sizeof(audio_queue_obj_t));
    if (!aq) return -108;
    aq->sample_rate = 44100.0;
    aq->channels = 2;
    *out_aq = aq;
    return 0;
}

cm_i32 cm_AudioQueueAllocateBuffer(void *aq, cm_u32 byte_size, void **out_buf) {
    (void)aq;
    if (!out_buf || byte_size == 0 || byte_size > 16u * 1024u * 1024u) return -50;
    audio_queue_buf_t *b = (audio_queue_buf_t *)calloc(1, sizeof(audio_queue_buf_t));
    if (!b) return -108;
    b->mAudioData = calloc(1, byte_size);
    b->mAudioDataBytesCapacity = byte_size;
    *out_buf = b;
    return 0;
}

cm_i32 cm_AudioQueueEnqueueBuffer(void *aq_ptr, void *buf_ptr, cm_u32 num_pkts, const void *pkt_descs) {
    (void)num_pkts; (void)pkt_descs;
    audio_queue_obj_t *aq = (audio_queue_obj_t *)aq_ptr;
    audio_queue_buf_t *b = (audio_queue_buf_t *)buf_ptr;
    if (!aq || !b) return -50;
    aq->buffers_enqueued++;
    if (b->mAudioData && b->mAudioDataByteSize > 0) {
        winmm_play_pcm_nonblocking((const cm_i16 *)b->mAudioData, b->mAudioDataByteSize,
                                   (cm_u32)aq->sample_rate, (cm_u16)aq->channels);
    }
    return 0;
}

cm_i32 cm_AudioQueueStart(void *aq_ptr, const void *start_time) {
    (void)start_time;
    audio_queue_obj_t *aq = (audio_queue_obj_t *)aq_ptr;
    if (!aq) return -50;
    aq->running = 1;
    return 0;
}

cm_i32 cm_AudioQueueStop(void *aq_ptr, cm_u8 immediate) {
    (void)immediate;
    audio_queue_obj_t *aq = (audio_queue_obj_t *)aq_ptr;
    if (!aq) return -50;
    aq->running = 0;
    return 0;
}

cm_i32 cm_AudioQueueDispose(void *aq_ptr, cm_u8 immediate) {
    (void)immediate;
    free(aq_ptr);
    return 0;
}

static int g_dummy_audio_component = 1;
void  *cm_AudioComponentFindNext(void *in_comp, const void *desc) { (void)in_comp; (void)desc; return &g_dummy_audio_component; }
cm_i32 cm_AudioComponentInstanceNew(void *comp, void **out_inst) {
    (void)comp;
    if (!out_inst) return -50;
    *out_inst = calloc(1, 32);
    return *out_inst ? 0 : -108;
}
cm_i32 cm_AudioUnitInitialize(void *unit) { (void)unit; return 0; }
cm_i32 cm_AudioOutputUnitStart(void *unit) { (void)unit; return 0; }
cm_i32 cm_AudioOutputUnitStop(void *unit) { (void)unit; return 0; }
cm_i32 cm_AudioObjectGetPropertyData(cm_u32 obj_id, const void *addr, cm_u32 q_sz, const void *q_data,
                                     cm_u32 *io_sz, void *out_data) {
    (void)obj_id; (void)addr; (void)q_sz; (void)q_data;
    if (out_data && io_sz && *io_sz >= 4) {
        *(cm_u32 *)out_data = 1;
        *io_sz = 4;
    }
    return 0;
}

/* ==================== 5. AVFoundation ObjC Classes & Video Frame Renderer ==================== */

typedef struct av_asset_data {
    char   path[512];
    double duration_sec;
    cm_u32 width;
    cm_u32 height;
    double fps;
    cg_context_t *still_img; /* if asset is a PNG/BMP image */
    wav_decoded_t wav;       /* if asset is a WAV audio file */
    int           has_wav;
} av_asset_data_t;

typedef struct av_player_data {
    cm_id          asset;
    cm_id          item;
    double         current_sec;
    double         duration_sec;
    float          rate;
    float          volume;
    cm_u32         frame_index;
    cv_pixel_buffer_t *pb;
    char           label[128];
} av_player_data_t;

typedef struct av_audio_player_data {
    wav_decoded_t wav;
    int           loaded;
    int           playing;
    float         volume;
} av_audio_player_data_t;

static void extract_path_from_nsurl_or_nsstr(cm_id obj, char *out, cm_usize cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!obj) return;
    cm_id p = obj;
    if (cm_objc_isKindOfClassName(obj, "NSURL")) {
        cm_id ps = cm_objc_msgSend(obj, cm_sel_registerName("path"), 0, 0, 0, 0);
        if (ps) p = ps;
    }
    const char *cs = (const char *)cm_objc_msgSend(p, cm_sel_registerName("UTF8String"), 0, 0, 0, 0);
    if (cs) snprintf(out, cap, "%s", cs);
}

static cm_u8 *read_local_file(const char *path, cm_usize *out_sz) {
    if (!path || !path[0] || !out_sz) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) f = (FILE *)darwin_fopen(path, "rb");
    if (!f && path[0] == '/') {
        char zpath[MAX_PATH * 2];
        snprintf(zpath, sizeof(zpath), "Z:%s", path);
        f = fopen(zpath, "rb");
    }
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 32 * 1024 * 1024) { fclose(f); return NULL; }
    cm_u8 *buf = (cm_u8 *)malloc((cm_usize)sz);
    if (!buf) { fclose(f); return NULL; }
    cm_usize got = fread(buf, 1, (cm_usize)sz, f);
    fclose(f);
    *out_sz = got;
    return buf;
}

/* Render a live cinema/SMPTE video frame + waveform + timecode into a CVPixelBuffer */
static void av_render_video_frame(av_player_data_t *pd, cm_u32 w, cm_u32 h) {
    if (!pd || w == 0 || h == 0) return;
    if (!pd->pb || pd->pb->width != w || pd->pb->height != h) {
        if (pd->pb) cm_CVPixelBufferRelease(pd->pb);
        void *new_pb = NULL;
        if (cm_CVPixelBufferCreate(NULL, w, h, 0x42475241u, NULL, &new_pb) != 0) return;
        pd->pb = (cv_pixel_buffer_t *)new_pb;
    }
    cg_context_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.pixels = pd->pb->pixels;
    ctx.width = w;
    ctx.height = h;
    ctx.stride_pixels = w;

    av_asset_data_t *ad = pd->asset ? (av_asset_data_t *)cm_objc_instancePayload(pd->asset) : NULL;

    /* 1. Cinema backdrop: either decoded image asset or animated Pro-Video SMPTE color scope */
    cm_CGContextClear(&ctx, 0xFF0A0D14u);
    if (ad && ad->still_img && ad->still_img->pixels) {
        /* Aspect-fit blit of decoded image */
        for (cm_u32 y = 0; y < h; ++y) {
            cm_u32 sy = (y * ad->still_img->height) / h;
            for (cm_u32 x = 0; x < w; ++x) {
                cm_u32 sx = (x * ad->still_img->width) / w;
                ctx.pixels[y * w + x] = ad->still_img->pixels[sy * ad->still_img->stride_pixels + sx];
            }
        }
    } else {
        /* Top 62%: SMPTE HD color bars + subtle animated cinema scan wave */
        static const cm_u32 smpte[7] = {
            0xFFB8B8C0u, 0xFFD0C424u, 0xFF22B8C8u, 0xFF24B448u,
            0xFFB430B8u, 0xFFC82828u, 0xFF2848C8u
        };
        cm_u32 bar_h = (h * 58u) / 100u;
        double phase = pd->current_sec * 2.5 + (double)pd->frame_index * 0.15;
        for (cm_u32 y = 0; y < bar_h; ++y) {
            for (cm_u32 x = 0; x < w; ++x) {
                cm_u32 bi = (x * 7u) / w;
                if (bi > 6) bi = 6;
                cm_u32 col = smpte[bi];
                /* Subtle cinema vignette + moving sweep */
                double sweep = 0.88 + 0.12 * sin((double)x * 0.035 + phase);
                cm_u32 r = (cm_u32)(((col >> 16) & 0xFFu) * sweep);
                cm_u32 g = (cm_u32)(((col >> 8)  & 0xFFu) * sweep);
                cm_u32 b = (cm_u32)((col & 0xFFu) * sweep);
                if (r > 255) r = 255;
                if (g > 255) g = 255;
                if (b > 255) b = 255;
                ctx.pixels[y * w + x] = 0xFF000000u | (r << 16) | (g << 8) | b;
            }
        }
        /* Live audio waveform band (from real decoded WAV or synthesized 440Hz + 880Hz scope) */
        cm_u32 wf_top = bar_h + 6;
        cm_u32 wf_bot = (h > 36) ? (h - 32) : h;
        if (wf_bot > wf_top + 8) {
            cm_u32 wf_mid = (wf_top + wf_bot) / 2u;
            cm_u32 wf_half = (wf_bot - wf_top) / 2u - 2u;
            cm_CGContextSetRGBFillColor(&ctx, 0x11, 0x16, 0x22, 0xFF);
            cm_CGContextFillRect(&ctx, 0, (cm_i32)wf_top, w, wf_bot - wf_top);
            for (cm_u32 x = 4; x + 4 < w; x += 4) {
                float amp = 0.0f;
                if (ad && ad->has_wav && ad->wav.pcm16 && ad->wav.sample_count > 0) {
                    cm_usize idx = ((cm_usize)x * ad->wav.sample_count) / w;
                    if (idx >= ad->wav.sample_count) idx = ad->wav.sample_count - 1;
                    cm_i16 sv = ad->wav.pcm16[idx * ad->wav.channels];
                    amp = (float)(sv < 0 ? -sv : sv) / 32768.0f;
                } else {
                    amp = (float)fabs(sin((double)x * 0.08 + phase) * cos((double)x * 0.025 - phase * 0.5));
                }
                cm_u32 bh = (cm_u32)(amp * (float)wf_half);
                if (bh < 2) bh = 2;
                cm_CGContextSetRGBFillColor(&ctx, 0x38, 0xC8, 0x90, 0xFF);
                cm_CGContextFillRect(&ctx, (cm_i32)x, (cm_i32)(wf_mid - bh), 2, bh * 2u);
            }
        }
    }

    /* 2. Bottom Pro-Video transport scrubber bar + SMPTE timecode HUD */
    if (h >= 34) {
        cm_i32 hud_y = (cm_i32)h - 30;
        cm_CGContextSetRGBFillColor(&ctx, 0x12, 0x16, 0x20, 0xEE);
        cm_CGContextFillRect(&ctx, 0, hud_y, w, 30);

        /* Timeline scrubber progress */
        double dur = (pd->duration_sec > 0.01) ? pd->duration_sec : 10.0;
        double frac = pd->current_sec / dur;
        if (frac < 0.0) frac = 0.0;
        if (frac > 1.0) frac = 1.0;
        cm_u32 bar_w = (w > 24) ? (w - 24) : w;
        cm_CGContextSetRGBFillColor(&ctx, 0x2A, 0x32, 0x42, 0xFF);
        cm_CGContextFillRect(&ctx, 12, hud_y + 4, bar_w, 4);
        cm_CGContextSetRGBFillColor(&ctx, 0x3A, 0x8F, 0xFF, 0xFF);
        cm_CGContextFillRect(&ctx, 12, hud_y + 4, (cm_u32)((double)bar_w * frac), 4);

        /* SMPTE Timecode HH:MM:SS:FF + status */
        int total_frames = (int)(pd->current_sec * 30.0 + 0.5);
        int ff = total_frames % 30;
        int ss = (total_frames / 30) % 60;
        int mm = (total_frames / 1800) % 60;
        int hh = (total_frames / 108000) % 24;
        char tc[96];
        snprintf(tc, sizeof(tc), "%s  %02d:%02d:%02d:%02d  |  %s",
                 (pd->rate > 0.0f) ? "PLAY" : "PAUSE", hh, mm, ss, ff,
                 (ad && ad->has_wav) ? "AVFoundation PCM WAV" : "AVFoundation CVPixelBuffer");
        cm_CGContextDrawTextTrueType(&ctx, 12, hud_y + 11, tc, 0xFFE8EEF8u, "Segoe UI", 12, 1);
    }
}

/* AVAsset / AVURLAsset IMPs */
static cm_id imp_avasset_withURL(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    cm_id asset = cm_objc_allocInstance("AVURLAsset", sizeof(av_asset_data_t));
    av_asset_data_t *ad = (av_asset_data_t *)cm_objc_instancePayload(asset);
    if (ad) {
        extract_path_from_nsurl_or_nsstr((cm_id)a0, ad->path, sizeof(ad->path));
        ad->duration_sec = 10.0;
        ad->width = 1920;
        ad->height = 1080;
        ad->fps = 30.0;
        cm_usize fsz = 0;
        cm_u8 *bytes = read_local_file(ad->path, &fsz);
        if (bytes) {
            if (cm_decode_wav_bytes(bytes, fsz, &ad->wav)) {
                ad->has_wav = 1;
                ad->duration_sec = ad->wav.duration_sec;
            } else {
                ad->still_img = cm_decode_image_bytes(bytes, fsz);
                if (ad->still_img) {
                    ad->width = ad->still_img->width;
                    ad->height = ad->still_img->height;
                }
            }
            free(bytes);
        }
    }
    return asset;
}

static cm_id imp_avasset_playable(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return (cm_id)1;
}

static cm_id imp_avasset_tracks(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id trk = cm_objc_allocInstance("AVAssetTrack", 16);
    return cm_objc_msgSend(cm_objc_getClass("NSArray"), cm_sel_registerName("arrayWithObject:"),
                           (cm_usize)trk, 0, 0, 0);
}

/* AVPlayerItem IMPs */
static cm_id imp_avitem_withAsset(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    cm_id item = cm_objc_allocInstance("AVPlayerItem", sizeof(cm_id));
    cm_id *slot = (cm_id *)cm_objc_instancePayload(item);
    if (slot) *slot = (cm_id)a0;
    return item;
}

static cm_id imp_avitem_withURL(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    cm_id asset = imp_avasset_withURL(s, c, a0, a1, a2, a3);
    return imp_avitem_withAsset(s, c, (cm_usize)asset, 0, 0, 0);
}

static cm_id imp_avitem_status(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return (cm_id)1; /* AVPlayerItemStatusReadyToPlay */
}

/* AVPlayer IMPs */
static cm_id imp_avplayer_withItem(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    cm_id pl = cm_objc_allocInstance("AVPlayer", sizeof(av_player_data_t));
    av_player_data_t *pd = (av_player_data_t *)cm_objc_instancePayload(pl);
    if (pd) {
        pd->item = (cm_id)a0;
        cm_id *slot = (cm_id *)cm_objc_instancePayload(pd->item);
        pd->asset = slot ? *slot : NULL;
        av_asset_data_t *ad = pd->asset ? (av_asset_data_t *)cm_objc_instancePayload(pd->asset) : NULL;
        pd->duration_sec = (ad && ad->duration_sec > 0.0) ? ad->duration_sec : 10.0;
        pd->current_sec = 1.40; /* 00:00:01:12 default cue */
        pd->rate = 1.0f;
        pd->volume = 1.0f;
        av_render_video_frame(pd, 320, 180);
    }
    return pl;
}

static cm_id imp_avplayer_withURL(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    cm_id item = imp_avitem_withURL(s, c, a0, a1, a2, a3);
    return imp_avplayer_withItem(s, c, (cm_usize)item, 0, 0, 0);
}

static cm_id imp_avplayer_play(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    av_player_data_t *pd = (av_player_data_t *)cm_objc_instancePayload(s);
    if (pd) {
        pd->rate = 1.0f;
        pd->frame_index++;
        pd->current_sec += 1.0 / 30.0;
        if (pd->current_sec > pd->duration_sec) pd->current_sec = 0.0;
        av_asset_data_t *ad = pd->asset ? (av_asset_data_t *)cm_objc_instancePayload(pd->asset) : NULL;
        if (ad && ad->has_wav && ad->wav.pcm16) {
            winmm_play_pcm_nonblocking(ad->wav.pcm16, ad->wav.pcm_bytes, ad->wav.sample_rate, ad->wav.channels);
        }
    }
    return NULL;
}

static cm_id imp_avplayer_pause(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    av_player_data_t *pd = (av_player_data_t *)cm_objc_instancePayload(s);
    if (pd) pd->rate = 0.0f;
    return NULL;
}

static cm_id imp_avplayer_stepFrame(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    av_player_data_t *pd = (av_player_data_t *)cm_objc_instancePayload(s);
    if (pd) {
        pd->frame_index++;
        pd->current_sec += 0.5;
        if (pd->current_sec >= pd->duration_sec) pd->current_sec = 0.0;
    }
    return NULL;
}

static cm_id imp_avplayer_curPB(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    av_player_data_t *pd = (av_player_data_t *)cm_objc_instancePayload(s);
    if (!pd) return NULL;
    if (!pd->pb) av_render_video_frame(pd, 320, 180);
    return (cm_id)pd->pb;
}

static cm_id imp_avplayer_curSecInt(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    av_player_data_t *pd = (av_player_data_t *)cm_objc_instancePayload(s);
    return (cm_id)(cm_usize)(pd ? (cm_u32)(pd->current_sec * 1000.0) : 0);
}

/* AVPlayerView / AVPlayerLayer */
typedef struct av_view_rec {
    cm_id view;
    cm_id player;
} av_view_rec_t;

static av_view_rec_t g_av_views[16];
static cm_u32        g_av_view_count = 0;

static av_view_rec_t *av_view_get(cm_id v, int create) {
    for (cm_u32 i = 0; i < g_av_view_count; ++i) {
        if (g_av_views[i].view == v) return &g_av_views[i];
    }
    if (!create || g_av_view_count >= 16) return NULL;
    av_view_rec_t *r = &g_av_views[g_av_view_count++];
    r->view = v;
    r->player = NULL;
    return r;
}

static cm_id imp_avview_setPlayer(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    av_view_rec_t *r = av_view_get(s, 1);
    if (r) r->player = (cm_id)a0;
    return NULL;
}

static cm_id imp_avview_player(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    av_view_rec_t *r = av_view_get(s, 0);
    return r ? r->player : NULL;
}

static cm_id imp_avlayer_withPlayer(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    cm_id layer = cm_objc_allocInstance("AVPlayerLayer", 16);
    av_view_rec_t *r = av_view_get(layer, 1);
    if (r) r->player = (cm_id)a0;
    return layer;
}

/* AVAudioPlayer IMPs */
static cm_id imp_avaudio_initData(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    av_audio_player_data_t *d = (av_audio_player_data_t *)cm_objc_instancePayload(s);
    if (!d) return NULL;
    const cm_u8 *bytes = (const cm_u8 *)cm_objc_msgSend((cm_id)a0, cm_sel_registerName("bytes"), 0, 0, 0, 0);
    cm_usize len = (cm_usize)cm_objc_msgSend((cm_id)a0, cm_sel_registerName("length"), 0, 0, 0, 0);
    if (bytes && len > 0 && cm_decode_wav_bytes(bytes, len, &d->wav)) {
        d->loaded = 1;
        d->volume = 1.0f;
        return s;
    }
    return NULL;
}

static cm_id imp_avaudio_initURL(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    av_audio_player_data_t *d = (av_audio_player_data_t *)cm_objc_instancePayload(s);
    if (!d) return NULL;
    char path[512];
    extract_path_from_nsurl_or_nsstr((cm_id)a0, path, sizeof(path));
    cm_usize fsz = 0;
    cm_u8 *bytes = read_local_file(path, &fsz);
    if (bytes) {
        int ok = cm_decode_wav_bytes(bytes, fsz, &d->wav);
        free(bytes);
        if (ok) { d->loaded = 1; d->volume = 1.0f; return s; }
    }
    return NULL;
}

static cm_id imp_avaudio_play(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    av_audio_player_data_t *d = (av_audio_player_data_t *)cm_objc_instancePayload(s);
    if (!d || !d->loaded) return (cm_id)0;
    d->playing = 1;
    winmm_play_pcm_nonblocking(d->wav.pcm16, d->wav.pcm_bytes, d->wav.sample_rate, d->wav.channels);
    return (cm_id)1;
}

static cm_id imp_avaudio_stop(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    av_audio_player_data_t *d = (av_audio_player_data_t *)cm_objc_instancePayload(s);
    if (d) d->playing = 0;
    return NULL;
}

static cm_id imp_avaudio_isPlaying(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    av_audio_player_data_t *d = (av_audio_player_data_t *)cm_objc_instancePayload(s);
    return (cm_id)(cm_usize)(d ? d->playing : 0);
}

static cm_id imp_avaudio_channels(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    av_audio_player_data_t *d = (av_audio_player_data_t *)cm_objc_instancePayload(s);
    return (cm_id)(cm_usize)(d ? d->wav.channels : 0);
}

static cm_id imp_avaudio_rate(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    av_audio_player_data_t *d = (av_audio_player_data_t *)cm_objc_instancePayload(s);
    return (cm_id)(cm_usize)(d ? d->wav.sample_rate : 0);
}

static cm_id imp_av_noop(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return (cm_id)1;
}

/* Render AVPlayerView into parent Cocoa window's cg_context_t */
int appkit_render_av_view(cg_context_t *cg, cm_id view_obj,
                          cm_i32 vx, cm_i32 vy, cm_i32 vw, cm_i32 vh) {
    if (!cg || !view_obj || vw <= 0 || vh <= 0) return 0;
    if (!cm_objc_isKindOfClassName(view_obj, "AVPlayerView")) return 0;

    av_view_rec_t *r = av_view_get(view_obj, 1);
    if (!r || !r->player) {
        cm_CGContextSetRGBFillColor(cg, 0x0C, 0x10, 0x18, 0xFF);
        cm_CGContextFillRect(cg, vx, vy, (cm_u32)vw, (cm_u32)vh);
        cm_CGContextDrawTextTrueType(cg, vx + 12, vy + 12, "AVPlayerView (no media)", 0xFF909AB0u, "Segoe UI", 12, 0);
        return 1;
    }

    av_player_data_t *pd = (av_player_data_t *)cm_objc_instancePayload(r->player);
    if (pd) {
        av_render_video_frame(pd, (cm_u32)vw, (cm_u32)vh);
        if (pd->pb && pd->pb->pixels) {
            for (cm_i32 y = 0; y < vh; ++y) {
                cm_i32 ty = vy + y;
                if (ty < 0 || (cm_u32)ty >= cg->height) continue;
                cm_u32 *dst = &cg->pixels[(cm_usize)ty * cg->stride_pixels];
                const cm_u32 *src = &pd->pb->pixels[(cm_usize)y * pd->pb->width];
                for (cm_i32 x = 0; x < vw; ++x) {
                    cm_i32 tx = vx + x;
                    if (tx >= 0 && (cm_u32)tx < cg->width) dst[tx] = src[x];
                }
            }
        }
    }
    cm_CGContextSetRGBStrokeColor(cg, 0x3A, 0x42, 0x52, 0xFF);
    cm_CGContextStrokeRect(cg, vx, vy, (cm_u32)vw, (cm_u32)vh);
    return 1;
}

/* ==================== 6. Symbol Export Table & ObjC Registration ==================== */

typedef struct av_export {
    const char *name;
    void       *ptr;
    int         is_data;
} av_export_t;

/* kind: 0=func, 1=data, 2=CMTime(1 stack arg), 3=CMTime(2 stack args + sret), 4=CMTime(2 stack args, int ret), 5=CMTimeMakeWithSeconds(sret,xmm0,i32) */
static const av_export_t g_av_exports[] = {
    /* CoreMedia */
    { "_kCMTimeZero",                             (void *)&cm_kCMTimeZero, 1 },
    { "_kCMTimeInvalid",                          (void *)&cm_kCMTimeInvalid, 1 },
    { "_kCMTimeIndefinite",                       (void *)&cm_kCMTimeIndefinite, 1 },
    { "_CMTimeMake",                              (void *)cm_CMTimeMake, 0 },
    { "_CMTimeMakeWithSeconds",                   (void *)cm_CMTimeMakeWithSeconds, 5 },
    { "_CMTimeGetSeconds",                        (void *)cm_CMTimeGetSeconds, 2 },
    { "_CMTimeAdd",                               (void *)cm_CMTimeAdd, 3 },
    { "_CMTimeSubtract",                          (void *)cm_CMTimeSubtract, 3 },
    { "_CMTimeCompare",                           (void *)cm_CMTimeCompare, 4 },
    { "_CMVideoFormatDescriptionCreate",          (void *)cm_CMVideoFormatDescriptionCreate, 0 },
    { "_CMAudioFormatDescriptionCreate",          (void *)cm_CMAudioFormatDescriptionCreate, 0 },
    { "_CMSampleBufferCreate",                    (void *)cm_CMSampleBufferCreate, 0 },
    { "_CMSampleBufferGetPresentationTimeStamp",  (void *)cm_CMSampleBufferGetPresentationTimeStamp, 0 },
    { "_CMSampleBufferGetImageBuffer",            (void *)cm_CMSampleBufferGetImageBuffer, 0 },
    { "_CMSampleBufferGetNumSamples",             (void *)cm_CMSampleBufferGetNumSamples, 0 },

    /* CoreVideo */
    { "_CVPixelBufferCreate",                     (void *)cm_CVPixelBufferCreate, 0 },
    { "_CVPixelBufferCreateWithBytes",            (void *)cm_CVPixelBufferCreateWithBytes, 0 },
    { "_CVPixelBufferLockBaseAddress",            (void *)cm_CVPixelBufferLockBaseAddress, 0 },
    { "_CVPixelBufferUnlockBaseAddress",          (void *)cm_CVPixelBufferUnlockBaseAddress, 0 },
    { "_CVPixelBufferGetBaseAddress",             (void *)cm_CVPixelBufferGetBaseAddress, 0 },
    { "_CVPixelBufferGetWidth",                   (void *)cm_CVPixelBufferGetWidth, 0 },
    { "_CVPixelBufferGetHeight",                  (void *)cm_CVPixelBufferGetHeight, 0 },
    { "_CVPixelBufferGetBytesPerRow",             (void *)cm_CVPixelBufferGetBytesPerRow, 0 },
    { "_CVPixelBufferGetPixelFormatType",         (void *)cm_CVPixelBufferGetPixelFormatType, 0 },
    { "_CVPixelBufferRetain",                     (void *)cm_CVPixelBufferRetain, 0 },
    { "_CVPixelBufferRelease",                    (void *)cm_CVPixelBufferRelease, 0 },

    /* CoreAudio / AudioToolbox */
    { "_AudioQueueNewOutput",                     (void *)cm_AudioQueueNewOutput, 0 },
    { "_AudioQueueAllocateBuffer",                (void *)cm_AudioQueueAllocateBuffer, 0 },
    { "_AudioQueueEnqueueBuffer",                 (void *)cm_AudioQueueEnqueueBuffer, 0 },
    { "_AudioQueueStart",                         (void *)cm_AudioQueueStart, 0 },
    { "_AudioQueueStop",                          (void *)cm_AudioQueueStop, 0 },
    { "_AudioQueueDispose",                       (void *)cm_AudioQueueDispose, 0 },
    { "_AudioComponentFindNext",                  (void *)cm_AudioComponentFindNext, 0 },
    { "_AudioComponentInstanceNew",               (void *)cm_AudioComponentInstanceNew, 0 },
    { "_AudioUnitInitialize",                     (void *)cm_AudioUnitInitialize, 0 },
    { "_AudioOutputUnitStart",                    (void *)cm_AudioOutputUnitStart, 0 },
    { "_AudioOutputUnitStop",                     (void *)cm_AudioOutputUnitStop, 0 },
    { "_AudioObjectGetPropertyData",              (void *)cm_AudioObjectGetPropertyData, 0 },
};

void *avfoundation_shim_resolve_symbol(const char *sym_name, int *out_is_data, const char **out_name) {
    if (!sym_name) return NULL;
    for (cm_usize i = 0; i < CM_ARRAY_LEN(g_av_exports); ++i) {
        if (strcmp(g_av_exports[i].name, sym_name) == 0) {
            if (out_is_data) *out_is_data = g_av_exports[i].is_data;
            if (out_name) *out_name = g_av_exports[i].name;
            return g_av_exports[i].ptr;
        }
    }
    return NULL;
}

static cm_id imp_avaudio_alloc(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return cm_objc_allocInstance("AVAudioPlayer", sizeof(av_audio_player_data_t));
}

/* ==================== 7. AVAssetReader & Dynamic mfreadwrite.dll IMFSourceReader ==================== */

typedef struct av_reader_data {
    cm_id   asset;
    cm_id   output;
    cm_u32  frame_idx;
    cm_u32  max_frames;
    int     status; /* 0=unknown, 1=reading, 2=completed */
    /* Live Windows Media Foundation IMFSourceReader handle (when decoding real video) */
    HMODULE hmfplat;
    HMODULE hmfread;
    void  **mf_reader;
    cm_u32  mf_w;
    cm_u32  mf_h;
    int     mf_active;
} av_reader_data_t;

static void mf_com_release(void **obj) {
    if (obj && *obj) {
        typedef ULONG (WINAPI *pfn_Rel)(void *);
        void **vt = (void **)(*obj);
        if (vt && vt[2]) ((pfn_Rel)vt[2])(obj);
    }
}

static int mf_reader_try_open(av_reader_data_t *rd, const char *path) {
    if (!rd || !path || !path[0]) return 0;
    /* Only try Media Foundation on actual media file extensions, not WAV/PNG/BMP */
    const char *dot = strrchr(path, '.');
    if (!dot) return 0;
    if (_stricmp(dot, ".mp4") != 0 && _stricmp(dot, ".mov") != 0 &&
        _stricmp(dot, ".avi") != 0 && _stricmp(dot, ".wmv") != 0 &&
        _stricmp(dot, ".mkv") != 0 && _stricmp(dot, ".m4v") != 0) {
        return 0;
    }

    HMODULE hplat = LoadLibraryA("mfplat.dll");
    HMODULE hread = LoadLibraryA("mfreadwrite.dll");
    if (!hplat || !hread) {
        if (hplat) FreeLibrary(hplat);
        if (hread) FreeLibrary(hread);
        return 0;
    }

    typedef HRESULT (WINAPI *pfn_MFStartup)(ULONG, DWORD);
    typedef HRESULT (WINAPI *pfn_MFCreateMT)(void ***);
    typedef HRESULT (WINAPI *pfn_MFCreateSR)(LPCWSTR, void *, void ***);
    pfn_MFStartup  pStartup = (pfn_MFStartup)(void *)GetProcAddress(hplat, "MFStartup");
    pfn_MFCreateMT pCreateMT = (pfn_MFCreateMT)(void *)GetProcAddress(hplat, "MFCreateMediaType");
    pfn_MFCreateSR pCreateSR = (pfn_MFCreateSR)(void *)GetProcAddress(hread, "MFCreateSourceReaderFromURL");
    if (!pStartup || !pCreateMT || !pCreateSR) {
        FreeLibrary(hread); FreeLibrary(hplat);
        return 0;
    }

    if (FAILED(pStartup(0x00020070u, 0))) {
        FreeLibrary(hread); FreeLibrary(hplat);
        return 0;
    }

    WCHAR wpath[MAX_PATH * 2];
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, MAX_PATH * 2) <= 0) {
        FreeLibrary(hread); FreeLibrary(hplat);
        return 0;
    }

    void **sr = NULL;
    if (FAILED(pCreateSR(wpath, NULL, &sr)) || !sr) {
        FreeLibrary(hread); FreeLibrary(hplat);
        return 0;
    }

    /* Request uncompressed RGB32 output on MF_SOURCE_READER_FIRST_VIDEO_STREAM (0xFFFFFFFC) */
    static const GUID g_MT_MAJOR  = { 0x48eba18eu, 0xf8c9, 0x4687, { 0xbf,0x11,0x0a,0x74,0xc9,0xf9,0x6a,0x8f } };
    static const GUID g_MT_SUB    = { 0xf7e34c9au, 0x42e8, 0x4714, { 0xb7,0x4b,0xcb,0x29,0xd7,0x2c,0x35,0xe5 } };
    static const GUID g_MT_FSIZE  = { 0x1652c33du, 0xd6b2, 0x4012, { 0xb8,0x34,0x72,0x03,0x08,0x49,0xa3,0x7d } };
    static const GUID g_VIDEO     = { 0x73646976u, 0x0000, 0x0010, { 0x80,0x00,0x00,0xaa,0x00,0x38,0x9b,0x71 } };
    static const GUID g_RGB32     = { 0x00000016u, 0x0000, 0x0010, { 0x80,0x00,0x00,0xaa,0x00,0x38,0x9b,0x71 } };

    void **mt = NULL;
    if (SUCCEEDED(pCreateMT(&mt)) && mt) {
        typedef HRESULT (WINAPI *pfn_SetGUID)(void *, const GUID *, const GUID *);
        typedef HRESULT (WINAPI *pfn_SetCurMT)(void *, DWORD, DWORD *, void *);
        typedef HRESULT (WINAPI *pfn_GetCurMT)(void *, DWORD, void ***);
        typedef HRESULT (WINAPI *pfn_GetU64)(void *, const GUID *, UINT64 *);
        void **mtvt = (void **)(*mt);
        ((pfn_SetGUID)mtvt[24])(mt, &g_MT_MAJOR, &g_VIDEO);
        ((pfn_SetGUID)mtvt[24])(mt, &g_MT_SUB,   &g_RGB32);
        void **srvt = (void **)(*sr);
        ((pfn_SetCurMT)srvt[7])(sr, 0xFFFFFFFCu, NULL, mt);
        mf_com_release(mt);

        void **cur_mt = NULL;
        if (SUCCEEDED(((pfn_GetCurMT)srvt[6])(sr, 0xFFFFFFFCu, &cur_mt)) && cur_mt) {
            UINT64 packed = 0;
            void **cmvt = (void **)(*cur_mt);
            if (SUCCEEDED(((pfn_GetU64)cmvt[8])(cur_mt, &g_MT_FSIZE, &packed)) && packed) {
                rd->mf_w = (cm_u32)(packed >> 32);
                rd->mf_h = (cm_u32)(packed & 0xFFFFFFFFu);
            }
            mf_com_release(cur_mt);
        }
    }

    rd->hmfplat = hplat;
    rd->hmfread = hread;
    rd->mf_reader = sr;
    if (rd->mf_w == 0 || rd->mf_w > 4096) rd->mf_w = 320;
    if (rd->mf_h == 0 || rd->mf_h > 4096) rd->mf_h = 180;
    rd->mf_active = 1;
    return 1;
}

static void *mf_reader_read_frame(av_reader_data_t *rd, cm_i64 *out_pts_100ns) {
    if (!rd || !rd->mf_active || !rd->mf_reader) return NULL;
    typedef HRESULT (WINAPI *pfn_ReadSample)(void *, DWORD, DWORD, DWORD *, DWORD *, LONGLONG *, void ***);
    typedef HRESULT (WINAPI *pfn_ToContig)(void *, void ***);
    typedef HRESULT (WINAPI *pfn_Lock)(void *, BYTE **, DWORD *, DWORD *);
    typedef HRESULT (WINAPI *pfn_Unlock)(void *);

    void **srvt = (void **)(*rd->mf_reader);
    DWORD stream_idx = 0, flags = 0;
    LONGLONG ts = 0;
    void **sample = NULL;
    HRESULT hr = ((pfn_ReadSample)srvt[9])(rd->mf_reader, 0xFFFFFFFCu, 0, &stream_idx, &flags, &ts, &sample);
    if (FAILED(hr) || (flags & 2u) || !sample) { /* MF_SOURCE_READERF_ENDOFSTREAM = 2 */
        if (sample) mf_com_release(sample);
        return NULL;
    }

    void *pb_out = NULL;
    void **buf = NULL;
    void **svt = (void **)(*sample);
    if (SUCCEEDED(((pfn_ToContig)svt[41])(sample, &buf)) && buf) {
        BYTE *raw = NULL;
        DWORD max_len = 0, cur_len = 0;
        void **bvt = (void **)(*buf);
        if (SUCCEEDED(((pfn_Lock)bvt[3])(buf, &raw, &max_len, &cur_len)) && raw && cur_len >= rd->mf_w * rd->mf_h * 4u) {
            if (cm_CVPixelBufferCreate(NULL, rd->mf_w, rd->mf_h, 0x42475241u, NULL, &pb_out) == 0 && pb_out) {
                cv_pixel_buffer_t *pb = (cv_pixel_buffer_t *)pb_out;
                memcpy(pb->pixels, raw, (cm_usize)rd->mf_w * rd->mf_h * 4u);
                /* Ensure opaque alpha channel on X8R8G8B8 frames */
                cm_usize np = (cm_usize)rd->mf_w * rd->mf_h;
                for (cm_usize i = 0; i < np; ++i) pb->pixels[i] |= 0xFF000000u;
            }
            ((pfn_Unlock)bvt[4])(buf);
        }
        mf_com_release(buf);
    }
    mf_com_release(sample);
    if (out_pts_100ns) *out_pts_100ns = (cm_i64)ts;
    return pb_out;
}

int cm_av_source_reader_available(void) {
    HMODULE hmfr = LoadLibraryA("mfreadwrite.dll");
    if (!hmfr) return 0;
    void *fn = (void *)GetProcAddress(hmfr, "MFCreateSourceReaderFromURL");
    FreeLibrary(hmfr);
    return (fn != NULL) ? 1 : 0;
}

static cm_id imp_avreader_withAsset(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    cm_id r = cm_objc_allocInstance("AVAssetReader", sizeof(av_reader_data_t));
    av_reader_data_t *rd = (av_reader_data_t *)cm_objc_instancePayload(r);
    if (rd) { rd->asset = (cm_id)a0; rd->max_frames = 60; rd->status = 0; }
    return r;
}
static cm_id imp_avreader_addOutput(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    av_reader_data_t *rd = (av_reader_data_t *)cm_objc_instancePayload(s);
    if (rd) {
        rd->output = (cm_id)a0;
        cm_id *owner = (cm_id *)cm_objc_instancePayload((cm_id)a0);
        if (owner) *owner = s;
    }
    return NULL;
}
static cm_id imp_avreader_start(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    av_reader_data_t *rd = (av_reader_data_t *)cm_objc_instancePayload(s);
    if (rd) {
        rd->status = 1;
        if (rd->asset) {
            av_asset_data_t *ad = (av_asset_data_t *)cm_objc_instancePayload(rd->asset);
            if (ad && ad->path[0]) mf_reader_try_open(rd, ad->path);
        }
    }
    return (cm_id)1;
}
static cm_id imp_avreader_status(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    av_reader_data_t *rd = (av_reader_data_t *)cm_objc_instancePayload(s);
    return (cm_id)(cm_usize)(rd ? rd->status : 0);
}
static cm_id imp_avtrackout_make(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return cm_objc_allocInstance("AVAssetReaderTrackOutput", sizeof(cm_id));
}
static cm_id imp_avtrackout_nextSample(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id *owner = (cm_id *)cm_objc_instancePayload(s);
    av_reader_data_t *rd = (owner && *owner) ? (av_reader_data_t *)cm_objc_instancePayload(*owner) : NULL;
    if (!rd || rd->status != 1 || rd->frame_idx >= rd->max_frames) {
        if (rd) rd->status = 2;
        return NULL;
    }

    /* Try live Windows Media Foundation IMFSourceReader video frame first */
    if (rd->mf_active) {
        cm_i64 pts100 = 0;
        void *mf_pb = mf_reader_read_frame(rd, &pts100);
        if (mf_pb) {
            void *sbuf = NULL;
            cm_CMSampleBufferCreate(NULL, mf_pb, 1, NULL, NULL, NULL, 1, 0, NULL, 0, NULL, &sbuf);
            if (sbuf) ((cm_sample_buf_t *)sbuf)->pts = cm_CMTimeMake(pts100, 10000000);
            rd->frame_idx++;
            return (cm_id)sbuf;
        }
    }

    av_player_data_t tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.asset = rd->asset;
    tmp.frame_index = rd->frame_idx;
    tmp.current_sec = (double)rd->frame_idx / 30.0;
    tmp.duration_sec = (double)rd->max_frames / 30.0;
    tmp.rate = 1.0f;
    av_render_video_frame(&tmp, 160, 90);
    void *sbuf = NULL;
    cm_CMSampleBufferCreate(NULL, tmp.pb, 1, NULL, NULL, NULL, 1, 0, NULL, 0, NULL, &sbuf);
    if (sbuf) {
        cm_sample_buf_t *sb = (cm_sample_buf_t *)sbuf;
        sb->pts = cm_CMTimeMake((cm_i64)rd->frame_idx, 30);
    }
    rd->frame_idx++;
    return (cm_id)sbuf;
}

void avfoundation_register_objc_classes(void) {
    cm_objc_registerSubclass("AVAsset", "NSObject");
    cm_objc_registerSubclass("AVURLAsset", "AVAsset");
    cm_objc_registerSubclass("AVAssetTrack", "NSObject");
    cm_objc_registerSubclass("AVAssetReader", "NSObject");
    cm_objc_registerSubclass("AVAssetReaderTrackOutput", "NSObject");
    cm_objc_registerSubclass("AVPlayerItem", "NSObject");
    cm_objc_registerSubclass("AVPlayer", "NSObject");
    cm_objc_registerSubclass("AVPlayerLayer", "CALayer");
    cm_objc_registerSubclass("AVPlayerView", "NSView");
    cm_objc_registerSubclass("AVAudioPlayer", "NSObject");
    cm_objc_registerSubclass("AVAudioEngine", "NSObject");
    cm_objc_registerSubclass("AVAudioPlayerNode", "NSObject");
    cm_objc_registerSubclass("AVAudioMixerNode", "NSObject");
    cm_objc_registerSubclass("AVAudioFormat", "NSObject");
    cm_objc_registerSubclass("AVAudioPCMBuffer", "NSObject");

    cm_objc_registerMethod("AVAsset", "assetWithURL:", imp_avasset_withURL);
    cm_objc_registerMethod("AVURLAsset", "assetWithURL:", imp_avasset_withURL);
    cm_objc_registerMethod("AVAsset", "isPlayable", imp_avasset_playable);
    cm_objc_registerMethod("AVAsset", "tracksWithMediaType:", imp_avasset_tracks);

    cm_objc_registerMethod("AVAssetReader", "assetReaderWithAsset:error:", imp_avreader_withAsset);
    cm_objc_registerMethod("AVAssetReader", "addOutput:", imp_avreader_addOutput);
    cm_objc_registerMethod("AVAssetReader", "startReading", imp_avreader_start);
    cm_objc_registerMethod("AVAssetReader", "status", imp_avreader_status);
    cm_objc_registerMethod("AVAssetReaderTrackOutput", "assetReaderTrackOutputWithTrack:outputSettings:", imp_avtrackout_make);
    cm_objc_registerMethod("AVAssetReaderTrackOutput", "copyNextSampleBuffer", imp_avtrackout_nextSample);

    cm_objc_registerMethod("AVPlayerItem", "playerItemWithAsset:", imp_avitem_withAsset);
    cm_objc_registerMethod("AVPlayerItem", "playerItemWithURL:", imp_avitem_withURL);
    cm_objc_registerMethod("AVPlayerItem", "status", imp_avitem_status);

    cm_objc_registerMethod("AVPlayer", "playerWithPlayerItem:", imp_avplayer_withItem);
    cm_objc_registerMethod("AVPlayer", "playerWithURL:", imp_avplayer_withURL);
    cm_objc_registerMethod("AVPlayer", "play", imp_avplayer_play);
    cm_objc_registerMethod("AVPlayer", "pause", imp_avplayer_pause);
    cm_objc_registerMethod("AVPlayer", "stepFrame", imp_avplayer_stepFrame);
    cm_objc_registerMethod("AVPlayer", "currentPixelBuffer", imp_avplayer_curPB);
    cm_objc_registerMethod("AVPlayer", "currentTimeMillis", imp_avplayer_curSecInt);

    cm_objc_registerMethod("AVPlayerLayer", "playerLayerWithPlayer:", imp_avlayer_withPlayer);
    cm_objc_registerMethod("AVPlayerLayer", "setPlayer:", imp_avview_setPlayer);
    cm_objc_registerMethod("AVPlayerLayer", "player", imp_avview_player);

    cm_objc_registerMethod("AVPlayerView", "setPlayer:", imp_avview_setPlayer);
    cm_objc_registerMethod("AVPlayerView", "player", imp_avview_player);

    cm_objc_registerMethod("AVAudioPlayer", "alloc", imp_avaudio_alloc);
    cm_objc_registerMethod("AVAudioPlayer", "initWithData:error:", imp_avaudio_initData);
    cm_objc_registerMethod("AVAudioPlayer", "initWithContentsOfURL:error:", imp_avaudio_initURL);
    cm_objc_registerMethod("AVAudioPlayer", "play", imp_avaudio_play);
    cm_objc_registerMethod("AVAudioPlayer", "pause", imp_avaudio_stop);
    cm_objc_registerMethod("AVAudioPlayer", "stop", imp_avaudio_stop);
    cm_objc_registerMethod("AVAudioPlayer", "isPlaying", imp_avaudio_isPlaying);
    cm_objc_registerMethod("AVAudioPlayer", "numberOfChannels", imp_avaudio_channels);
    cm_objc_registerMethod("AVAudioPlayer", "sampleRate", imp_avaudio_rate);

    cm_objc_registerMethod("AVAudioEngine", "startAndReturnError:", imp_av_noop);
    cm_objc_registerMethod("AVAudioEngine", "attachNode:", imp_av_noop);
    cm_objc_registerMethod("AVAudioEngine", "connect:to:format:", imp_av_noop);
    cm_objc_registerMethod("AVAudioPlayerNode", "play", imp_av_noop);
}
