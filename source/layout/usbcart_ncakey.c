#include "usbcart_ncakey.h"
#include <string.h>

/* ------------------------------------------------------------------ */
/* AES-128 (small table-free-ish implementation; only used per header) */
/* ------------------------------------------------------------------ */
static const uint8_t sbox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16,
};

static uint8_t xtime(uint8_t x) { return (uint8_t)((x << 1) ^ ((x >> 7) * 0x1b)); }
static uint8_t gmul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    while (b) {
        if (b & 1) r ^= a;
        a = xtime(a);
        b >>= 1;
    }
    return r;
}

static void expand(const uint8_t key[16], uint8_t rk[176]) {
    memcpy(rk, key, 16);
    uint8_t rcon = 1;
    for (int i = 16; i < 176; i += 4) {
        uint8_t t[4];
        memcpy(t, rk + i - 4, 4);
        if (i % 16 == 0) {
            const uint8_t u = t[0];
            t[0] = (uint8_t)(sbox[t[1]] ^ rcon);
            t[1] = sbox[t[2]];
            t[2] = sbox[t[3]];
            t[3] = sbox[u];
            rcon = xtime(rcon);
        }
        for (int j = 0; j < 4; j++) rk[i + j] = (uint8_t)(rk[i - 16 + j] ^ t[j]);
    }
}

void usbcart_aes128_encrypt_block(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]) {
    uint8_t rk[176], s[16];
    expand(key, rk);
    for (int i = 0; i < 16; i++) s[i] = (uint8_t)(in[i] ^ rk[i]);
    for (int round = 1; round <= 10; round++) {
        uint8_t t[16];
        for (int i = 0; i < 16; i++) t[i] = sbox[s[(i + 4 * (i % 4)) % 16]]; /* SubBytes + ShiftRows */
        if (round != 10) {
            for (int c = 0; c < 4; c++) {
                uint8_t *col = t + 4 * c;
                const uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
                col[0] = (uint8_t)(gmul(a0, 2) ^ gmul(a1, 3) ^ a2 ^ a3);
                col[1] = (uint8_t)(a0 ^ gmul(a1, 2) ^ gmul(a2, 3) ^ a3);
                col[2] = (uint8_t)(a0 ^ a1 ^ gmul(a2, 2) ^ gmul(a3, 3));
                col[3] = (uint8_t)(gmul(a0, 3) ^ a1 ^ a2 ^ gmul(a3, 2));
            }
        }
        for (int i = 0; i < 16; i++) s[i] = (uint8_t)(t[i] ^ rk[16 * round + i]);
    }
    memcpy(out, s, 16);
}

void usbcart_aes128_decrypt_block(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]) {
    static uint8_t inv[256];
    if (!inv[0x63] && !inv[0x7c]) /* build the inverse S-box once (inv[0x63] = 0, so test two) */
        for (int i = 0; i < 256; i++) inv[sbox[i]] = (uint8_t)i;
    uint8_t rk[176], s[16];
    expand(key, rk);
    for (int i = 0; i < 16; i++) s[i] = (uint8_t)(in[i] ^ rk[160 + i]);
    for (int round = 9; round >= 0; round--) {
        uint8_t t[16];
        for (int i = 0; i < 16; i++) t[(i + 4 * (i % 4)) % 16] = inv[s[i]]; /* InvShiftRows + InvSubBytes */
        for (int i = 0; i < 16; i++) t[i] ^= rk[16 * round + i];
        if (round != 0) {
            for (int c = 0; c < 4; c++) {
                uint8_t *col = t + 4 * c;
                const uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
                col[0] = (uint8_t)(gmul(a0, 14) ^ gmul(a1, 11) ^ gmul(a2, 13) ^ gmul(a3, 9));
                col[1] = (uint8_t)(gmul(a0, 9) ^ gmul(a1, 14) ^ gmul(a2, 11) ^ gmul(a3, 13));
                col[2] = (uint8_t)(gmul(a0, 13) ^ gmul(a1, 9) ^ gmul(a2, 14) ^ gmul(a3, 11));
                col[3] = (uint8_t)(gmul(a0, 11) ^ gmul(a1, 13) ^ gmul(a2, 9) ^ gmul(a3, 14));
            }
        }
        memcpy(s, t, 16);
    }
    memcpy(out, s, 16);
}

