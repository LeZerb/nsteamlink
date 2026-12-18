/* H.264 repeat pictures, see h264_repeat.h. */
#include "h264_repeat.h"
#include "h264_bits.h"
#include <stdlib.h>
#include <string.h>

#define MAX_PS_RBSP 4096
#define SLICE_HEADER_BYTES 64 /* a slice header up to frame_num/POC fits easily */

typedef struct sps_info {
    bool valid, unsupported;
    uint32_t chroma_format_idc;
    uint32_t log2_max_frame_num, poc_type, log2_max_poc_lsb;
    bool delta_pic_order_always_zero;
    uint32_t mbs; /* PicSizeInMbs of a frame */
} sps_info;

typedef struct pps_info {
    bool valid, unsupported;
    uint8_t sps_id;
    bool cabac, bottom_field_pic_order, weighted_pred, deblocking_control, redundant_pic_cnt;
    int32_t pic_init_qp;
} pps_info;

struct nsl_h264_repeat {
    sps_info sps[32];
    pps_info pps[256];
    /* Last observed picture. */
    bool have_picture, picture_unsupported, built;
    bool reference;
    uint8_t pps_id;
    uint32_t frame_num, poc_lsb;
    const char *reason;
};

nsl_h264_repeat *nsl_h264_repeat_create(void) {
    return calloc(1, sizeof(nsl_h264_repeat));
}

void nsl_h264_repeat_destroy(nsl_h264_repeat *r) {
    free(r);
}

/* NAL payload (header byte included, escaped) -> RBSP reader over `buffer`. */
static reader open_rbsp(const uint8_t *nal, size_t size, uint8_t *buffer, size_t capacity) {
    if (size > capacity)
        size = capacity;
    size_t n = unescape(nal, size, buffer);
    reader r = {buffer, n * 8, 8, false}; /* past the NAL header */
    return r;
}

static void parse_sps(nsl_h264_repeat *state, const uint8_t *nal, size_t size) {
    uint8_t *rbsp = malloc(MAX_PS_RBSP);
    if (!rbsp)
        return;
    reader r = open_rbsp(nal, size, rbsp, MAX_PS_RBSP);
    sps_info s = {.valid = true, .chroma_format_idc = 1};
    uint32_t profile = read_bits(&r, 8);
    read_bits(&r, 16);
    uint32_t id = read_ue(&r);
    static const uint32_t high[] = {100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135};
    for (size_t i = 0; i < sizeof(high) / sizeof(*high); ++i) {
        if (profile != high[i])
            continue;
        s.chroma_format_idc = read_ue(&r);
        if (s.chroma_format_idc == 3 && read_bits(&r, 1))
            s.unsupported = true; /* separate_colour_plane_flag */
        read_ue(&r);
        read_ue(&r);
        read_bits(&r, 1);
        if (read_bits(&r, 1))
            for (int k = 0; k < (s.chroma_format_idc != 3 ? 8 : 12) && !r.error; ++k)
                if (read_bits(&r, 1))
                    skip_scaling_list(&r, k < 6 ? 16 : 64);
        break;
    }
    s.log2_max_frame_num = read_ue(&r) + 4;
    s.poc_type = read_ue(&r);
    if (s.poc_type == 0) {
        s.log2_max_poc_lsb = read_ue(&r) + 4;
    } else if (s.poc_type == 1) {
        s.delta_pic_order_always_zero = read_bits(&r, 1);
        read_se(&r);
        read_se(&r);
        uint32_t cycle = read_ue(&r);
        if (cycle > 255)
            r.error = true;
        for (uint32_t i = 0; i < cycle && !r.error; ++i)
            read_se(&r);
    }
    read_ue(&r); /* max_num_ref_frames */
    read_bits(&r, 1);
    uint32_t width = read_ue(&r) + 1;
    uint32_t height = read_ue(&r) + 1;
    if (!read_bits(&r, 1)) /* frame_mbs_only_flag */
        s.unsupported = true;
    s.mbs = width * height;
    if (r.error || id > 31 || s.log2_max_frame_num > 16 || s.log2_max_poc_lsb > 16 ||
        s.poc_type > 2 || width > 1024 || height > 1024)
        s.valid = false;
    if (id <= 31)
        state->sps[id] = s;
    free(rbsp);
}

