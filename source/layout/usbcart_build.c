/*
 * USB Cart Mounter: NSP -> virtual game card layout.
 *
 * The virtual card looks like an XCI without key area:
 *
 *   0x0000  page 0: signature (zero) + CardHeader "HEAD"
 *   0x7000  card certificate page (0xFF: none, like most trimmed XCIs)
 *   0xF000  root HFS0 { update, normal, secure }  (header padded to one page)
 *   0xF200  update HFS0 (empty)
 *   0xF400  normal HFS0 (empty)
 *   0xF600  secure area = secure HFS0 listing the NSP's NCAs, each page aligned,
 *           NCA bytes mapped 1:1 onto the NSP file (no copying, no re-encryption)
 *
 * HFS0 hashes are real (SHA-256 of each NCA's first page, of each partition header, of the root
 * header), so FS's Sha256PartitionFileSystem accepts the card. Titlekey NCAs keep their rights id:
 * their tickets are imported into es before the card is inserted (see source/switch/usbcart_ticket.c).
 */
#include "usbcart_build.h"
#include "usbcart_sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PFS0_MAGIC 0x30534650u /* "PFS0" */
#define HFS0_MAGIC 0x30534648u /* "HFS0" */
#define HEAD_MAGIC 0x44414548u /* "HEAD" */

#define ALIGN_UP(x, a) (((x) + ((a) - 1)) & ~((uint64_t)(a) - 1))

#define MAX_FILES 0x1000

static void set_err(char *err, size_t err_size, const char *fmt, const char *arg) {
    if (err && err_size) snprintf(err, err_size, fmt, arg ? arg : "");
}

static void st32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void st64(uint8_t *p, uint64_t v) { st32(p, (uint32_t)v); st32(p + 4, (uint32_t)(v >> 32)); }
static uint32_t ld32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint64_t ld64(const uint8_t *p) { return (uint64_t)ld32(p) | ((uint64_t)ld32(p + 4) << 32); }