/* AES-128-XTS over 0x200-byte sectors numbered from 0, Nintendo's big-endian sector tweak. */
void usbcart_nca_header_crypt(const uint8_t header_key[32], uint8_t *data, size_t size, int encrypt) {
    for (size_t sector = 0; sector * 0x200 < size; sector++) {
        uint8_t tweak[16] = {0}, t[16];
        for (int i = 0; i < 8; i++) tweak[15 - i] = (uint8_t)((uint64_t)sector >> (8 * i));
        usbcart_aes128_encrypt_block(header_key + 16, tweak, t);
        for (size_t off = sector * 0x200; off < (sector + 1) * 0x200 && off + 16 <= size; off += 16) {
            uint8_t b[16];
            for (int i = 0; i < 16; i++) b[i] = (uint8_t)(data[off + i] ^ t[i]);
            if (encrypt) usbcart_aes128_encrypt_block(header_key, b, b);
            else         usbcart_aes128_decrypt_block(header_key, b, b);
            for (int i = 0; i < 16; i++) data[off + i] = (uint8_t)(b[i] ^ t[i]);
            /* tweak *= alpha in GF(2^128), little-endian byte order */
            uint8_t carry = 0;
            for (int i = 0; i < 16; i++) {
                const uint8_t next = (uint8_t)(t[i] >> 7);
                t[i] = (uint8_t)((t[i] << 1) | carry);
                carry = next;
            }
            if (carry) t[0] ^= 0x87;
        }
    }
}

/* ------------------------------------------------------------------ */
/* prod.keys                                                           */
/* ------------------------------------------------------------------ */
static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static int parse_hex(const char *p, const char *end, uint8_t *out, size_t size) {
    size_t n = 0;
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    for (; n < size; n++, p += 2) {
        if (end - p < 2) return -1;
        const int hi = hexval(p[0]), lo = hexval(p[1]);
        if (hi < 0 || lo < 0) return -1;
        out[n] = (uint8_t)(hi << 4 | lo);
    }
    return (p < end && hexval(*p) >= 0) ? -1 : 0; /* exact length */
}
static int match_indexed(const char *name, size_t len, const char *prefix, unsigned *index) {
    const size_t pl = strlen(prefix);
    if (len != pl + 2 || memcmp(name, prefix, pl) != 0) return 0;
    const int hi = hexval(name[pl]), lo = hexval(name[pl + 1]);
    if (hi < 0 || lo < 0) return 0;
    *index = (unsigned)(hi << 4 | lo);
    return *index < USBCART_KEY_GENERATIONS;
}

enum {
    SRC_TITLEKEK = 1, SRC_KAEK = 2, SRC_KEK_GEN = 4, SRC_KEY_GEN = 8, SRC_HEADER_KEK = 16, SRC_HEADER_KEY = 32,
};

/* Nintendo's key derivation (hactool generate_kek): kek = D(master, kek_seed),
 * src = D(kek, key_source), key = D(src, key_seed). */
static void generate_kek(const uint8_t master[16], const uint8_t kek_seed[16], const uint8_t key_source[16],
                         const uint8_t key_seed[16], uint8_t out[16]) {
    uint8_t kek[16], src[16];
    usbcart_aes128_decrypt_block(master, kek_seed, kek);
    usbcart_aes128_decrypt_block(kek, key_source, src);
    usbcart_aes128_decrypt_block(src, key_seed, out);
    memset(kek, 0, sizeof(kek));
    memset(src, 0, sizeof(src));
}

