#pragma once
/* H.264 SPS low-delay fix for hardware decoders (webOS NDL).
 *
 * Without VUI bitstream_restriction a decoder must assume pictures may be
 * reordered and holds decoded pictures back until more arrive. Steam sends no
 * frames while the host screen is static, so the last picture (a splash
 * screen, a menu) would stay inside the decoder. Like Moonlight, the SPS is
 * given bitstream_restriction with max_num_reorder_frames = 0 and
 * max_dec_frame_buffering = max_num_ref_frames. Steam's encoders use no
 * B-frames, so this states what the stream already is. Some hardware decoders
 * size their output delay by max_dec_frame_buffering rather than by
 * max_num_reorder_frames, so a restriction with reorder 0 but a larger
 * buffering value is tightened to max_num_ref_frames as well (other values
 * kept). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum nsl_sps_mode {
    NSL_SPS_LOW_DELAY,         /* add bitstream_restriction where it is missing */
    NSL_SPS_STRIP_RESTRICTION, /* tests: remove bitstream_restriction */
    NSL_SPS_STRIP_VUI,         /* tests: remove the whole VUI */
    NSL_SPS_TEST_LARGE_DPB,    /* tests: restriction with reorder 0, max_dec_frame_buffering 16 */
} nsl_sps_mode;

typedef enum nsl_sps_result {
    NSL_SPS_NONE,      /* no SPS in the access unit */
    NSL_SPS_UNCHANGED, /* SPS already low-delay (or reorders: left as is) */
    NSL_SPS_REWRITTEN,
    NSL_SPS_FAILED, /* malformed SPS or output too small: use the input */
} nsl_sps_result;

typedef struct nsl_sps_info {
    bool had_vui, had_restriction;
    uint32_t reorder, dec_buffering, num_ref_frames;
    uint32_t written_dec_buffering; /* value written when rewritten */
} nsl_sps_info;

/* Rewrites every SPS NAL of an Annex B access unit into `out` (capacity of at
 * least size + 64 is always enough). Other NAL units are copied unchanged.
 * Returns the result; on NSL_SPS_REWRITTEN *out_size is set. `info`
 * (optional) describes the last SPS seen. */
nsl_sps_result nsl_h264_sps_rewrite(const uint8_t *in, size_t size, uint8_t *out, size_t capacity,
                                    size_t *out_size, nsl_sps_mode mode, nsl_sps_info *info);

/* Cheap check: does the access unit contain an SPS NAL? */
bool nsl_h264_has_sps(const uint8_t *data, size_t size);