static int ends_with(const char *s, const char *suffix) {
    const size_t a = strlen(s), b = strlen(suffix);
    if (a < b) return 0;
    for (size_t i = 0; i < b; i++) {
        char c = s[a - b + i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c != suffix[i]) return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------------ */
/* PFS0                                                                     */
/* ------------------------------------------------------------------------ */

int usbcart_pfs0_list(const UsbCartSource *src, UsbCartEntry **out, uint32_t *out_count, char *err, size_t err_size) {
    *out = NULL;
    *out_count = 0;

    uint8_t hdr[0x10];
    if (src->size < sizeof(hdr) || src->read(src->user, 0, hdr, sizeof(hdr)) != 0) {
        set_err(err, err_size, "cannot read the NSP header%s", NULL);
        return -1;
    }
    if (ld32(hdr) != PFS0_MAGIC) {
        set_err(err, err_size, "not an NSP (no PFS0 magic)%s", NULL);
        return -1;
    }
    const uint32_t count = ld32(hdr + 4);
    const uint32_t strtab_size = ld32(hdr + 8);
    if (count == 0 || count > MAX_FILES || strtab_size > 0x100000) {
        set_err(err, err_size, "bad PFS0 header%s", NULL);
        return -1;
    }

    const size_t table_size = (size_t)count * 0x18 + strtab_size;
    const uint64_t data_start = 0x10 + table_size;
    if (data_start > src->size) {
        set_err(err, err_size, "PFS0 header larger than the file%s", NULL);
        return -1;
    }

    uint8_t *table = (uint8_t *)malloc(table_size + 1);
    UsbCartEntry *entries = (UsbCartEntry *)calloc(count, sizeof(UsbCartEntry));
    if (!table || !entries) {
        free(table); free(entries);
        set_err(err, err_size, "out of memory%s", NULL);
        return -1;
    }
    if (src->read(src->user, 0x10, table, table_size) != 0) {
        free(table); free(entries);
        set_err(err, err_size, "cannot read the PFS0 file table%s", NULL);
        return -1;
    }
    table[table_size] = 0;
    const char *strtab = (const char *)table + (size_t)count * 0x18;

    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *e = table + (size_t)i * 0x18;
        const uint64_t off  = ld64(e);
        const uint64_t size = ld64(e + 8);
        const uint32_t name = ld32(e + 0x10);
        if (name >= strtab_size || off > src->size - data_start || size > src->size - data_start - off ||
            !memchr(strtab + name, 0, strtab_size - name)) {
            free(table); free(entries);
            set_err(err, err_size, "PFS0 entry out of range%s", NULL);
            return -1;
        }
        snprintf(entries[i].name, sizeof(entries[i].name), "%s", strtab + name);
        entries[i].offset = data_start + off;
        entries[i].size   = size;
    }

    free(table);
    *out = entries;
    *out_count = count;
    return 0;
}

uint64_t usbcart_ticket_title_id(const uint8_t *tik, size_t tik_size) {
    if (tik_size < 4) return 0;
    size_t data_off;
    switch (ld32(tik)) {
        case 0x10000: case 0x10003: data_off = 0x240; break; /* RSA-4096 */
        case 0x10001: case 0x10004: data_off = 0x140; break; /* RSA-2048 */
        case 0x10002: case 0x10005: data_off = 0x080; break; /* ECDSA    */
        default: return 0;
    }
    if (data_off + 0x170 > tik_size) return 0;
    const uint8_t *rid = tik + data_off + 0x160;
    uint64_t id = 0;
    for (int i = 0; i < 8; i++) id = (id << 8) | rid[i];
    return id;
}

/* ------------------------------------------------------------------------ */
/* Layout builder                                                           */
/* ------------------------------------------------------------------------ */

typedef struct {
    UsbCartExtent *ext;
    uint32_t   count, cap;
    uint8_t   *blob;
    size_t     blob_size, blob_cap;
    int        oom;
} Builder;

static void add_extent(Builder *b, uint64_t virt, uint64_t size, uint32_t source, uint64_t src_offset) {
    if (size == 0 || b->oom) return;
    if (b->count == b->cap) {
        const uint32_t cap = b->cap ? b->cap * 2 : 64;
        UsbCartExtent *n = (UsbCartExtent *)realloc(b->ext, (size_t)cap * sizeof(UsbCartExtent));
        if (!n) { b->oom = 1; return; }
        b->ext = n; b->cap = cap;
    }
    UsbCartExtent *e = &b->ext[b->count++];
    memset(e, 0, sizeof(*e));
    e->virt_offset = virt;
    e->size        = size;
    e->source      = source;
    e->src_offset  = src_offset;
}

/* Appends bytes to the blob and maps them at `virt`. */
static void add_blob(Builder *b, uint64_t virt, const void *data, size_t size) {
    if (size == 0 || b->oom) return;
    if (b->blob_size + size > b->blob_cap) {
        size_t cap = b->blob_cap ? b->blob_cap : 0x4000;
        while (cap < b->blob_size + size) cap *= 2;
        uint8_t *n = (uint8_t *)realloc(b->blob, cap);
        if (!n) { b->oom = 1; return; }
        b->blob = n; b->blob_cap = cap;
    }
    memcpy(b->blob + b->blob_size, data, size);
    add_extent(b, virt, size, USBCART_SRC_BLOB, b->blob_size);
    b->blob_size += size;
}

/* Builds an HFS0 header for `count` files. Offsets are relative to the end of the header.
   The header is padded (through the string table) to a page multiple. */
typedef struct {
    const char *name;
    uint64_t    rel_offset;
    uint64_t    size;
    uint32_t    hashed_size;
    uint8_t     hash[32];
    uint8_t    *header;     /* rewritten NCA header (USBCART_NCA_HEADER_SIZE), or NULL */
} HfsFile;

static UsbCartNcaFixFn g_nca_fixer;
static void *g_nca_fixer_user;
static uint32_t g_fixed_count;
void usbcart_set_nca_fixer(UsbCartNcaFixFn fn, void *user) { g_nca_fixer = fn; g_nca_fixer_user = user; }
uint32_t usbcart_last_fixed_count(void) { return g_fixed_count; }

static uint8_t *make_hfs0(const HfsFile *files, uint32_t count, size_t *out_size) {
    size_t names = 0;
    for (uint32_t i = 0; i < count; i++) names += strlen(files[i].name) + 1;
    const size_t raw = 0x10 + (size_t)count * 0x40 + names;
    const size_t size = (size_t)ALIGN_UP(raw, USBCART_PAGE_SIZE);
    uint8_t *h = (uint8_t *)calloc(1, size);
    if (!h) return NULL;

    st32(h + 0, HFS0_MAGIC);
    st32(h + 4, count);
    st32(h + 8, (uint32_t)(size - 0x10 - (size_t)count * 0x40));

    char *strtab = (char *)h + 0x10 + (size_t)count * 0x40;
    uint32_t name_off = 0;
    for (uint32_t i = 0; i < count; i++) {
        uint8_t *e = h + 0x10 + (size_t)i * 0x40;
        st64(e + 0x00, files[i].rel_offset);
        st64(e + 0x08, files[i].size);
        st32(e + 0x10, name_off);
        st32(e + 0x14, files[i].hashed_size);
        memcpy(e + 0x20, files[i].hash, 32);
        const size_t len = strlen(files[i].name);
        memcpy(strtab + name_off, files[i].name, len + 1);
        name_off += (uint32_t)len + 1;
    }
    *out_size = size;
    return h;
}

static uint8_t rom_size_code(uint64_t size) {
    const uint64_t GB = 1024ull * 1024ull * 1024ull;
    if (size <= 1 * GB)  return 0xFA;
    if (size <= 2 * GB)  return 0xF8;
    if (size <= 4 * GB)  return 0xF0;
    if (size <= 8 * GB)  return 0xE0;
    if (size <= 16 * GB) return 0xE1;
    return 0xE2;
}

/* Bounds-checked HFS0 parser used for XCI root and secure partitions. */
static int xci_hfs(const UsbCartSource *src, uint64_t at, uint64_t limit,
                   uint64_t *secure, uint32_t *ncas, int root) {
    uint8_t head[16];
    if (at > src->size || limit > src->size - at || limit < sizeof(head) ||
        src->read(src->user, at, head, sizeof(head)) || ld32(head) != HFS0_MAGIC) return -1;
    uint32_t count = ld32(head + 4), strings = ld32(head + 8);
    if (count > MAX_FILES || strings > 0x100000) return -1;
    size_t table_size = 16 + (size_t)count * 0x40 + strings;
    if (table_size > limit) return -1;
    uint8_t *table = malloc(table_size);
    if (!table) return -1;
    if (src->read(src->user, at, table, table_size)) { free(table); return -1; }
    int rc = 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *e = table + 16 + (size_t)i * 0x40;
        uint64_t offset = ld64(e), size = ld64(e + 8), hash_offset = ld64(e + 0x18);
        uint32_t name_offset = ld32(e + 0x10), hashed = ld32(e + 0x14);
        if (offset > limit - table_size || size > limit - table_size - offset ||
            hash_offset > size || hashed > size - hash_offset ||
            name_offset >= strings) { rc = -1; break; }
        const char *name = (const char *)table + 16 + (size_t)count * 0x40 + name_offset;
        if (!memchr(name, 0, strings - name_offset)) { rc = -1; break; }
        if (root && !strcmp(name, "secure")) {
            if (*secure) { rc = -1; break; }
            *secure = at + table_size + offset;
            if (xci_hfs(src, *secure, size, secure, ncas, 0)) { rc = -1; break; }
        }
        if (!root && ends_with(name, ".nca")) (*ncas)++;
        /* Reject compressed payloads here; .ncz data cannot be served as raw NCA bytes. */
        if (!root && ends_with(name, ".ncz")) { rc = -1; break; }
    }
    free(table);
    return rc;
}