/* Re-derives every listed key whose master key and source are also listed. 0 on any mismatch. */
static int keys_cross_check(UsbCartKeys *k) {
    uint8_t want[32];
    int ok = 1;
    k->verified_titlekek = k->verified_kaek = 0;
    k->header_verified = 0;
    for (unsigned g = 0; g < USBCART_KEY_GENERATIONS; g++) {
        const uint32_t bit = 1u << g;
        if (!(k->has_master_key & bit)) continue;
        if ((k->has_titlekek & bit) && (k->has_sources & SRC_TITLEKEK)) {
            usbcart_aes128_decrypt_block(k->master_key[g], k->titlekek_source, want);
            if (memcmp(want, k->titlekek[g], 16)) ok = 0; else k->verified_titlekek |= bit;
        }
        const uint32_t kaek_needs = SRC_KAEK | SRC_KEK_GEN | SRC_KEY_GEN;
        if ((k->has_kaek & bit) && (k->has_sources & kaek_needs) == kaek_needs) {
            generate_kek(k->master_key[g], k->kek_gen_source, k->kaek_source, k->key_gen_source, want);
            if (memcmp(want, k->key_area_key_application[g], 16)) ok = 0; else k->verified_kaek |= bit;
        }
    }
    const uint32_t header_needs = SRC_HEADER_KEK | SRC_HEADER_KEY | SRC_KEK_GEN | SRC_KEY_GEN;
    if (k->has_header_key && (k->has_master_key & 1) && (k->has_sources & header_needs) == header_needs) {
        uint8_t header_kek[16];
        generate_kek(k->master_key[0], k->kek_gen_source, k->header_kek_source, k->key_gen_source, header_kek);
        usbcart_aes128_decrypt_block(header_kek, k->header_key_source, want);
        usbcart_aes128_decrypt_block(header_kek, k->header_key_source + 16, want + 16);
        memset(header_kek, 0, sizeof(header_kek));
        if (memcmp(want, k->header_key, 32)) ok = 0; else k->header_verified = 1;
    }
    memset(want, 0, sizeof(want));
    return ok;
}

int usbcart_keys_parse(UsbCartKeys *k, const char *text, size_t length) {
    memset(k, 0, sizeof(*k));
    const char *p = text, *end = text + length;
    while (p < end) {
        const char *line_end = memchr(p, '\n', (size_t)(end - p));
        if (!line_end) line_end = end;
        const char *eq = memchr(p, '=', (size_t)(line_end - p));
        if (eq) {
            const char *n0 = p, *n1 = eq;
            while (n0 < n1 && (*n0 == ' ' || *n0 == '\t')) n0++;
            while (n1 > n0 && (n1[-1] == ' ' || n1[-1] == '\t')) n1--;
            const char *v1 = line_end;
            while (v1 > eq + 1 && (v1[-1] == '\r' || v1[-1] == ' ' || v1[-1] == '\t')) v1--;
            const size_t nl = (size_t)(n1 - n0);
            unsigned idx;
            if (nl == 10 && !memcmp(n0, "header_key", 10)) {
                if (!parse_hex(eq + 1, v1, k->header_key, 32)) k->has_header_key = 1;
            } else if (match_indexed(n0, nl, "titlekek_", &idx)) {
                if (!parse_hex(eq + 1, v1, k->titlekek[idx], 16)) k->has_titlekek |= 1u << idx;
            } else if (match_indexed(n0, nl, "key_area_key_application_", &idx)) {
                if (!parse_hex(eq + 1, v1, k->key_area_key_application[idx], 16)) k->has_kaek |= 1u << idx;
            } else if (match_indexed(n0, nl, "master_key_", &idx)) {
                if (!parse_hex(eq + 1, v1, k->master_key[idx], 16)) k->has_master_key |= 1u << idx;
            } else {
                static const struct { const char *name; size_t offset, size; uint32_t bit; } sources[] = {
                    { "titlekek_source",                 __builtin_offsetof(UsbCartKeys, titlekek_source),   16, SRC_TITLEKEK },
                    { "key_area_key_application_source", __builtin_offsetof(UsbCartKeys, kaek_source),       16, SRC_KAEK },
                    { "aes_kek_generation_source",       __builtin_offsetof(UsbCartKeys, kek_gen_source),    16, SRC_KEK_GEN },
                    { "aes_key_generation_source",       __builtin_offsetof(UsbCartKeys, key_gen_source),    16, SRC_KEY_GEN },
                    { "header_kek_source",               __builtin_offsetof(UsbCartKeys, header_kek_source), 16, SRC_HEADER_KEK },
                    { "header_key_source",               __builtin_offsetof(UsbCartKeys, header_key_source), 32, SRC_HEADER_KEY },
                };
                for (size_t s = 0; s < sizeof(sources) / sizeof(sources[0]); s++) {
                    if (nl == strlen(sources[s].name) && !memcmp(n0, sources[s].name, nl)) {
                        if (!parse_hex(eq + 1, v1, (uint8_t *)k + sources[s].offset, sources[s].size))
                            k->has_sources |= sources[s].bit;
                        break;
                    }
                }
            }
        }
        p = line_end + 1;
    }
    const int complete = k->has_header_key && (k->has_titlekek & k->has_kaek);
    const int consistent = keys_cross_check(k);
    /* The master keys and sources are only needed for the check. */
    memset(k->master_key, 0, sizeof(k->master_key));
    k->has_master_key = 0;
    if (!consistent) return USBCART_KEYS_CORRUPT;
    return complete ? USBCART_KEYS_OK : USBCART_KEYS_INCOMPLETE;
}

