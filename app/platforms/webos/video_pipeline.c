/* webOS video pipeline: hardware decoding through LG's NDL DirectMedia, with
 * upstream's FFmpeg pipeline as fallback.
 *
 * Upstream's implementation (platforms/common/video_pipeline.c) is compiled
 * in-place with its public functions renamed to sw_video_*; this file
 * implements video_pipeline.h on top of it (selected by cmake/platform-webos.cmake):
 *
 *  - open:   NDL available and Steam allows hardware decoding -> load NDL for
 *            the stream's codec/size; otherwise the FFmpeg pipeline as before.
 *  - submit: the H.264 access unit goes to NDL_DirectVideoPlay, which presents
 *            every accepted unit on the TV's video plane. Its ticket is
 *            completed as Displayed right there (rejected: DroppedDecodeCorrupt),
 *            so Steam's frame statistics see what the hardware shows, not the
 *            UI loop's repaint rate.
 *  - select: hands upstream's renderer the newest ticket with a pixel-less
 *            placeholder frame, so media.c recognises the first frame and the
 *            streaming state; its own completion of the already completed
 *            ticket is a no-op. gfx.c "draws" the placeholder by keeping the
 *            window transparent.
 *
 * libNDL_directmedia is loaded with dlopen, so the app still runs (in software)
 * on TVs without it. Only the webOS 5+ API (v2) is used.
 */
#define sl_video_create sw_video_create
#define sl_video_cancel_formats sw_video_cancel_formats
#define sl_video_process_formats sw_video_process_formats
#define sl_video_formats_pending sw_video_formats_pending
#define sl_video_open sw_video_open
#define sl_video_open_ex sw_video_open_ex
#define sl_video_has_hardware_context sw_video_has_hardware_context
#define sl_video_close sw_video_close
#define sl_video_stop sw_video_stop
#define sl_video_discard_buffers sw_video_discard_buffers
#define sl_video_is_current sw_video_is_current
#define sl_video_submit sw_video_submit
#define sl_video_flush sw_video_flush
#define sl_video_wait sw_video_wait
#define sl_video_select sw_video_select
#define sl_video_selection_complete sw_video_selection_complete
#define sl_video_selection_release sw_video_selection_release
#define sl_video_take sw_video_take
#define sl_video_frame_complete sw_video_frame_complete
#define sl_video_reap sw_video_reap
#define sl_video_clean sw_video_clean
#define sl_video_destroy sw_video_destroy
#define sl_video_hold_mapping sw_video_hold_mapping
#define sl_video_release_mapping sw_video_release_mapping
#define sl_video_freeze sw_video_freeze
#define sl_video_thaw sw_video_thaw
#define sl_video_read_counters sw_video_read_counters
#define sl_video_publications sw_video_publications
#include "../common/video_pipeline.c"
#undef sl_video_create
#undef sl_video_cancel_formats
#undef sl_video_process_formats
#undef sl_video_formats_pending
#undef sl_video_open
#undef sl_video_open_ex
#undef sl_video_has_hardware_context
#undef sl_video_close
#undef sl_video_stop
#undef sl_video_discard_buffers
#undef sl_video_is_current
#undef sl_video_submit
#undef sl_video_flush
#undef sl_video_wait
#undef sl_video_select
#undef sl_video_selection_complete
#undef sl_video_selection_release
#undef sl_video_take
#undef sl_video_frame_complete
#undef sl_video_reap
#undef sl_video_clean
#undef sl_video_destroy
#undef sl_video_hold_mapping
#undef sl_video_release_mapping
#undef sl_video_freeze
#undef sl_video_thaw
#undef sl_video_read_counters
#undef sl_video_publications

#include "h264_repeat.h"
#include "h264_sps.h"
#include "webos_video.h"
#include <dlfcn.h>
#include <stdatomic.h>

/* ---- NDL DirectMedia v2 (webOS 5+), layout as in libndl-media's
 *      NDL_directmedia_types.h (struct NDL_DIRECTMEDIA_DATA_INFO). ---- */