int usbcart_build_xci_layout(const UsbCartSource *src, const char *path, UsbCartBuffer *out, char *err, size_t err_size) {
    out->data = NULL;
    out->size = 0;
    uint8_t page[USBCART_PAGE_SIZE];
    uint64_t base = 0;
    if (!src || !src->read || src->size < sizeof(page) ||
        src->read(src->user, 0, page, sizeof(page))) goto invalid;
    if (ld32(page + 0x100) != HEAD_MAGIC) {
        base = 0x1000;
        if (src->size < base + sizeof(page) ||
            src->read(src->user, base, page, sizeof(page)) ||
            ld32(page + 0x100) != HEAD_MAGIC) goto invalid;
    }
    uint64_t image_size = src->size - base;
    if (image_size < USBCART_CERT_OFFSET + USBCART_PAGE_SIZE || image_size > UINT64_MAX - 0x1ff) goto invalid;
    uint64_t root = ld64(page + 0x130), root_size = ld64(page + 0x138);
    if (root < USBCART_PAGE_SIZE || root > image_size || root_size < 16 ||
        root_size > 0x100000 || root_size > image_size - root) goto invalid;
    uint8_t *root_data = malloc((size_t)root_size);
    if (!root_data) { set_err(err, err_size, "out of memory%s", NULL); return -1; }
    uint8_t hash[32];
    int failed = src->read(src->user, base + root, root_data, (size_t)root_size);
    if (!failed) usbcart_sha256(root_data, (size_t)root_size, hash);
    free(root_data);
    if (failed || memcmp(hash, page + 0x140, sizeof(hash))) goto invalid;
    uint64_t secure = 0;
    uint32_t ncas = 0;
    if (xci_hfs(src, base + root, image_size - root, &secure, &ncas, 1) ||
        secure < base || !ncas || ((secure - base) % USBCART_PAGE_SIZE) ||
        (uint64_t)ld32(page + 0x104) * USBCART_PAGE_SIZE != secure - base) goto invalid;

    size_t count = (image_size % USBCART_PAGE_SIZE) ? 2 : 1;
    size_t total = sizeof(UsbCartLayoutHeader) + count * sizeof(UsbCartExtent);
    uint8_t *data = calloc(1, total);
    if (!data) { set_err(err, err_size, "out of memory%s", NULL); return -1; }
    UsbCartLayoutHeader *h = (UsbCartLayoutHeader *)data;
    h->magic = USBCART_LAYOUT_MAGIC;
    h->version = USBCART_LAYOUT_VERSION;
    h->header_size = sizeof(*h);
    h->kind = USBCART_KIND_XCI;
    h->virtual_size = ALIGN_UP(image_size, USBCART_PAGE_SIZE);
    h->secure_area_offset = secure - base;
    h->image_size = src->size;
    h->extent_count = (uint32_t)count;
    h->extents_offset = sizeof(*h);
    h->blob_offset = (uint32_t)total;
    h->nca_count = ncas;
    h->flags = USBCART_FLAG_ENCRYPTED_CARD_INFO;
    memcpy(h->card_header, page, sizeof(page));
    memcpy(h->card_info, page + 0x190, sizeof(h->card_info));
    if (src->read(src->user, base + USBCART_CERT_OFFSET, h->card_cert, sizeof(h->card_cert))) {
        free(data);
        goto invalid;
    }
    h->card_id_set[0] = 0xc2;
    h->card_id_set[1] = page[0x10d];
    h->card_id_set[3] = 0x21;
    snprintf(h->image_path, sizeof(h->image_path), "%s", path ? path : "");
    UsbCartExtent *ext = (UsbCartExtent *)(data + h->extents_offset);
    ext[0] = (UsbCartExtent){ .virt_offset = 0, .size = image_size, .src_offset = base, .source = USBCART_SRC_IMAGE };
    if (count == 2) ext[1] = (UsbCartExtent){ .virt_offset = image_size, .size = h->virtual_size - image_size, .source = USBCART_SRC_ZERO };
    out->data = data;
    out->size = total;
    return 0;
invalid:
    set_err(err, err_size, "invalid, truncated or compressed XCI%s", NULL);
    return -1;
}