/* ------------------------------------------------------------------ */
/* Header rewrite                                                      */
/* ------------------------------------------------------------------ */
static int is_zero(const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) if (p[i]) return 0;
    return 1;
}
static uint32_t ld32le(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* Offset of the signed ticket data (issuer...) for the signature type, or 0 if unsupported. */
static size_t ticket_data_offset(const uint8_t *tik) {
    switch (ld32le(tik)) {
    case 0x10001: case 0x10004: return 0x140; /* RSA-2048 */
    case 0x10002: case 0x10005: return 0x80;  /* ECDSA */
    default: return 0;                         /* RSA-4096 tickets don't fit; not used for titles */
    }
}

int usbcart_nca_fix(void *user, uint8_t *header, const uint8_t *tickets, uint32_t ticket_count) {
    UsbCartKeys *k = user;
    if (!k || !k->has_header_key) return 0;
    uint8_t h[0xC00];
    memcpy(h, header, sizeof(h));
    usbcart_nca_header_crypt(k->header_key, h, sizeof(h), 0);
    if (memcmp(h + 0x200, "NCA3", 4) != 0) {
        /* NCA2 / NCA0 are real (old) formats this does not rewrite; anything else means the
         * header key is wrong. */
        const int old_format = !memcmp(h + 0x200, "NCA2", 4) || !memcmp(h + 0x200, "NCA0", 4);
        memset(h, 0, sizeof(h));
        return old_format ? 0 : USBCART_NCA_FIX_WRONG_KEYS;
    }
    uint8_t *rights = h + 0x230;
    if (is_zero(rights, 16)) return 0; /* already standard crypto (card dumps, meta NCAs) */

    const uint8_t *found = NULL;
    size_t data = 0;
    for (uint32_t i = 0; i < ticket_count && !found; i++) {
        const uint8_t *t = tickets + (size_t)i * 0x2C0;
        data = ticket_data_offset(t);
        if (data && data + 0x170 <= 0x2C0 && !memcmp(t + data + 0x160, rights, 16)) found = t;
    }
    if (!found) { k->skipped_no_ticket++; return 0; }
    if (found[data + 0x141] != 0) { k->skipped_personalized++; return 0; } /* personalized: RSA-wrapped */

    const unsigned keygen = h[0x206] > h[0x220] ? h[0x206] : h[0x220];
    const unsigned rev = keygen ? keygen - 1 : 0;
    if (rev >= USBCART_KEY_GENERATIONS || !(k->has_titlekek & k->has_kaek & (1u << rev))) {
        k->skipped_no_key++;
        return USBCART_NCA_FIX_MISSING_KEY;
    }
    uint8_t title_key[16];
    usbcart_aes128_decrypt_block(k->titlekek[rev], found + data + 0x40, title_key);

    /* Standard crypto: application key-area key, CTR key in slot 2, no rights id. */
    h[0x207] = 0;
    memset(h + 0x300, 0, 0x40);
    usbcart_aes128_encrypt_block(k->key_area_key_application[rev], title_key, h + 0x320);
    memset(rights, 0, 16);
    memset(title_key, 0, sizeof(title_key));

    usbcart_nca_header_crypt(k->header_key, h, sizeof(h), 1);
    memcpy(header, h, sizeof(h));
    memset(h, 0, sizeof(h));
    k->fixed++;
    return 1;
}
