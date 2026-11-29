#include "usbcart_ncz.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define ZSTD_STATIC_LINKING_ONLY /* ZSTD_getFrameHeader */
#include <zstd.h>

#define NCZ_HEADER 0x4000u
#define NCZ_MAX_SECTIONS 64u
#define NCZ_MAX_BLOCK (1u << 23) /* 8 MiB memory cap, matching common NSZ -B blocks. */
#define NCZ_INPUT 0x10000u
#define NCZ_WINDOW_LOG_MAX 23u /* 8 MiB: what one decoder may hold in cm_usb's heap */

typedef struct {
    uint64_t offset, size, type, stream_offset;
    uint8_t key[16], counter[16];
} Section;
struct UsbCartNcz {
    UsbCartSource source;
    UsbCartNczCtr ctr;
    Section *sections;
    uint32_t count, blocks, block_size;
    uint64_t *block_offsets;
    uint64_t payload, decoded_size, size, stream_position, input_position;
    ZSTD_DCtx *decoder;
    uint8_t *input, *cache;
    ZSTD_inBuffer in;
    uint32_t cached_block;
};

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t le64(const uint8_t *p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }
static int read_at(const UsbCartNcz *n, uint64_t off, void *out, size_t size) {
    return off > n->source.size || size > n->source.size - off
               ? -1
               : n->source.read(n->source.user, off, out, size);
}

void usbcart_ncz_release_cache(UsbCartNcz *n) {
    if (!n)
        return;
    ZSTD_freeDCtx(n->decoder);
    free(n->input);
    free(n->cache);
    n->decoder = NULL;
    n->input = NULL;
    n->cache = NULL;
    n->in = (ZSTD_inBuffer){0};
    n->stream_position = 0;
    n->input_position = n->payload;
    n->cached_block = UINT32_MAX;
}
void usbcart_ncz_close(UsbCartNcz *n) {
    if (!n)
        return;
    usbcart_ncz_release_cache(n);
    free(n->sections);
    free(n->block_offsets);
    free(n);
}

static int init_decoder(UsbCartNcz *n) {
    if (n->decoder)
        return 0;
    n->decoder = ZSTD_createDCtx();
    if (!n->decoder || ZSTD_isError(ZSTD_DCtx_setParameter(n->decoder, ZSTD_d_windowLogMax, NCZ_WINDOW_LOG_MAX)))
        return -1;
    return 0;
}

static int decoded_block(UsbCartNcz *n, uint64_t off, void *out, size_t size) {
    uint8_t *dst = out;
    while (size) {
        uint32_t id = (uint32_t)(off / n->block_size);
        size_t within = (size_t)(off % n->block_size);
        size_t expected = n->block_size;
        if (id >= n->blocks)
            return -1;
        if (expected > n->decoded_size - (uint64_t)id * n->block_size)
            expected = (size_t)(n->decoded_size - (uint64_t)id * n->block_size);
        if (n->cached_block != id) {
            if (!n->cache && !(n->cache = malloc(n->block_size)))
                return -1;
            size_t compressed = (size_t)(n->block_offsets[id + 1] - n->block_offsets[id]);
            if (compressed == expected) {
                if (read_at(n, n->block_offsets[id], n->cache, expected))
                    return -1;
            } else {
                uint8_t *input = malloc(compressed);
                if (!input)
                    return -1;
                int failed = read_at(n, n->block_offsets[id], input, compressed) || init_decoder(n);
                size_t got =
                    failed ? 0 : ZSTD_decompressDCtx(n->decoder, n->cache, expected, input, compressed);
                free(input);
                if (failed || ZSTD_isError(got) || got != expected)
                    return -1;
            }
            n->cached_block = id;
        }
        size_t amount = expected - within;
        if (amount > size)
            amount = size;
        memcpy(dst, n->cache + within, amount);
        dst += amount;
        off += amount;
        size -= amount;
    }
    return 0;
}