int usbcart_build_nsp_layout(const UsbCartSource *src, const char *sd_path, UsbCartBuffer *out, char *err, size_t err_size) {
    out->data = NULL;
    out->size = 0;

    UsbCartEntry *files = NULL;
    uint32_t file_count = 0;
    if (usbcart_pfs0_list(src, &files, &file_count, err, err_size) != 0) return -1;

    int rc = -1;
    Builder b;
    memset(&b, 0, sizeof(b));
    HfsFile *sec = (HfsFile *)calloc(file_count, sizeof(HfsFile));
    uint8_t *sec_hdr = NULL, *root_hdr = NULL, *empty_hdr = NULL, *tickets = NULL;
    uint32_t nca_count = 0, tik_count = 0, meta_count = 0, ticket_count = 0;
    uint64_t app_id = 0;
    if (!sec) { set_err(err, err_size, "out of memory%s", NULL); goto done; }

    /* 0. Tickets first: the NCA rewriter needs them whatever order the PFS0 lists files in. */
    g_fixed_count = 0;
    if (g_nca_fixer) {
        for (uint32_t i = 0; i < file_count; i++) {
            if (!ends_with(files[i].name, ".tik") || files[i].size < USBCART_TICKET_SIZE) continue;
            uint8_t *grown = (uint8_t *)realloc(tickets, (size_t)(ticket_count + 1) * USBCART_TICKET_SIZE);
            if (!grown) { set_err(err, err_size, "out of memory%s", NULL); goto done; }
            tickets = grown;
            if (src->read(src->user, files[i].offset, tickets + (size_t)ticket_count * USBCART_TICKET_SIZE,
                          USBCART_TICKET_SIZE) == 0)
                ticket_count++;
        }
    }

    /* 1. Pick the NCAs, look at the tickets. */
    for (uint32_t i = 0; i < file_count; i++) {
        const UsbCartEntry *f = &files[i];
        if (ends_with(f->name, ".ncz")) {
            set_err(err, err_size, "%s is compressed (NSZ): convert it to NSP with Virtual Game Card Manager first", f->name);
            goto done;
        }
        if (ends_with(f->name, ".tik")) {
            tik_count++;
            if (app_id == 0 && f->size <= 0x1000) {
                uint8_t tik[0x400];
                const size_t n = f->size < sizeof(tik) ? (size_t)f->size : sizeof(tik);
                if (src->read(src->user, f->offset, tik, n) == 0) app_id = usbcart_ticket_title_id(tik, n);
            }
            continue;
        }
        if (!ends_with(f->name, ".nca")) continue;   /* .cert, .xml, .jpg, ... are not on cards */
        if (f->size < 0xC00) {
            set_err(err, err_size, "%s is too small to be an NCA", f->name);
            goto done;
        }
        if (ends_with(f->name, ".cnmt.nca")) meta_count++;

        HfsFile *h = &sec[nca_count++];
        h->name = f->name;
        h->size = f->size;
        h->hashed_size = USBCART_PAGE_SIZE;
        uint8_t page[USBCART_NCA_HEADER_SIZE];
        if (src->read(src->user, f->offset, page, sizeof(page)) != 0) {
            set_err(err, err_size, "cannot read %s", f->name);
            goto done;
        }
        const int fixed = g_nca_fixer ? g_nca_fixer(g_nca_fixer_user, page, tickets, ticket_count) : 0;
        if (fixed == USBCART_NCA_FIX_WRONG_KEYS) {
            set_err(err, err_size, "prod.keys is not valid for this game: dump it again with Lockpick_RCM%s", NULL);
            goto done;
        }
        if (fixed == USBCART_NCA_FIX_MISSING_KEY) {
            set_err(err, err_size, "prod.keys is too old for this game: dump it again with Lockpick_RCM%s", NULL);
            goto done;
        }
        if (fixed == 1) {
            h->header = (uint8_t *)malloc(USBCART_NCA_HEADER_SIZE);
            if (!h->header) { set_err(err, err_size, "out of memory%s", NULL); goto done; }
            memcpy(h->header, page, USBCART_NCA_HEADER_SIZE);
            g_fixed_count++;
        }
        /* The HFS0 entry hashes what the card serves: the rewritten header if there is one. */
        usbcart_sha256(page, USBCART_PAGE_SIZE, h->hash);
    }
    if (nca_count == 0 || meta_count == 0) {
        set_err(err, err_size, "no NCAs / no content meta (.cnmt.nca) in the NSP%s", NULL);
        goto done;
    }

    /* 2. Secure partition: NCAs page aligned after the header. */
    uint64_t data_size = 0;
    for (uint32_t i = 0; i < nca_count; i++) {
        sec[i].rel_offset = data_size;
        data_size = ALIGN_UP(data_size + sec[i].size, USBCART_PAGE_SIZE);
    }
    size_t sec_hdr_size = 0;
    sec_hdr = make_hfs0(sec, nca_count, &sec_hdr_size);
    size_t empty_size = 0;
    empty_hdr = make_hfs0(NULL, 0, &empty_size);
    if (!sec_hdr || !empty_hdr) { set_err(err, err_size, "out of memory%s", NULL); goto done; }

    /* Like a real card (R7b hardware trace): FS takes the secure partition's HFS0 header from
     * the START of the secure area, right after switching the card to secure mode, whatever the
     * root entry says; the secure area start is aligned (Let's Go Eevee: 0x17018000). The update
     * and normal partitions stay in the normal area before it. */
    size_t root_size_probe = 0;
    {
        HfsFile probe[3];
        memset(probe, 0, sizeof(probe));
        probe[0].name = "update"; probe[1].name = "normal"; probe[2].name = "secure";
        uint8_t *tmp = make_hfs0(probe, 3, &root_size_probe);
        if (!tmp) { set_err(err, err_size, "out of memory%s", NULL); goto done; }
        free(tmp);
    }
    const uint64_t normal_end = USBCART_ROOT_HFS0_OFFSET + root_size_probe + 2 * empty_size;
    const uint64_t secure_off = ALIGN_UP(normal_end, USBCART_SECURE_ALIGN);
    const uint64_t sec_hdr_at = secure_off;
    const uint64_t secure_size = sec_hdr_size + data_size;

    /* 3. Root partition: update, normal, secure. Hashes cover each partition's header. */
    HfsFile root[3];
    memset(root, 0, sizeof(root));
    root[0].name = "update"; root[0].rel_offset = 0;              root[0].size = empty_size;
    root[1].name = "normal"; root[1].rel_offset = empty_size;     root[1].size = empty_size;
    root[2].name = "secure"; root[2].rel_offset = secure_off - (USBCART_ROOT_HFS0_OFFSET + root_size_probe);
    root[2].size = secure_size;
    root[0].hashed_size = root[1].hashed_size = (uint32_t)empty_size;
    root[2].hashed_size = (uint32_t)sec_hdr_size;
    usbcart_sha256(empty_hdr, empty_size, root[0].hash);
    usbcart_sha256(empty_hdr, empty_size, root[1].hash);
    usbcart_sha256(sec_hdr, sec_hdr_size, root[2].hash);
    size_t root_size = 0;
    root_hdr = make_hfs0(root, 3, &root_size);
    if (!root_hdr) { set_err(err, err_size, "out of memory%s", NULL); goto done; }

    const uint64_t root_data   = USBCART_ROOT_HFS0_OFFSET + root_size;
    if (root_size != root_size_probe || root_data + 2 * empty_size != normal_end) {
        set_err(err, err_size, "internal error sizing the root partition%s", NULL);
        goto done;
    }
    const uint64_t virt_size   = ALIGN_UP(sec_hdr_at + secure_size, USBCART_PAGE_SIZE);

    /* 4. Layout header with the synthesized card header, cert and ids. */
    UsbCartLayoutHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic              = USBCART_LAYOUT_MAGIC;
    hdr.version            = USBCART_LAYOUT_VERSION;
    hdr.header_size        = sizeof(hdr);
    hdr.kind               = USBCART_KIND_NSP;
    hdr.virtual_size       = virt_size;
    hdr.secure_area_offset = secure_off;
    hdr.image_size         = src->size;
    hdr.application_id     = app_id;
    hdr.ticket_count       = tik_count;
    hdr.nca_count          = nca_count;
    hdr.flags              = tik_count ? (USBCART_FLAG_HAS_TICKETS | USBCART_FLAG_TITLEKEY) : 0;
    snprintf(hdr.image_path, sizeof(hdr.image_path), "%s", sd_path ? sd_path : "");

    /* Package id: stable per image, derived from its content names (= content ids). */
    UsbCartSha256 ps;
    usbcart_sha256_init(&ps);
    for (uint32_t i = 0; i < nca_count; i++) usbcart_sha256_update(&ps, sec[i].name, strlen(sec[i].name));
    uint8_t pkg[32];
    usbcart_sha256_final(&ps, pkg);

    const uint8_t rom_size = rom_size_code(virt_size);
    uint8_t *ch = hdr.card_header + 0x100;               /* CardHeader after the 0x100 signature */
    st32(ch + 0x00, HEAD_MAGIC);
    st32(ch + 0x04, (uint32_t)(secure_off / USBCART_PAGE_SIZE)); /* rom_area_start_page (secure area)   */
    st32(ch + 0x08, 0xFFFFFFFFu);                        /* backup_area_start_page                 */
    ch[0x0C] = 0;                                        /* key_index                              */
    ch[0x0D] = rom_size;
    ch[0x0E] = 0;                                        /* version                                */
    ch[0x0F] = 0;                                        /* flags                                  */
    memcpy(ch + 0x10, pkg, 8);                           /* package_id                             */
    st32(ch + 0x18, (uint32_t)(virt_size / USBCART_PAGE_SIZE - 1)); /* valid_data_end_page            */
    st64(ch + 0x30, USBCART_ROOT_HFS0_OFFSET);               /* partition_fs_header_address            */
    st64(ch + 0x38, root_size);                          /* partition_fs_header_size               */
    usbcart_sha256(root_hdr, root_size, ch + 0x40);          /* partition_fs_header_hash               */
    st32(ch + 0x80, 1);                                  /* sel_sec = T1                           */
    st32(ch + 0x84, 2);                                  /* sel_t1_key                             */
    st32(ch + 0x88, 0);                                  /* sel_key                                */
    st32(ch + 0x8C, (uint32_t)(secure_off / USBCART_PAGE_SIZE)); /* lim_area_page (TODO: verify)       */

    /* CardHeaderEncryptedData, kept plaintext here; the hook decides how to present it. */
    st32(hdr.card_info + 0x08, 0x00A10011u);             /* acc_ctrl_1: 25 MHz                     */
    st32(hdr.card_info + 0x0C, 0x00001388u);             /* wait_1_time_read                       */
    /* fw_version, cup_version, cup_id, upp_hash: 0 = no update partition requirement */

    memset(hdr.card_cert, 0xFF, sizeof(hdr.card_cert));
    hdr.card_id_set[0] = 0xC2;     /* CardId1.maker_code: MegaChips */
    hdr.card_id_set[1] = rom_size; /* CardId1.memory_capacity       */
    hdr.card_id_set[3] = 0x21;     /* CardId1.memory_type: T1RomLate */

    /* 5. Extents, in increasing virtual order. */
    add_blob(&b, 0, hdr.card_header, sizeof(hdr.card_header));
    add_extent(&b, USBCART_PAGE_SIZE, USBCART_CERT_OFFSET - USBCART_PAGE_SIZE, USBCART_SRC_ZERO, 0);
    add_blob(&b, USBCART_CERT_OFFSET, hdr.card_cert, sizeof(hdr.card_cert));
    add_extent(&b, USBCART_CERT_OFFSET + USBCART_PAGE_SIZE, USBCART_ROOT_HFS0_OFFSET - USBCART_CERT_OFFSET - USBCART_PAGE_SIZE, USBCART_SRC_ZERO, 0);
    add_blob(&b, USBCART_ROOT_HFS0_OFFSET, root_hdr, root_size);
    add_blob(&b, root_data, empty_hdr, empty_size);
    add_blob(&b, root_data + empty_size, empty_hdr, empty_size);
    add_extent(&b, normal_end, sec_hdr_at - normal_end, USBCART_SRC_ZERO, 0);
    add_blob(&b, sec_hdr_at, sec_hdr, sec_hdr_size);
    uint64_t cursor = sec_hdr_at + sec_hdr_size;
    {
        uint32_t k = 0;
        for (uint32_t i = 0; i < file_count && k < nca_count; i++) {
            if (strcmp(files[i].name, sec[k].name) != 0 || files[i].size != sec[k].size) continue;
            const uint64_t at = sec_hdr_at + sec_hdr_size + sec[k].rel_offset;
            add_extent(&b, cursor, at - cursor, USBCART_SRC_ZERO, 0);
            if (sec[k].header) {
                add_blob(&b, at, sec[k].header, USBCART_NCA_HEADER_SIZE);
                add_extent(&b, at + USBCART_NCA_HEADER_SIZE, sec[k].size - USBCART_NCA_HEADER_SIZE,
                           USBCART_SRC_IMAGE, files[i].offset + USBCART_NCA_HEADER_SIZE);
            } else {
                add_extent(&b, at, sec[k].size, USBCART_SRC_IMAGE, files[i].offset);
            }
            cursor = at + sec[k].size;
            k++;
        }
        if (k != nca_count) { set_err(err, err_size, "internal error mapping NCAs%s", NULL); goto done; }
    }
    add_extent(&b, cursor, virt_size - cursor, USBCART_SRC_ZERO, 0);
    if (b.oom) { set_err(err, err_size, "out of memory%s", NULL); goto done; }

    /* 6. Serialize: header, extents, blob. */
    hdr.extent_count   = b.count;
    hdr.extents_offset = sizeof(hdr);
    hdr.blob_offset    = (uint32_t)(sizeof(hdr) + (size_t)b.count * sizeof(UsbCartExtent));
    hdr.blob_size      = (uint32_t)b.blob_size;
    out->size = hdr.blob_offset + b.blob_size;
    out->data = (uint8_t *)malloc(out->size);
    if (!out->data) { out->size = 0; set_err(err, err_size, "out of memory%s", NULL); goto done; }
    memcpy(out->data, &hdr, sizeof(hdr));
    memcpy(out->data + hdr.extents_offset, b.ext, (size_t)b.count * sizeof(UsbCartExtent));
    memcpy(out->data + hdr.blob_offset, b.blob, b.blob_size);
    rc = 0;

done:
    if (sec)
        for (uint32_t i = 0; i < file_count; i++) free(sec[i].header);
    free(tickets);
    free(files);
    free(sec);
    free(sec_hdr);
    free(root_hdr);
    free(empty_hdr);
    free(b.ext);
    free(b.blob);
    return rc;
}

