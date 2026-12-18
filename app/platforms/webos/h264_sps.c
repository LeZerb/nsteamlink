/* H.264 SPS low-delay fix, see h264_sps.h.
 *
 * The SPS is parsed up to the VUI (ITU-T H.264 7.3.2.1.1 / E.1.1). Everything
 * before the point that changes is copied bit for bit, so fields this code
 * does not interpret (scaling lists, HRD values, ...) are preserved exactly. */
#include "h264_sps.h"
#include "h264_bits.h"
#include <stdlib.h>
#include <string.h>

#define MAX_RBSP 4096 /* an SPS is a few dozen bytes; scaling lists add some */

static void skip_hrd(reader *r) {
    uint32_t cpb_cnt = read_ue(r) + 1;
    if (cpb_cnt > 32) {
        r->error = true;
        return;
    }
    read_bits(r, 8); /* bit_rate_scale, cpb_size_scale */
    for (uint32_t i = 0; i < cpb_cnt && !r->error; ++i) {
        read_ue(r);
        read_ue(r);
        read_bits(r, 1);
    }
    read_bits(r, 20); /* four 5-bit lengths */
}

/* One SPS NAL (header byte included, escaped) -> out. */
static nsl_sps_result rewrite_sps(const uint8_t *nal, size_t size, uint8_t *out, size_t capacity,
                                  size_t *out_size, nsl_sps_mode mode, nsl_sps_info *info) {
    if (size + 1 > MAX_RBSP)
        return NSL_SPS_FAILED;
    uint8_t rbsp[MAX_RBSP];
    size_t rbsp_size = unescape(nal, size, rbsp);
    /* Payload ends at the rbsp_stop_one_bit: drop trailing zero bytes, then
     * find the last 1 bit. */
    while (rbsp_size && rbsp[rbsp_size - 1] == 0)
        --rbsp_size;
    if (!rbsp_size)
        return NSL_SPS_FAILED;
    size_t bits = rbsp_size * 8;
    uint8_t last = rbsp[rbsp_size - 1];
    unsigned trailing = 0;
    while (!((last >> trailing) & 1))
        ++trailing;
    bits -= trailing + 1; /* exclude stop bit and alignment */

    reader r = {rbsp, bits, 0, false};
    read_bits(&r, 8); /* NAL header */
    uint32_t profile = read_bits(&r, 8);
    read_bits(&r, 16); /* constraint flags, level */
    read_ue(&r);       /* seq_parameter_set_id */
    static const uint32_t high[] = {100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135};
    for (size_t i = 0; i < sizeof(high) / sizeof(*high); ++i) {
        if (profile != high[i])
            continue;
        uint32_t chroma = read_ue(&r);
        if (chroma == 3)
            read_bits(&r, 1);
        read_ue(&r);
        read_ue(&r);
        read_bits(&r, 1);
        if (read_bits(&r, 1)) /* seq_scaling_matrix_present_flag */
            for (int k = 0; k < (chroma != 3 ? 8 : 12) && !r.error; ++k)
                if (read_bits(&r, 1))
                    skip_scaling_list(&r, k < 6 ? 16 : 64);
        break;
    }
    read_ue(&r); /* log2_max_frame_num_minus4 */
    uint32_t poc_type = read_ue(&r);
    if (poc_type == 0) {
        read_ue(&r);
    } else if (poc_type == 1) {
        read_bits(&r, 1);
        read_se(&r);
        read_se(&r);
        uint32_t cycle = read_ue(&r);
        if (cycle > 255)
            return NSL_SPS_FAILED;
        for (uint32_t i = 0; i < cycle && !r.error; ++i)
            read_se(&r);
    }
    uint32_t num_ref_frames = read_ue(&r);
    read_bits(&r, 1); /* gaps_in_frame_num_value_allowed_flag */
    read_ue(&r);
    read_ue(&r);
    if (!read_bits(&r, 1)) /* frame_mbs_only_flag */
        read_bits(&r, 1);
    read_bits(&r, 1); /* direct_8x8_inference_flag */
    if (read_bits(&r, 1))
        for (int i = 0; i < 4; ++i)
            read_ue(&r);
    size_t vui_flag_pos = r.pos;
    bool has_vui = read_bits(&r, 1);
    size_t restriction_pos = 0;
    bool has_restriction = false;
    /* Restriction hints, with the values inferred when absent (E.2.1). */
    uint32_t mv_over_boundaries = 1, hints[4] = {2, 1, 15, 15};
    uint32_t reorder = 0, dec_buffering = 0;
    if (has_vui) {
        if (read_bits(&r, 1) && read_bits(&r, 8) == 255) /* aspect_ratio_info */
            read_bits(&r, 32);
        if (read_bits(&r, 1)) /* overscan_info_present */
            read_bits(&r, 1);
        if (read_bits(&r, 1)) { /* video_signal_type_present */
            read_bits(&r, 4);
            if (read_bits(&r, 1))
                read_bits(&r, 24);
        }
        if (read_bits(&r, 1)) { /* chroma_loc_info_present */
            read_ue(&r);
            read_ue(&r);
        }
        if (read_bits(&r, 1)) { /* timing_info_present */
            read_bits(&r, 32);
            read_bits(&r, 32);
            read_bits(&r, 1);
        }
        bool nal_hrd = read_bits(&r, 1);
        if (nal_hrd)
            skip_hrd(&r);
        bool vcl_hrd = read_bits(&r, 1);
        if (vcl_hrd)
            skip_hrd(&r);
        if (nal_hrd || vcl_hrd)
            read_bits(&r, 1); /* low_delay_hrd_flag */
        read_bits(&r, 1);     /* pic_struct_present_flag */
        restriction_pos = r.pos;
        has_restriction = read_bits(&r, 1);
        if (has_restriction) {
            mv_over_boundaries = read_bits(&r, 1);
            for (int i = 0; i < 4; ++i)
                hints[i] = read_ue(&r);
            reorder = read_ue(&r);
            dec_buffering = read_ue(&r);
        }
    }
    if (r.error || r.pos != bits)
        return NSL_SPS_FAILED; /* unexpected layout: never guess */
    uint32_t wanted_buffering = num_ref_frames ? num_ref_frames : 1;
    if (info)
        *info = (nsl_sps_info){has_vui, has_restriction, reorder, dec_buffering, num_ref_frames,
                               wanted_buffering};

    /* Real reordering (reorder > 0) is never touched; a restriction that is
     * already tight neither. */
    if (mode == NSL_SPS_LOW_DELAY && has_restriction &&
        (reorder > 0 || dec_buffering <= wanted_buffering))
        return NSL_SPS_UNCHANGED;
    if (mode == NSL_SPS_STRIP_RESTRICTION && !has_restriction)
        return NSL_SPS_UNCHANGED;
    if (mode == NSL_SPS_STRIP_VUI && !has_vui)
        return NSL_SPS_UNCHANGED;

    uint8_t rewritten[MAX_RBSP];
    memset(rewritten, 0, sizeof(rewritten));
    writer w = {rewritten, sizeof(rewritten) * 8, 0, false};
    if (mode == NSL_SPS_STRIP_VUI) {
        copy_bits(&w, &r, 0, vui_flag_pos);
        write_bits(&w, 0, 1);
    } else {
        if (has_vui) {
            copy_bits(&w, &r, 0, restriction_pos);
        } else {
            copy_bits(&w, &r, 0, vui_flag_pos);
            write_bits(&w, 1, 1); /* vui_parameters_present_flag */
            /* aspect_ratio_info, overscan_info, video_signal_type, chroma_loc_info,
             * timing_info, nal_hrd, vcl_hrd, pic_struct: all absent (8 flags) */
            write_bits(&w, 0, 8);
        }
        if (mode == NSL_SPS_STRIP_RESTRICTION) {
            write_bits(&w, 0, 1);
        } else {
            /* Existing hints are kept; absent ones get their inferred values. */
            write_bits(&w, 1, 1); /* bitstream_restriction_flag */
            write_bits(&w, mv_over_boundaries, 1);
            for (int i = 0; i < 4; ++i)
                write_ue(&w, hints[i]); /* bytes/pic, bits/mb, log2 mv length h/v */
            write_ue(&w, 0);             /* max_num_reorder_frames */
            write_ue(&w, mode == NSL_SPS_TEST_LARGE_DPB ? 16 : wanted_buffering);
        }
    }
    write_bits(&w, 1, 1); /* rbsp_stop_one_bit */
    while (w.pos & 7)
        write_bits(&w, 0, 1);
    if (w.error)
        return NSL_SPS_FAILED;
    size_t n = escape(rewritten, w.pos / 8, out, capacity);
    if (!n)
        return NSL_SPS_FAILED;
    *out_size = n;
    return NSL_SPS_REWRITTEN;
}