static int stream_to(UsbCartNcz *n, void *out, size_t size) {
    ZSTD_outBuffer output = {out, size, 0};
    while (output.pos < output.size) {
        if (n->in.pos == n->in.size) {
            size_t amount = NCZ_INPUT;
            if (amount > n->source.size - n->input_position)
                amount = (size_t)(n->source.size - n->input_position);
            if (!amount || read_at(n, n->input_position, n->input, amount))
                return -1;
            n->input_position += amount;
            n->in = (ZSTD_inBuffer){n->input, amount, 0};
        }
        size_t before_in = n->in.pos, before_out = output.pos;
        size_t rc = ZSTD_decompressStream(n->decoder, &output, &n->in);
        if (ZSTD_isError(rc) || (before_in == n->in.pos && before_out == output.pos))
            return -1;
        if (!rc && output.pos < output.size)
            return -1;
    }
    n->stream_position += size;
    return 0;
}

static int decoded_solid(UsbCartNcz *n, uint64_t off, void *out, size_t size) {
    if (off < n->stream_position)
        usbcart_ncz_release_cache(n);
    if (init_decoder(n))
        return -1;
    if (!n->input && !(n->input = malloc(NCZ_INPUT)))
        return -1;
    uint8_t discard[0x1000];
    while (n->stream_position < off) {
        size_t amount = sizeof(discard);
        if (amount > off - n->stream_position)
            amount = (size_t)(off - n->stream_position);
        if (stream_to(n, discard, amount))
            return -1;
    }
    return stream_to(n, out, size);
}

static int ncz_read_impl(void *user, uint64_t off, void *out, size_t size) {
    UsbCartNcz *n = user;
    if (off > n->size || size > n->size - off || (!out && size))
        return -1;
    uint8_t *dst = out;
    if (off < NCZ_HEADER) {
        size_t amount = NCZ_HEADER - (size_t)off;
        if (amount > size)
            amount = size;
        if (read_at(n, off, dst, amount))
            return -1;
        off += amount;
        dst += amount;
        size -= amount;
    }
    while (size) {
        const Section *s = NULL;
        for (uint32_t i = 0; i < n->count; i++)
            if (off >= n->sections[i].offset && off - n->sections[i].offset < n->sections[i].size) {
                s = &n->sections[i];
                break;
            }
        if (!s)
            return -1;
        size_t amount = size;
        if (amount > s->size - (off - s->offset))
            amount = (size_t)(s->size - (off - s->offset));
        uint64_t stream_off = s->stream_offset + off - s->offset;
        int rc =
            n->blocks ? decoded_block(n, stream_off, dst, amount) : decoded_solid(n, stream_off, dst, amount);
        if (rc ||
            ((s->type == 3 || s->type == 4) && (!n->ctr || n->ctr(s->key, s->counter, off, dst, amount))))
            return -1;
        off += amount;
        dst += amount;
        size -= amount;
    }
    return 0;
}

static int ncz_read(void *user, uint64_t off, void *out, size_t size) {
    int rc = ncz_read_impl(user, off, out, size);
    if (rc)
        usbcart_ncz_release_cache(user);
    return rc;
}

