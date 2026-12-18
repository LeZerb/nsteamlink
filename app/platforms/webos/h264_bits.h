#pragma once
/* Bit reader/writer and NAL helpers shared by h264_sps.c and h264_repeat.c. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct reader {
    const uint8_t *data;
    size_t bits, pos;
    bool error;
} reader;

static inline uint32_t read_bits(reader *r, unsigned n) {
    uint32_t v = 0;
    for (unsigned i = 0; i < n; ++i) {
        if (r->pos >= r->bits) {
            r->error = true;
            return 0;
        }
        v = (v << 1) | ((r->data[r->pos >> 3] >> (7 - (r->pos & 7))) & 1);
        ++r->pos;
    }
    return v;
}

static inline uint32_t read_ue(reader *r) {
    unsigned zeros = 0;
    while (!r->error && read_bits(r, 1) == 0)
        if (++zeros > 31) {
            r->error = true;
            return 0;
        }
    if (r->error)
        return 0;
    return zeros ? ((1u << zeros) - 1 + read_bits(r, zeros)) : 0;
}

static inline int32_t read_se(reader *r) {
    uint32_t v = read_ue(r);
    return (v & 1) ? (int32_t)((v + 1) / 2) : -(int32_t)(v / 2);
}

typedef struct writer {
    uint8_t *data;
    size_t capacity_bits, pos;
    bool error;
} writer;

static inline void write_bits(writer *w, uint32_t v, unsigned n) {
    for (unsigned i = n; i-- > 0;) {
        if (w->pos >= w->capacity_bits) {
            w->error = true;
            return;
        }
        uint8_t *byte = &w->data[w->pos >> 3];
        unsigned shift = 7 - (w->pos & 7);
        *byte = (uint8_t)((*byte & ~(1u << shift)) | (((v >> i) & 1) << shift));
        ++w->pos;
    }
}

static inline void write_ue(writer *w, uint32_t v) {
    uint64_t x = (uint64_t)v + 1;
    unsigned len = 0;
    while ((x >> len) > 1)
        ++len;
    write_bits(w, 0, len);
    write_bits(w, (uint32_t)x, len + 1);
}

static inline void copy_bits(writer *w, const reader *r, size_t from, size_t to) {
    reader c = {r->data, r->bits, from, false};
    while (c.pos < to && !w->error) {
        unsigned n = (to - c.pos) > 24 ? 24 : (unsigned)(to - c.pos);
        write_bits(w, read_bits(&c, n), n);
    }
}

/* EBSP (with emulation prevention bytes) -> RBSP. */
static inline size_t unescape(const uint8_t *in, size_t size, uint8_t *out) {
    size_t n = 0, zeros = 0;
    for (size_t i = 0; i < size; ++i) {
        if (zeros >= 2 && in[i] == 3) {
            zeros = 0;
            continue;
        }
        zeros = in[i] == 0 ? zeros + 1 : 0;
        out[n++] = in[i];
    }
    return n;
}

/* RBSP -> EBSP; returns 0 if it does not fit. */
static inline size_t escape(const uint8_t *in, size_t size, uint8_t *out, size_t capacity) {
    size_t n = 0, zeros = 0;
    for (size_t i = 0; i < size; ++i) {
        if (zeros >= 2 && in[i] <= 3) {
            if (n >= capacity)
                return 0;
            out[n++] = 3;
            zeros = 0;
        }
        if (n >= capacity)
            return 0;
        out[n++] = in[i];
        zeros = in[i] == 0 ? zeros + 1 : 0;
    }
    return n;
}

/* Next start code at or after `from`: returns its offset, *code_len 3 or 4. */
static inline size_t find_start(const uint8_t *d, size_t size, size_t from, size_t *code_len) {
    for (size_t i = from; i + 3 <= size; ++i)
        if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1) {
            if (i > from && d[i - 1] == 0) {
                *code_len = 4;
                return i - 1;
            }
            *code_len = 3;
            return i;
        }
    *code_len = 0;
    return size;
}

static inline void write_se(writer *w, int32_t v) {
    write_ue(w, v > 0 ? (uint32_t)v * 2 - 1 : (uint32_t)(-(int64_t)v) * 2);
}

static inline void skip_scaling_list(reader *r, int size) {
    int last = 8, next = 8;
    for (int j = 0; j < size && !r->error; ++j) {
        if (next != 0) {
            int32_t delta = read_se(r);
            next = (last + delta + 256) % 256;
        }
        last = next == 0 ? last : next;
    }
}