static void parse_pps(nsl_h264_repeat *state, const uint8_t *nal, size_t size) {
    uint8_t rbsp[256]; /* the fields needed come first */
    reader r = open_rbsp(nal, size, rbsp, sizeof(rbsp));
    pps_info p = {.valid = true};
    uint32_t id = read_ue(&r);
    uint32_t sps_id = read_ue(&r);
    p.sps_id = (uint8_t)sps_id;
    p.cabac = read_bits(&r, 1);
    p.bottom_field_pic_order = read_bits(&r, 1);
    if (read_ue(&r) != 0) /* num_slice_groups_minus1 */
        p.unsupported = true;
    read_ue(&r); /* num_ref_idx_l0_default_active_minus1 */
    read_ue(&r);
    p.weighted_pred = read_bits(&r, 1);
    read_bits(&r, 2);
    p.pic_init_qp = 26 + read_se(&r);
    read_se(&r);
    read_se(&r);
    p.deblocking_control = read_bits(&r, 1);
    read_bits(&r, 1); /* constrained_intra_pred_flag */
    p.redundant_pic_cnt = read_bits(&r, 1);
    if (r.error || id > 255 || sps_id > 31 || p.pic_init_qp < 0 || p.pic_init_qp > 51)
        p.valid = false;
    if (id <= 255)
        state->pps[id] = p;
}

static void parse_slice(nsl_h264_repeat *state, const uint8_t *nal, size_t size) {
    uint8_t rbsp[SLICE_HEADER_BYTES];
    reader r = open_rbsp(nal, size, rbsp, sizeof(rbsp));
    unsigned nal_ref_idc = (nal[0] >> 5) & 3;
    bool idr = (nal[0] & 0x1f) == 5;
    if (read_ue(&r) != 0) /* first_mb_in_slice: only the picture's first slice */
        return;
    read_ue(&r); /* slice_type */
    uint32_t pps_id = read_ue(&r);
    state->have_picture = true;
    state->picture_unsupported = true;
    state->built = false;
    if (r.error || pps_id > 255 || !state->pps[pps_id].valid)
        return;
    const pps_info *p = &state->pps[pps_id];
    const sps_info *s = &state->sps[p->sps_id];
    if (!s->valid || s->unsupported || p->unsupported)
        return;
    uint32_t frame_num = read_bits(&r, s->log2_max_frame_num);
    if (idr)
        read_ue(&r);
    uint32_t poc_lsb = s->poc_type == 0 ? read_bits(&r, s->log2_max_poc_lsb) : 0;
    if (r.error)
        return;
    state->picture_unsupported = false;
    state->reference = nal_ref_idc != 0;
    state->pps_id = (uint8_t)pps_id;
    state->frame_num = frame_num;
    state->poc_lsb = poc_lsb;
}

void nsl_h264_repeat_observe(nsl_h264_repeat *state, const uint8_t *d, size_t size) {
    size_t code_len;
    size_t start = find_start(d, size, 0, &code_len);
    while (start < size) {
        size_t payload = start + code_len;
        size_t next_len;
        size_t next = find_start(d, size, payload, &next_len);
        if (payload < next) {
            unsigned type = d[payload] & 0x1f;
            if (type == 7)
                parse_sps(state, d + payload, next - payload);
            else if (type == 8)
                parse_pps(state, d + payload, next - payload);
            else if (type == 1 || type == 5)
                parse_slice(state, d + payload, next - payload);
        }
        start = next;
        code_len = next_len;
    }
}

/* ---- CABAC encoder (ITU-T H.264 9.3.4) for mb_skip_flag and end_of_slice_flag ---- */