int usbcart_ncz_open(const UsbCartSource *source, UsbCartNczCtr ctr, UsbCartNcz **out, UsbCartSource *decoded, char *err,
                 size_t err_size) {
    if (!out || !decoded)
        return -1;
    *out = NULL;
    *decoded = (UsbCartSource){0};
    UsbCartNcz *n = calloc(1, sizeof(*n));
    const char *why = "Invalid NCZ header";
    if (!n) {
        why = "Out of memory";
        goto fail;
    }
    if (!source || !source->read)
        goto fail;
    n->source = *source;
    n->ctr = ctr;
    uint8_t head[24];
    if (read_at(n, NCZ_HEADER, head, 16) || memcmp(head, "NCZSECTN", 8))
        goto fail;
    uint64_t count = le64(head + 8);
    if (!count || count > NCZ_MAX_SECTIONS)
        goto fail;
    n->count = (uint32_t)count;
    n->sections = calloc(n->count, sizeof(Section));
    if (!n->sections) {
        why = "Out of memory";
        goto fail;
    }
    uint64_t end = NCZ_HEADER;
    for (uint32_t i = 0; i < n->count; i++) {
        uint8_t raw[64];
        if (read_at(n, NCZ_HEADER + 16 + (uint64_t)i * 64, raw, sizeof(raw)))
            goto fail;
        Section *s = &n->sections[i];
        s->offset = le64(raw);
        s->size = le64(raw + 8);
        s->type = le64(raw + 16);
        if (s->offset != end || !s->size || s->size > UINT64_MAX - end ||
            (s->type != 1 && s->type != 3 && s->type != 4))
            goto fail;
        if (s->type != 1 && !ctr) {
            why = "NCZ AES-CTR provider is missing";
            goto fail;
        }
        s->stream_offset = end - NCZ_HEADER;
        memcpy(s->key, raw + 32, 16);
        memcpy(s->counter, raw + 48, 16);
        end += s->size;
    }
    n->size = end;
    n->decoded_size = end - NCZ_HEADER;
    n->payload = NCZ_HEADER + 16 + (uint64_t)n->count * 64;
    if (read_at(n, n->payload, head, 8))
        goto fail;
    if (!memcmp(head, "NCZBLOCK", 8)) {
        if (read_at(n, n->payload, head, 24) || head[8] != 2 || head[9] != 1 || head[11] < 14 ||
            head[11] > 23 || le64(head + 16) != n->decoded_size) {
            why = "Unsupported or invalid NCZBLOCK header (maximum block size: 8 MiB)";
            goto fail;
        }
        n->block_size = 1u << head[11];
        n->blocks = le32(head + 12);
        uint64_t expected = (n->decoded_size - 1) / n->block_size + 1;
        if (n->blocks != expected || n->blocks > 0x100000)
            goto fail;
        n->block_offsets = calloc((size_t)n->blocks + 1, sizeof(uint64_t));
        if (!n->block_offsets) {
            why = "Out of memory";
            goto fail;
        }
        uint64_t table = n->payload + 24;
        n->block_offsets[0] = table + (uint64_t)n->blocks * 4;
        for (uint32_t i = 0; i < n->blocks; i++) {
            uint8_t raw[4];
            if (read_at(n, table + (uint64_t)i * 4, raw, 4))
                goto fail;
            uint64_t compressed = le32(raw), logical = n->block_size;
            if (logical > n->decoded_size - (uint64_t)i * n->block_size)
                logical = n->decoded_size - (uint64_t)i * n->block_size;
            if (!compressed || compressed > logical || n->block_offsets[i] > source->size ||
                compressed > source->size - n->block_offsets[i])
                goto fail;
            n->block_offsets[i + 1] = n->block_offsets[i] + compressed;
        }
        if (n->block_offsets[n->blocks] != source->size)
            goto fail;
    }
    if (!n->blocks) {
        /* Solid stream: the decoder needs the whole compression window in memory. NSZ files
         * made at zstd level 20+ or with long-distance matching use 32-128 MiB windows, which
         * cm_usb cannot hold; refuse them here instead of failing the first game read. */
        uint8_t frame[ZSTD_FRAMEHEADERSIZE_MAX];
        uint64_t avail = source->size - n->payload;
        size_t probe = avail < sizeof(frame) ? (size_t)avail : sizeof(frame);
        ZSTD_frameHeader fh;
        if (read_at(n, n->payload, frame, probe) || ZSTD_getFrameHeader(&fh, frame, probe) != 0) {
            why = "Invalid zstd stream in NCZ";
            goto fail;
        }
        if (fh.windowSize > (1ull << NCZ_WINDOW_LOG_MAX)) {
            if (err && err_size)
                snprintf(err, err_size,
                         "NSZ uses a %llu MiB compression window (limit 8 MiB): convert it to NSP, "
                         "or recompress it in block mode (nsz -C -B)",
                         (unsigned long long)((fh.windowSize + 0xFFFFF) >> 20));
            usbcart_ncz_close(n);
            return -1;
        }
    }
    n->input_position = n->payload;
    n->cached_block = UINT32_MAX;
    *decoded = (UsbCartSource){.read = ncz_read, .user = n, .size = n->size};
    *out = n;
    return 0;
fail:
    if (err && err_size)
        snprintf(err, err_size, "%s", why);
    usbcart_ncz_close(n);
    return -1;
}
