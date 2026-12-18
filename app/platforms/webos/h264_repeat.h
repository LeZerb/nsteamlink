#pragma once
/* "Repeat" pictures for H.264 hardware decoders that hold the last picture.
 *
 * LG's NDL decoder shows a picture only once the next one arrives. Steam sends
 * nothing while the host screen is static, so the last picture before a pause
 * (a splash screen, a menu after a click) stays inside the decoder until the
 * next change. A P picture whose macroblocks are all skipped reproduces its
 * reference exactly; sent after a pause it pushes the held picture out and is
 * itself an identical copy.
 *
 * The picture is non-reference (nal_ref_idc 0) with frame_num one above the
 * last reference picture and a picture order count just after it, so the
 * real stream that follows decodes exactly as without it: reference lists,
 * frame_num and POC derivation only look at reference pictures. It uses one
 * reference (the last picture, which must itself be a reference picture),
 * no weighting effect, deblocking off where the PPS allows it (skipped
 * macroblocks with zero motion are not filtered anyway), CAVLC or CABAC as the
 * PPS says.
 *
 * Unsupported (nsl_h264_repeat_build returns 0): interlaced/MBAFF streams,
 * slice groups, separate colour planes, and a last picture that was not a
 * reference picture. */
#include <stddef.h>
#include <stdint.h>

typedef struct nsl_h264_repeat nsl_h264_repeat;

nsl_h264_repeat *nsl_h264_repeat_create(void);
void nsl_h264_repeat_destroy(nsl_h264_repeat *);

/* Learn SPS/PPS and the picture from an Annex B access unit exactly as it is
 * fed to the decoder. */
void nsl_h264_repeat_observe(nsl_h264_repeat *, const uint8_t *au, size_t size);

/* Build the repeat picture (start code + one slice NAL) for the last observed
 * picture into `out`. Returns its size, or 0 when not possible or already
 * built for this picture (a second copy would not show anything new). */
size_t nsl_h264_repeat_build(nsl_h264_repeat *, uint8_t *out, size_t capacity);

/* Why the last build returned 0 (static string), or NULL. */
const char *nsl_h264_repeat_reason(const nsl_h264_repeat *);