void usbcart_buffer_free(UsbCartBuffer *buf) {
    free(buf->data);
    buf->data = NULL;
    buf->size = 0;
}

/* ------------------------------------------------------------------------ */
/* Layout access                                                            */
/* ------------------------------------------------------------------------ */

int usbcart_layout_validate(const uint8_t *layout, size_t layout_size, char *err, size_t err_size) {
    if (layout_size < sizeof(UsbCartLayoutHeader)) { set_err(err, err_size, "layout too small%s", NULL); return -1; }
    UsbCartLayoutHeader h;
    memcpy(&h, layout, sizeof(h));
    if (h.magic != USBCART_LAYOUT_MAGIC || h.version != USBCART_LAYOUT_VERSION || h.header_size != sizeof(h) ||
        !h.extent_count || !h.virtual_size) {
        set_err(err, err_size, "bad layout magic/version%s", NULL);
        return -1;
    }
    if ((uint64_t)h.extents_offset + (uint64_t)h.extent_count * sizeof(UsbCartExtent) > layout_size ||
        (uint64_t)h.blob_offset + h.blob_size > layout_size) {
        set_err(err, err_size, "layout tables out of range%s", NULL);
        return -1;
    }
    uint64_t expect = 0;
    for (uint32_t i = 0; i < h.extent_count; i++) {
        UsbCartExtent e;
        memcpy(&e, layout + h.extents_offset + (size_t)i * sizeof(e), sizeof(e));
        if (e.virt_offset != expect || e.size == 0) { set_err(err, err_size, "extents not contiguous%s", NULL); return -1; }
        if (e.source == USBCART_SRC_BLOB && (e.src_offset > h.blob_size || e.size > h.blob_size - e.src_offset)) { set_err(err, err_size, "blob extent out of range%s", NULL); return -1; }
        if (e.source == USBCART_SRC_IMAGE && (e.src_offset > h.image_size || e.size > h.image_size - e.src_offset)) { set_err(err, err_size, "image extent out of range%s", NULL); return -1; }
        if (e.source > USBCART_SRC_IMAGE) { set_err(err, err_size, "unknown extent source%s", NULL); return -1; }
        if (e.size > UINT64_MAX - expect) { set_err(err, err_size, "extent size overflow%s", NULL); return -1; }
        expect += e.size;
    }
    if (expect != h.virtual_size) { set_err(err, err_size, "extents do not cover the card%s", NULL); return -1; }
    return 0;
}