bool nsl_h264_has_sps(const uint8_t *d, size_t size) {
    for (size_t i = 0; i + 3 < size; ++i)
        if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1 && (d[i + 3] & 0x1f) == 7)
            return true;
    return false;
}

nsl_sps_result nsl_h264_sps_rewrite(const uint8_t *in, size_t size, uint8_t *out, size_t capacity,
                                    size_t *out_size, nsl_sps_mode mode, nsl_sps_info *info) {
    size_t code_len;
    size_t start = find_start(in, size, 0, &code_len);
    if (start == size)
        return NSL_SPS_NONE;
    nsl_sps_result result = NSL_SPS_NONE;
    size_t n = 0;
    if (start > capacity)
        return NSL_SPS_FAILED;
    memcpy(out, in, start); /* bytes before the first start code */
    n = start;
    while (start < size) {
        size_t payload = start + code_len;
        size_t next_len;
        size_t next = find_start(in, size, payload, &next_len);
        size_t end = next;
        if (n + code_len > capacity)
            return NSL_SPS_FAILED;
        memcpy(out + n, in + start, code_len);
        n += code_len;
        bool done = false;
        if (payload < end && (in[payload] & 0x1f) == 7) {
            /* Trailing zero bytes before the next start code belong to it
             * (4-byte start code) or are trailing_zero_8bits: keep them out. */
            size_t written = 0;
            nsl_sps_result one = rewrite_sps(in + payload, end - payload, out + n, capacity - n,
                                             &written, mode, info);
            if (one == NSL_SPS_FAILED)
                return NSL_SPS_FAILED;
            if (one == NSL_SPS_REWRITTEN) {
                n += written;
                result = NSL_SPS_REWRITTEN;
                done = true;
            } else if (result == NSL_SPS_NONE) {
                result = NSL_SPS_UNCHANGED;
            }
        }
        if (!done) {
            if (n + (end - payload) > capacity)
                return NSL_SPS_FAILED;
            memcpy(out + n, in + payload, end - payload);
            n += end - payload;
        }
        start = next;
        code_len = next_len;
    }
    if (result == NSL_SPS_REWRITTEN)
        *out_size = n;
    return result;
}