static const uint8_t range_lps[64][4] = {
    {128, 176, 208, 240}, {128, 167, 197, 227}, {128, 158, 187, 216}, {123, 150, 178, 205},
    {116, 142, 169, 195}, {111, 135, 160, 185}, {105, 128, 152, 175}, {100, 122, 144, 166},
    {95, 116, 137, 158},  {90, 110, 130, 150},  {85, 104, 123, 142},  {81, 99, 117, 135},
    {77, 94, 111, 128},   {73, 89, 105, 122},   {69, 85, 100, 116},   {66, 80, 95, 110},
    {62, 76, 90, 104},    {59, 72, 86, 99},     {56, 69, 81, 94},     {53, 65, 77, 89},
    {51, 62, 73, 85},     {48, 59, 69, 80},     {46, 56, 66, 76},     {43, 53, 63, 72},
    {41, 50, 59, 69},     {39, 48, 56, 65},     {37, 45, 54, 62},     {35, 43, 51, 59},
    {33, 41, 48, 56},     {32, 39, 46, 53},     {30, 37, 43, 50},     {29, 35, 41, 48},
    {27, 33, 39, 45},     {26, 31, 37, 43},     {24, 30, 35, 41},     {23, 28, 33, 39},
    {22, 27, 32, 37},     {21, 26, 30, 35},     {20, 24, 29, 33},     {19, 23, 27, 31},
    {18, 22, 26, 30},     {17, 21, 25, 28},     {16, 20, 23, 27},     {15, 19, 22, 25},
    {14, 18, 21, 24},     {14, 17, 20, 23},     {13, 16, 19, 22},     {12, 15, 18, 21},
    {12, 14, 17, 20},     {11, 14, 16, 19},     {11, 13, 15, 18},     {10, 12, 15, 17},
    {10, 12, 14, 16},     {9, 11, 13, 15},      {9, 11, 12, 14},      {8, 10, 12, 14},
    {8, 9, 11, 13},       {7, 9, 11, 12},       {7, 9, 10, 12},       {7, 8, 10, 11},
    {6, 8, 9, 11},        {6, 7, 9, 10},        {6, 7, 8, 9},         {2, 2, 2, 2},
};
static const uint8_t trans_lps[64] = {
    0,  0,  1,  2,  2,  4,  4,  5,  6,  7,  8,  9,  9,  11, 11, 12, 13, 13, 15, 15, 16, 16,
    18, 18, 19, 19, 21, 21, 22, 22, 23, 24, 24, 25, 26, 26, 27, 27, 28, 29, 29, 30, 30, 30,
    31, 32, 32, 33, 33, 33, 34, 34, 35, 35, 35, 36, 36, 36, 37, 37, 37, 38, 38, 63};

typedef struct cabac {
    writer *w;
    uint32_t low, range, outstanding;
    bool first;
} cabac;

static void cabac_put(cabac *c, unsigned bit) {
    if (c->first)
        c->first = false;
    else
        write_bits(c->w, bit, 1);
    for (; c->outstanding; --c->outstanding)
        write_bits(c->w, 1 - bit, 1);
}

static void cabac_renorm(cabac *c) {
    while (c->range < 256) {
        if (c->low < 256) {
            cabac_put(c, 0);
        } else if (c->low >= 512) {
            c->low -= 512;
            cabac_put(c, 1);
        } else {
            c->low -= 256;
            ++c->outstanding;
        }
        c->range <<= 1;
        c->low <<= 1;
    }
}

static void cabac_decision(cabac *c, uint8_t *state, uint8_t *mps, unsigned bin) {
    uint32_t lps = range_lps[*state][(c->range >> 6) & 3];
    c->range -= lps;
    if (bin != *mps) {
        c->low += c->range;
        c->range = lps;
        if (*state == 0)
            *mps = (uint8_t)(1 - *mps);
        *state = trans_lps[*state];
    } else if (*state < 62) {
        ++*state;
    }
    cabac_renorm(c);
}

/* end_of_slice_flag; the final flush also writes rbsp_stop_one_bit. */
static void cabac_terminate(cabac *c, unsigned bin) {
    c->range -= 2;
    if (!bin) {
        cabac_renorm(c);
        return;
    }
    c->low += c->range;
    c->range = 2;
    cabac_renorm(c);
    cabac_put(c, (c->low >> 9) & 1);
    write_bits(c->w, ((c->low >> 7) & 3) | 1, 2);
}

/* mb_skip_flag context for P slices (ctxIdx 11; neighbours are skipped, so
 * ctxIdxInc is always 0), Table 9-13 by cabac_init_idc 0. */
static void skip_context(int32_t qp, uint8_t *state, uint8_t *mps) {
    const int m = 23, n = 33;
    int pre = ((m * qp) >> 4) + n;
    pre = pre < 1 ? 1 : pre > 126 ? 126 : pre;
    if (pre <= 63) {
        *state = (uint8_t)(63 - pre);
        *mps = 0;
    } else {
        *state = (uint8_t)(pre - 64);
        *mps = 1;
    }
}