/* The FS hook will do exactly this: binary search the extent, then copy/zero/read. */
int usbcart_layout_read(const uint8_t *layout, const UsbCartSource *image, uint64_t offset, void *buf, size_t size) {
    UsbCartLayoutHeader h;
    memcpy(&h, layout, sizeof(h));
    const UsbCartExtent *ext = (const UsbCartExtent *)(layout + h.extents_offset);
    const uint8_t *blob = layout + h.blob_offset;
    uint8_t *dst = (uint8_t *)buf;

    if (offset > h.virtual_size || size > h.virtual_size - offset) return -1;

    while (size > 0) {
        uint32_t lo = 0, hi = h.extent_count;
        while (hi - lo > 1) {
            const uint32_t mid = (lo + hi) / 2;
            if (ext[mid].virt_offset <= offset) lo = mid; else hi = mid;
        }
        const UsbCartExtent *e = &ext[lo];
        const uint64_t in = offset - e->virt_offset;
        size_t n = (size_t)(e->size - in);
        if (n > size) n = size;

        switch (e->source) {
            case USBCART_SRC_ZERO:  memset(dst, 0, n); break;
            case USBCART_SRC_BLOB:  memcpy(dst, blob + e->src_offset + in, n); break;
            case USBCART_SRC_IMAGE: if (image->read(image->user, e->src_offset + in, dst, n) != 0) return -1; break;
            default: return -1;
        }
        dst += n; offset += n; size -= n;
    }
    return 0;
}