enum { NDL_VIDEO_H264 = 1 };
typedef struct ndl_media_info {
    struct {
        int width, height, type, unknown1;
    } video;
    union {
        int type;
        char padding[32];
    } audio;
} ndl_media_info;
typedef void (*ndl_load_callback)(int, long long, const char *);

static struct {
    pthread_once_t once;
    bool available;
    int (*init)(const char *app_id, void *released);
    int (*quit)(void);
    int (*load)(ndl_media_info *, ndl_load_callback);
    int (*unload)(void);
    int (*play)(void *, unsigned int, long long);
    const char *(*error)(void);
    /* Optional (statistics only); not every release exports it. */
    int (*buffer_length)(int *);
} ndl = {.once = PTHREAD_ONCE_INIT};

/* Lifecycle notes only (never per frame); stderr ends up in the app log. */
static void hw_note(const char *message) {
    fprintf(stderr, "[nsteamlink] video: %s\n", message);
}

static void ndl_resolve(void) {
    const char *off = getenv("NSL_WEBOS_SOFTWARE_VIDEO");
    const char *app = getenv("APPID");
    if ((off && *off == '1') || !app || !*app)
        return;
    void *lib = dlopen("libNDL_directmedia.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!lib)
        lib = dlopen("libNDL_directmedia.so", RTLD_NOW | RTLD_LOCAL);
    if (!lib)
        return;
    *(void **)&ndl.init = dlsym(lib, "NDL_DirectMediaInit");
    *(void **)&ndl.quit = dlsym(lib, "NDL_DirectMediaQuit");
    *(void **)&ndl.load = dlsym(lib, "NDL_DirectMediaLoad");
    *(void **)&ndl.unload = dlsym(lib, "NDL_DirectMediaUnload");
    *(void **)&ndl.play = dlsym(lib, "NDL_DirectVideoPlay");
    *(void **)&ndl.error = dlsym(lib, "NDL_DirectMediaGetError");
    *(void **)&ndl.buffer_length = dlsym(lib, "NDL_DirectVideoGetRenderBufferLength");
    ndl.available = ndl.init && ndl.quit && ndl.load && ndl.unload && ndl.play && ndl.error;
    if (!ndl.available)
        dlclose(lib);
}

static void ndl_report(void) {
    const char *off = getenv("NSL_WEBOS_SOFTWARE_VIDEO");
    if (ndl.available)
        hw_note("NDL DirectMedia available");
    else if (off && *off == '1')
        hw_note("NDL disabled by NSL_WEBOS_SOFTWARE_VIDEO=1");
    else if (!getenv("APPID") || !*getenv("APPID"))
        hw_note("NDL unavailable: APPID not set");
    else
        hw_note("NDL unavailable: libNDL_directmedia not loadable");
}

static pthread_once_t ndl_report_once = PTHREAD_ONCE_INIT;
bool nsl_webos_ndl_available(void) {
    pthread_once(&ndl.once, ndl_resolve);
    pthread_once(&ndl_report_once, ndl_report);
    return ndl.available;
}

/* Hardware stream state. `lock` serializes NDL calls and the fields below. */
static pthread_mutex_t hw_lock = PTHREAD_MUTEX_INITIALIZER;
static bool hw_initialized, hw_loaded, hw_frozen;
static sl_video_key hw_key;
static uint64_t hw_loaded_us;
/* NSL_WEBOS_VIDEO_STATS=1 logs one line per second: rate, bitrate, NDL render
 * buffer (pictures waiting for display, i.e. decoder-side delay), the largest
 * gap between two arriving access units and the NDL_DirectVideoPlay time. Long
 * gaps with short play calls mean frames already arrive unevenly (network or
 * host); on a webOS 7.5 TV this exposed periodic Wi-Fi stalls. */
static bool hw_stats;
/* SPS low-delay fix (h264_sps.h): reported once per stream. */
static bool hw_sps_reported;
/* Feed buffer for the SPS fix, reused under hw_lock. */
static unsigned char *hw_feed;
static size_t hw_feed_capacity;
static uint64_t hw_stats_at, hw_stats_frames, hw_stats_bytes;
static uint64_t hw_prev_arrival_us, hw_gap_max_us, hw_play_max_us, hw_play_total_us;
static int hw_buffer_peak;
/* Repeat pictures (h264_repeat.h): NDL shows a picture only once the next one
 * arrives, and Steam sends nothing while the host screen is static. After
 * NSL_WEBOS_REPEAT_MS (default 40, 0 = off) without a new access unit, a
 * skipped-macroblock copy of the last picture is sent once, which pushes the
 * held picture onto the screen. A thread waits for that pause; it is started
 * with the first stream and then idles while nothing is loaded. */
#define HW_REPEAT_BUFFER (256 * 1024)
static nsl_h264_repeat *hw_repeat;
static unsigned hw_repeat_ms;
static bool hw_repeat_pending, hw_repeat_thread_started, hw_repeat_reported;
static uint64_t hw_last_play_us;
static unsigned long hw_repeats, hw_stats_repeats;
static unsigned char *hw_repeat_buffer;
static pthread_t hw_repeat_thread;
static pthread_cond_t hw_repeat_cond;

#define HW_QUEUE 8
typedef struct hw_job {
    IHS_FrameTicket *ticket;
    uint32_t media_timestamp;
} hw_job;
static hw_job hw_queue[HW_QUEUE];
static unsigned hw_queued;
static sl_video_frame *hw_frame; /* owner reference; media.c may hold more */
static int hw_placeholder_tag;
/* ihslib accepts Displayed only with a presentation serial (it validates,
 * does not interpret it); NDL presents each accepted unit, so count them. */
static uint64_t hw_serial, hw_last_shown_us;
static sl_video_counters hw_counters;
static atomic_bool hw_plane;

bool nsl_webos_video_plane_active(void) {
    return atomic_load(&hw_plane);
}

static void hw_log(const char *what) {
    const char *error = ndl.error ? ndl.error() : NULL;
    fprintf(stderr, "[nsteamlink] NDL %s failed: %s\n", what, error ? error : "?");
}

static void hw_load_callback(int type, long long value, const char *text) {
    (void)type;
    (void)value;
    (void)text;
}

bool nsl_webos_video_placeholder(const sl_video_frame *frame) {
    return frame && frame->domain == &hw_placeholder_tag;
}

static void hw_frame_finalize(void *context) {
    sl_video_frame *frame = context;
    av_frame_free(&frame->pixels);
    free(frame);
}

/* hw_lock held. Pixel-less frame carrying the stream's size for layout. */
static bool hw_frame_create(sl_video_key key, unsigned width, unsigned height) {
    sl_video_frame *frame = calloc(1, sizeof(*frame));
    AVFrame *pixels = frame ? av_frame_alloc() : NULL;
    if (!pixels) {
        free(frame);
        return false;
    }
    pixels->width = (int)width;
    pixels->height = (int)height;
    pixels->format = AV_PIX_FMT_NONE;
    frame->pixels = pixels;
    frame->key = key;
    frame->domain = &hw_placeholder_tag;
    sl_resource_init(&frame->ref, hw_frame_finalize, frame);
    hw_frame = frame;
    return true;
}

/* hw_lock held: pending tickets never reached the renderer. */
static unsigned hw_drain(hw_job *out) {
    unsigned n = hw_queued;
    memcpy(out, hw_queue, n * sizeof(*out));
    hw_queued = 0;
    return n;
}
static void hw_retire(hw_job *jobs, unsigned n, IHS_VideoFrameResult result) {
    for (unsigned i = 0; i < n; ++i) {
        dropped(jobs[i].ticket, result);
        IHS_FrameTicketRelease(jobs[i].ticket);
    }
}

/* hw_lock held: sends the repeat picture once the stream has paused. */
static void *hw_repeat_main(void *unused) {
    (void)unused;
    pthread_mutex_lock(&hw_lock);
    for (;;) {
        if (!hw_loaded || hw_frozen || !hw_repeat_pending || !hw_repeat_ms) {
            pthread_cond_wait(&hw_repeat_cond, &hw_lock);
            continue;
        }
        uint64_t due = hw_last_play_us + hw_repeat_ms * 1000ull, now = now_us();
        if (now < due) {
            struct timespec until;
            clock_gettime(CLOCK_MONOTONIC, &until);
            uint64_t ns = (uint64_t)until.tv_nsec + (due - now) * 1000ull;
            until.tv_sec += (time_t)(ns / 1000000000ull);
            until.tv_nsec = (long)(ns % 1000000000ull);
            pthread_cond_timedwait(&hw_repeat_cond, &hw_lock, &until);
            continue;
        }
        hw_repeat_pending = false;
        size_t n = nsl_h264_repeat_build(hw_repeat, hw_repeat_buffer, HW_REPEAT_BUFFER);
        if (!n) {
            if (!hw_repeat_reported) {
                hw_repeat_reported = true;
                char note[128];
                snprintf(note, sizeof(note), "repeat picture not possible: %s",
                         nsl_h264_repeat_reason(hw_repeat));
                hw_note(note);
            }
            continue;
        }
        long long pts = (long long)((now - hw_loaded_us) / 1000);
        if (ndl.play(hw_repeat_buffer, (unsigned int)n, pts) != 0) {
            hw_log("repeat play");
            continue;
        }
        ++hw_repeats;
        ++hw_stats_repeats;
        if (!hw_repeat_reported) {
            hw_repeat_reported = true;
            char note[128];
            snprintf(note, sizeof(note),
                     "repeat picture sent after a %u ms pause (%zu bytes); "
                     "later ones are counted in the stats line", hw_repeat_ms, n);
            hw_note(note);
        }
    }
    return NULL;
}

/* hw_lock held; on each load. */
static void hw_repeat_setup(void) {
    const char *ms = getenv("NSL_WEBOS_REPEAT_MS");
    hw_repeat_ms = ms && *ms ? (unsigned)strtoul(ms, NULL, 10) : 40;
    hw_repeat_pending = hw_repeat_reported = false;
    hw_repeats = hw_stats_repeats = 0;
    if (!hw_repeat_ms) {
        hw_note("repeat pictures off");
        return;
    }
    nsl_h264_repeat_destroy(hw_repeat);
    hw_repeat = nsl_h264_repeat_create();
    if (!hw_repeat_buffer)
        hw_repeat_buffer = malloc(HW_REPEAT_BUFFER);
    if (!hw_repeat_thread_started && hw_repeat && hw_repeat_buffer) {
        pthread_condattr_t attr;
        pthread_condattr_init(&attr);
        pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
        pthread_cond_init(&hw_repeat_cond, &attr);
        pthread_condattr_destroy(&attr);
        hw_repeat_thread_started = pthread_create(&hw_repeat_thread, NULL, hw_repeat_main, NULL) == 0;
        if (hw_repeat_thread_started)
            pthread_detach(hw_repeat_thread);
    }
    if (!hw_repeat_thread_started || !hw_repeat || !hw_repeat_buffer) {
        hw_repeat_ms = 0;
        hw_note("repeat pictures unavailable");
    }
}

/* hw_lock held. */
static void hw_unload(void) {
    if (hw_loaded) {
        ndl.unload();
        hw_note("NDL unloaded");
    }
    hw_loaded = false;
    hw_repeat_pending = false;
    if (hw_frame) {
        sl_resource_release(&hw_frame->ref);
        hw_frame = NULL;
    }
    atomic_store(&hw_plane, false);
}

/* hw_lock held. */
static bool hw_load(sl_video_key key, unsigned width, unsigned height) {
    hw_unload();
    if (!hw_initialized) {
        if (ndl.init(getenv("APPID"), NULL) != 0) {
            hw_log("init");
            return false;
        }
        hw_initialized = true;
        hw_note("NDL initialized");
    }
    if (!hw_frame_create(key, width, height))
        return false;
    ndl_media_info info;
    memset(&info, 0, sizeof(info));
    info.video.type = NDL_VIDEO_H264;
    info.video.width = (int)width;
    info.video.height = (int)height;
    /* No audio: Opus stays on the software path (SDL). */
    if (ndl.load(&info, hw_load_callback) != 0) {
        hw_log("load");
        sl_resource_release(&hw_frame->ref);
        hw_frame = NULL;
        return false;
    }
    char note[96];
    snprintf(note, sizeof(note), "NDL loaded: H.264 %ux%u, audio stays in software", width, height);
    hw_note(note);
    hw_loaded = true;
    hw_key = key;
    hw_loaded_us = now_us();
    memset(&hw_counters, 0, sizeof(hw_counters));
    const char *stats = getenv("NSL_WEBOS_VIDEO_STATS");
    hw_stats = stats && *stats == '1';
    hw_stats_at = hw_loaded_us;
    hw_stats_frames = hw_stats_bytes = 0;
    hw_buffer_peak = 0;
    hw_prev_arrival_us = hw_gap_max_us = hw_play_max_us = hw_play_total_us = 0;
    hw_serial = hw_last_shown_us = 0;
    hw_sps_reported = false;
    hw_repeat_setup();
    atomic_store(&hw_plane, true);
    return true;
}

static bool hw_current(sl_video_key key) {
    pthread_mutex_lock(&hw_lock);
    bool current = hw_loaded && same(hw_key, key);
    pthread_mutex_unlock(&hw_lock);
    return current;
}

/* hw_lock held; after each accepted access unit. */
static void hw_statistics(uint64_t begin, uint64_t now, size_t size) {
    if (!hw_stats)
        return;
    if (hw_prev_arrival_us && begin - hw_prev_arrival_us > hw_gap_max_us)
        hw_gap_max_us = begin - hw_prev_arrival_us;
    hw_prev_arrival_us = begin;
    if (now - begin > hw_play_max_us)
        hw_play_max_us = now - begin;
    hw_play_total_us += now - begin;
    int length = -1;
    if (ndl.buffer_length && ndl.buffer_length(&length) != 0)
        length = -1;
    if (length > hw_buffer_peak)
        hw_buffer_peak = length;
    ++hw_stats_frames;
    hw_stats_bytes += size;
    if (now - hw_stats_at < 1000000)
        return;
    char line[256];
    double seconds = (now - hw_stats_at) / 1e6;
    snprintf(line, sizeof(line),
             "stats: %.1f fps, %.1f Mbit/s, render buffer now %d peak %d, "
             "arrival gap max %.1f ms, NDL play avg %.2f max %.1f ms, repeats %lu",
             hw_stats_frames / seconds, hw_stats_bytes * 8 / seconds / 1e6, length,
             hw_buffer_peak, hw_gap_max_us / 1000.0,
             hw_play_total_us / 1000.0 / hw_stats_frames, hw_play_max_us / 1000.0,
             hw_stats_repeats);
    hw_note(line);
    hw_stats_at = now;
    hw_stats_frames = hw_stats_bytes = 0;
    hw_buffer_peak = 0;
    hw_gap_max_us = hw_play_max_us = hw_play_total_us = 0;
    hw_stats_repeats = 0;
}

/* ---- video_pipeline.h ---- */

sl_video_pipeline *sl_video_create(void) {
    return sw_video_create();
}

sl_video_open_result sl_video_open_ex(sl_video_pipeline *p, sl_video_key key,
                                      const sl_video_config *config) {
    if (config && config->hardware && nsl_webos_ndl_available()) {
        hw_job old[HW_QUEUE];
        pthread_mutex_lock(&hw_lock);
        unsigned n = hw_drain(old);
        bool loaded = hw_load(key, config->width, config->height);
        pthread_mutex_unlock(&hw_lock);
        hw_retire(old, n, IHS_VideoFrameResultDroppedReset);
        if (loaded) {
            if (config->info)
                config->info(config->info_context, "webOS NDL hardware decoding", 0);
            return SL_VIDEO_OPEN_READY;
        }
        hw_note("NDL load failed, using FFmpeg software decoding");
    } else if (config && !config->hardware) {
        hw_note("host disabled hardware decoding, using FFmpeg software decoding");
    } else {
        hw_note("using FFmpeg software decoding");
    }
    return sw_video_open_ex(p, key, config);
}

bool sl_video_open(sl_video_pipeline *p, sl_video_key key, const sl_video_config *config) {
    return sl_video_open_ex(p, key, config) == SL_VIDEO_OPEN_READY;
}

bool sl_video_has_hardware_context(sl_video_pipeline *p, sl_video_key key) {
    return hw_current(key) || sw_video_has_hardware_context(p, key);
}

sl_video_submit_result sl_video_submit(sl_video_pipeline *p, sl_video_key key,
                                       const unsigned char *data, size_t size,
                                       IHS_FrameTicket *ticket, bool *taken, bool keyframe,
                                       sl_video_feedback_fn feedback, sl_video_info_fn info,
                                       void *feedback_context) {
    pthread_mutex_lock(&hw_lock);
    if (!hw_loaded || !same(hw_key, key)) {
        pthread_mutex_unlock(&hw_lock);
        return sw_video_submit(p, key, data, size, ticket, taken, keyframe, feedback, info,
                               feedback_context);
    }
    *taken = false;
    if ((size && !data) || size > MAX_PACKET || !ticket) {
        pthread_mutex_unlock(&hw_lock);
        return SL_VIDEO_SUBMIT_ERROR;
    }
    IHS_FrameIdentity identity = IHS_FrameTicketIdentity(ticket);
    if (identity.sessionId != key.session || identity.epoch != key.epoch) {
        pthread_mutex_unlock(&hw_lock);
        return SL_VIDEO_SUBMIT_ERROR;
    }
    if (hw_frozen) {
        /* Local shutdown, as upstream: a cancelled submission, not a failure. */
        pthread_mutex_unlock(&hw_lock);
        dropped(ticket, IHS_VideoFrameResultDroppedReset);
        return SL_VIDEO_SUBMIT_OK;
    }
    IHS_FrameTicketVideoDecodeStage(ticket, false);
    uint64_t begin = now_us();
    long long pts = (long long)((begin - hw_loaded_us) / 1000); /* as ss4s: ms since load */
    const unsigned char *feed = data;
    size_t feed_size = size;
    size_t need = size + 64;
    if (need > hw_feed_capacity) {
        unsigned char *grown = realloc(hw_feed, need);
        if (grown) {
            hw_feed = grown;
            hw_feed_capacity = need;
        }
    }
    bool buffered = hw_feed && hw_feed_capacity >= need;
    if (buffered && size && nsl_h264_has_sps(data, size)) {
        size_t fixed_size = 0;
        nsl_sps_info sps = {0};
        nsl_sps_result r = nsl_h264_sps_rewrite(data, size, hw_feed, hw_feed_capacity,
                                                &fixed_size, NSL_SPS_LOW_DELAY, &sps);
        if (r == NSL_SPS_REWRITTEN) {
            feed = hw_feed;
            feed_size = fixed_size;
        }
        if (!hw_sps_reported && r != NSL_SPS_NONE) {
            hw_sps_reported = true;
            char note[128];
            if (r == NSL_SPS_REWRITTEN && sps.had_restriction)
                snprintf(note, sizeof(note),
                         "SPS low-delay: max_dec_frame_buffering %u -> %u (reorder 0, refs %u)",
                         sps.dec_buffering, sps.written_dec_buffering, sps.num_ref_frames);
            else if (r == NSL_SPS_REWRITTEN)
                snprintf(note, sizeof(note),
                         "SPS low-delay: added bitstream_restriction (reorder 0, dpb %u)%s",
                         sps.written_dec_buffering, sps.had_vui ? "" : " with VUI");
            else if (r == NSL_SPS_UNCHANGED)
                snprintf(note, sizeof(note),
                         "SPS low-delay: stream already declares reorder %u, dpb %u, refs %u",
                         sps.reorder, sps.dec_buffering, sps.num_ref_frames);
            else
                snprintf(note, sizeof(note), "SPS low-delay: SPS not understood, passed unchanged");
            hw_note(note);
        }
    }
    int played = feed_size ? ndl.play((void *)feed, (unsigned int)feed_size, pts) : 0;
    uint64_t end = now_us();
    IHS_FrameTicketVideoDecodeStage(ticket, true);
    if (played == 0)
        hw_statistics(begin, end, size);
    if (played == 0 && hw_repeat_ms) {
        nsl_h264_repeat_observe(hw_repeat, feed, feed_size);
        hw_last_play_us = end;
        hw_repeat_pending = true;
        pthread_cond_signal(&hw_repeat_cond);
    }
    hw_job late = {0};
    if (played == 0 && IHS_FrameTicketRetain(ticket)) {
        if (!hw_counters.decoded)
            hw_note("first frame handed to NDL");
        ++hw_counters.decoded;
        ++hw_counters.submits;
        hw_counters.submit_bytes += size;
        uint32_t us = (uint32_t)(end - begin);
        hw_counters.decode_total_us += us;
        if (us > hw_counters.decode_max_us)
            hw_counters.decode_max_us = us;
        if (hw_queued == HW_QUEUE) { /* renderer stalled: oldest is late */
            late = hw_queue[0];
            memmove(hw_queue, hw_queue + 1, (HW_QUEUE - 1) * sizeof(*hw_queue));
            --hw_queued;
            ++hw_counters.replaced;
        }
        IHS_FrameOutcome shown = {.result = IHS_VideoFrameResultDisplayed, .completionUs = end,
                                  .presentationSerial = ++hw_serial};
        if (hw_last_shown_us) {
            shown.hasPresentationInterval = true;
            shown.presentationIntervalUs = end - hw_last_shown_us;
        }
        hw_last_shown_us = end;
        IHS_FrameTicketComplete(ticket, &shown);
        hw_job job = {.ticket = ticket};
        if (!IHS_FrameTicketVideoTimestamp(ticket, &job.media_timestamp))
            job.media_timestamp = 0;
        hw_queue[hw_queued++] = job;
        *taken = true;
    } else if (played == 0) {
        played = -1; /* could not keep the ticket */
    }
    pthread_mutex_unlock(&hw_lock);
    if (late.ticket)
        hw_retire(&late, 1, IHS_VideoFrameResultDroppedLate);
    if (played != 0) {
        hw_log("video play");
        dropped(ticket, IHS_VideoFrameResultDroppedDecodeCorrupt);
        /* Ask the host for a fresh keyframe, as for a corrupt software decode. */
        if (feedback)
            feedback(feedback_context, SL_VIDEO_SUBMIT_CORRUPT);
        return SL_VIDEO_SUBMIT_CORRUPT;
    }
    /* Like upstream, success sends no decode feedback; the renderer completes
     * the ticket at presentation. */
    return SL_VIDEO_SUBMIT_OK;
}

void sl_video_stop(sl_video_pipeline *p, sl_video_key key) {
    pthread_mutex_lock(&hw_lock);
    if (hw_loaded && same(hw_key, key)) {
        hw_job old[HW_QUEUE];
        unsigned n = hw_drain(old);
        hw_unload();
        pthread_mutex_unlock(&hw_lock);
        hw_retire(old, n, IHS_VideoFrameResultDroppedReset);
        return;
    }
    pthread_mutex_unlock(&hw_lock);
    sw_video_stop(p, key);
}

void sl_video_close(sl_video_pipeline *p, sl_video_key key) {
    if (!hw_current(key))
        sw_video_close(p, key); /* hardware: NDL keeps showing its last frame */
}

void sl_video_discard_buffers(sl_video_pipeline *p, sl_video_key key) {
    if (!hw_current(key))
        sw_video_discard_buffers(p, key);
}

bool sl_video_is_current(sl_video_pipeline *p, sl_video_key key) {
    return hw_current(key) || sw_video_is_current(p, key);
}

bool sl_video_flush(sl_video_pipeline *p, sl_video_key key) {
    return hw_current(key) || sw_video_flush(p, key);
}

void sl_video_cancel_formats(sl_video_pipeline *p, sl_video_key key, bool restarting) {
    sw_video_cancel_formats(p, key, restarting);
}

void sl_video_process_formats(sl_video_pipeline *p, sl_video_key key, sl_video_info_fn info,
                              void *context) {
    sw_video_process_formats(p, key, info, context);
}

bool sl_video_formats_pending(sl_video_pipeline *p) {
    return sw_video_formats_pending(p);
}

void sl_video_freeze(sl_video_pipeline *p) {
    hw_job old[HW_QUEUE];
    pthread_mutex_lock(&hw_lock);
    hw_frozen = true;
    unsigned n = hw_drain(old);
    pthread_mutex_unlock(&hw_lock);
    hw_retire(old, n, IHS_VideoFrameResultDroppedReset);
    sw_video_freeze(p);
}

void sl_video_thaw(sl_video_pipeline *p) {
    pthread_mutex_lock(&hw_lock);
    hw_frozen = false;
    pthread_mutex_unlock(&hw_lock);
    sw_video_thaw(p);
}

bool sl_video_read_counters(sl_video_pipeline *p, sl_video_key key, sl_video_counters *out) {
    pthread_mutex_lock(&hw_lock);
    if (hw_loaded && same(hw_key, key)) {
        *out = hw_counters;
        pthread_mutex_unlock(&hw_lock);
        return true;
    }
    pthread_mutex_unlock(&hw_lock);
    return sw_video_read_counters(p, key, out);
}

bool sl_video_destroy(sl_video_pipeline *p) {
    if (!sw_video_destroy(p))
        return false;
    hw_job old[HW_QUEUE];
    pthread_mutex_lock(&hw_lock);
    unsigned n = hw_drain(old);
    hw_unload();
    if (hw_initialized)
        ndl.quit();
    hw_initialized = false;
    free(hw_feed);
    hw_feed = NULL;
    hw_feed_capacity = 0;
    nsl_h264_repeat_destroy(hw_repeat); /* the thread only uses it while loaded */
    hw_repeat = NULL;
    pthread_mutex_unlock(&hw_lock);
    hw_retire(old, n, IHS_VideoFrameResultDroppedReset);
    return true;
}

/* Hardware mode: the newest queued ticket with the placeholder frame; older
 * ones were overtaken before a repaint (upstream: DroppedLate). */
int32_t sl_video_wait(sl_video_pipeline *p) {
    pthread_mutex_lock(&hw_lock);
    if (hw_loaded) {
        int32_t wait = hw_queued ? 0 : -1;
        pthread_mutex_unlock(&hw_lock);
        return wait;
    }
    pthread_mutex_unlock(&hw_lock);
    return sw_video_wait(p);
}
bool sl_video_select(sl_video_pipeline *p, sl_video_selection *out) {
    hw_job late[HW_QUEUE];
    unsigned n = 0;
    pthread_mutex_lock(&hw_lock);
    if (!hw_loaded) {
        pthread_mutex_unlock(&hw_lock);
        return sw_video_select(p, out);
    }
    *out = (sl_video_selection){0};
    if (hw_queued && !hw_frozen && hw_frame && sl_resource_retain(&hw_frame->ref)) {
        n = hw_queued - 1;
        memcpy(late, hw_queue, n * sizeof(*late));
        hw_job newest = hw_queue[n];
        hw_queued = 0;
        hw_counters.replaced += n;
        out->frame = hw_frame;
        out->ticket = newest.ticket;
        out->key = hw_key;
        out->media_timestamp = newest.media_timestamp;
    }
    pthread_mutex_unlock(&hw_lock);
    hw_retire(late, n, IHS_VideoFrameResultDroppedLate);
    return out->ticket != NULL;
}
void sl_video_selection_complete(sl_video_selection *s, const IHS_FrameOutcome *outcome) {
    sw_video_selection_complete(s, outcome);
}
void sl_video_selection_release(sl_video_selection *s) {
    sw_video_selection_release(s);
}
sl_video_frame *sl_video_take(sl_video_pipeline *p) {
    return sw_video_take(p);
}
void sl_video_frame_complete(sl_video_frame *frame, const IHS_FrameOutcome *outcome) {
    sw_video_frame_complete(frame, outcome);
}
void sl_video_reap(sl_video_pipeline *p) {
    sw_video_reap(p);
}
bool sl_video_clean(sl_video_pipeline *p) {
    return sw_video_clean(p);
}
void *sl_video_hold_mapping(sl_video_frame *frame) {
    return sw_video_hold_mapping(frame);
}
void sl_video_release_mapping(void *cookie) {
    sw_video_release_mapping(cookie);
}
bool sl_video_publications(sl_video_pipeline *p, sl_video_key previous, uint64_t after,
                           sl_publication_snapshot *out) {
    return sw_video_publications(p, previous, after, out);
}