size_t nsl_h264_repeat_build(nsl_h264_repeat *state, uint8_t *out, size_t capacity) {
    state->reason = NULL;
    if (!state->have_picture) {
        state->reason = "no picture yet";
        return 0;
    }
    if (state->built) {
        state->reason = "already repeated";
        return 0;
    }
    if (state->picture_unsupported) {
        state->reason = "stream layout not supported";
        return 0;
    }
    if (!state->reference) {
        state->reason = "last picture is not a reference picture";
        return 0;
    }
    const pps_info *p = &state->pps[state->pps_id];
    const sps_info *s = &state->sps[p->sps_id];

    /* RBSP: CABAC needs at most a few bits per macroblock (all MPS), CAVLC
     * one ue(v). */
    size_t rbsp_capacity = 64 + s->mbs / 4;
    uint8_t *rbsp = calloc(1, rbsp_capacity);
    if (!rbsp) {
        state->reason = "out of memory";
        return 0;
    }
    writer w = {rbsp, rbsp_capacity * 8, 0, false};
    write_bits(&w, 0x01, 8); /* nal_ref_idc 0, nal_unit_type 1 (non-IDR slice) */
    write_ue(&w, 0);         /* first_mb_in_slice */
    write_ue(&w, 5);         /* slice_type P (all slices) */
    write_ue(&w, state->pps_id);
    write_bits(&w, (state->frame_num + 1) & ((1u << s->log2_max_frame_num) - 1),
               s->log2_max_frame_num);
    if (s->poc_type == 0) {
        /* Just after the last picture; POC type 2 derives it from frame_num
         * (2 * frame_num - 1 for a non-reference picture: in between). */
        write_bits(&w, (state->poc_lsb + 1) & ((1u << s->log2_max_poc_lsb) - 1),
                   s->log2_max_poc_lsb);
        if (p->bottom_field_pic_order)
            write_se(&w, 0);
    } else if (s->poc_type == 1 && !s->delta_pic_order_always_zero) {
        write_se(&w, 0);
        if (p->bottom_field_pic_order)
            write_se(&w, 0);
    }
    if (p->redundant_pic_cnt)
        write_ue(&w, 0);
    write_bits(&w, 1, 1); /* num_ref_idx_active_override_flag */
    write_ue(&w, 0);      /* one reference: the last picture */
    write_bits(&w, 0, 1); /* ref_pic_list_modification_flag_l0 */
    if (p->weighted_pred) {
        /* Explicit weights with every flag 0: default weights, plain copy. */
        write_ue(&w, 0); /* luma_log2_weight_denom */
        if (s->chroma_format_idc != 0)
            write_ue(&w, 0);
        write_bits(&w, 0, 1); /* luma_weight_l0_flag */
        if (s->chroma_format_idc != 0)
            write_bits(&w, 0, 1);
    }
    /* nal_ref_idc 0: no dec_ref_pic_marking. */
    if (p->cabac)
        write_ue(&w, 0); /* cabac_init_idc */
    write_se(&w, 0);     /* slice_qp_delta */
    if (p->deblocking_control)
        write_ue(&w, 1); /* disable_deblocking_filter_idc */
    if (p->cabac) {
        while (w.pos & 7)
            write_bits(&w, 1, 1); /* cabac_alignment_one_bit */
        cabac c = {&w, 0, 510, 0, true};
        uint8_t ctx_state, ctx_mps;
        skip_context(p->pic_init_qp, &ctx_state, &ctx_mps);
        for (uint32_t mb = 0; mb < s->mbs && !w.error; ++mb) {
            cabac_decision(&c, &ctx_state, &ctx_mps, 1); /* mb_skip_flag */
            cabac_terminate(&c, mb + 1 == s->mbs); /* end_of_slice_flag */
        }
    } else {
        write_ue(&w, s->mbs); /* mb_skip_run */
        write_bits(&w, 1, 1); /* rbsp_stop_one_bit */
    }
    while (w.pos & 7)
        write_bits(&w, 0, 1);
    size_t n = 0;
    if (!w.error && capacity > 4) {
        memcpy(out, "\0\0\0\1", 4);
        n = escape(rbsp, w.pos / 8, out + 4, capacity - 4);
        n = n ? n + 4 : 0;
    }
    free(rbsp);
    if (!n) {
        state->reason = "output too small";
        return 0;
    }
    state->built = true;
    return n;
}

const char *nsl_h264_repeat_reason(const nsl_h264_repeat *state) {
    return state->reason;
}