/* ------------------------------------------------------------------------ */
/* Verification                                                             */
/* ------------------------------------------------------------------------ */

static void rep(char *report, size_t report_size, const char *line) {
    if (!report || !report_size) return;
    const size_t used = strlen(report);
    if (used + 1 < report_size) snprintf(report + used, report_size - used, "%s\n", line);
}

/* Checks an HFS0 at `off`. For the root, recurses into its partitions. */
static int verify_hfs0(const uint8_t *layout, const UsbCartSource *image, uint64_t off, uint64_t limit, int is_root,
                       const char *label, char *report, size_t report_size) {
    char line[160];
    uint8_t h[0x10];
    if (usbcart_layout_read(layout, image, off, h, sizeof(h)) != 0 || ld32(h) != HFS0_MAGIC) {
        snprintf(line, sizeof(line), "%s: no HFS0", label);
        rep(report, report_size, line);
        return 1;
    }
    const uint32_t count = ld32(h + 4), strtab = ld32(h + 8);
    if (count > MAX_FILES || strtab > 0x100000) { rep(report, report_size, "bad HFS0 header"); return 1; }
    const size_t hsize = 0x10 + (size_t)count * 0x40 + strtab;
    uint8_t *t = (uint8_t *)malloc(hsize + 1);
    if (!t || usbcart_layout_read(layout, image, off, t, hsize) != 0) { free(t); rep(report, report_size, "HFS0 read failed"); return 1; }
    t[hsize] = 0;

    int bad = 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *e = t + 0x10 + (size_t)i * 0x40;
        const uint64_t fo = ld64(e), fs = ld64(e + 8);
        const uint32_t name = ld32(e + 0x10), hashed = ld32(e + 0x14);
        const char *nm = name < strtab ? (const char *)t + 0x10 + (size_t)count * 0x40 + name : "?";
        int ok = 0;
        if (hashed <= fs && hsize + fo + fs <= limit) {
            uint8_t *d = (uint8_t *)malloc(hashed ? hashed : 1), dig[32];
            if (d && usbcart_layout_read(layout, image, off + hsize + fo, d, hashed) == 0) {
                usbcart_sha256(d, hashed, dig);
                ok = memcmp(dig, e + 0x20, 32) == 0;
            }
            free(d);
        }
        if (!ok) bad++;
        snprintf(line, sizeof(line), "%s/%s  0x%llx  %s", label, nm, (unsigned long long)fs, ok ? "OK" : "BAD");
        rep(report, report_size, line);
        if (is_root && ok) bad += verify_hfs0(layout, image, off + hsize + fo, fs, 0, nm, report, report_size);
    }
    free(t);
    return bad;
}

int usbcart_layout_verify(const uint8_t *layout, const UsbCartSource *image, char *report, size_t report_size) {
    if (report && report_size) report[0] = 0;
    UsbCartLayoutHeader h;
    memcpy(&h, layout, sizeof(h));

    uint8_t page[USBCART_PAGE_SIZE];
    if (usbcart_layout_read(layout, image, 0, page, sizeof(page)) != 0 || ld32(page + 0x100) != HEAD_MAGIC) {
        rep(report, report_size, "card header: missing");
        return 1;
    }
    const uint64_t root = ld64(page + 0x130), rsize = ld64(page + 0x138);
    if (root >= h.virtual_size || rsize == 0 || rsize > 0x100000) { rep(report, report_size, "card header: bad root"); return 1; }

    int bad = 0;
    uint8_t *rh = (uint8_t *)malloc((size_t)rsize), dig[32];
    if (!rh || usbcart_layout_read(layout, image, root, rh, (size_t)rsize) != 0) { free(rh); rep(report, report_size, "root read failed"); return 1; }
    usbcart_sha256(rh, (size_t)rsize, dig);
    free(rh);
    if (memcmp(dig, page + 0x140, 32) != 0) { bad++; rep(report, report_size, "root header hash: BAD"); }
    else rep(report, report_size, "root header hash: OK");

    bad += verify_hfs0(layout, image, root, h.virtual_size - root, 1, "root", report, report_size);
    return bad;
}
