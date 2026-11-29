/*
 * usbcart_tool: PC helper for USB Cart Mounter.
 *
 *   usbcart_tool mklayout <in.nsp> <out.usbcartl> [sd path]   build the layout the overlay would build
 *   usbcart_tool render   <layout.usbcartl> <in.nsp> <out.xci> write the virtual card as a real file
 *                                                       (what the FS hook will serve), for hactool
 *   usbcart_tool check    <card.xci>                        parse an XCI / rendered card: header fields,
 *                                                       partitions, and verify every HFS0 hash
 *   usbcart_tool info     <layout.usbcartl>                     print the layout
 *
 * `check` also works on your real XCI dumps: use it to compare header fields we synthesize.
 */
#define _FILE_OFFSET_BITS 64
#define _POSIX_C_SOURCE 200809L
#include "../source/layout/usbcart_build.h"
#include "../source/layout/usbcart_sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

#if defined(_WIN32)
#define fseeko _fseeki64
#define ftello _ftelli64
#endif

static int file_read(void *user, uint64_t offset, void *buf, size_t size) {
    FILE *f = (FILE *)user;
    if (fseeko(f, (long long)offset, SEEK_SET) != 0) return -1;
    return fread(buf, 1, size, f) == size ? 0 : -1;
}

static int open_source(const char *path, UsbCartSource *src) {
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); return -1; }
    fseeko(f, 0, SEEK_END);
    src->size = (uint64_t)ftello(f);
    src->read = file_read;
    src->user = f;
    return 0;
}

static uint8_t *load_file(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); return NULL; }
    fseeko(f, 0, SEEK_END);
    *size = (size_t)ftello(f);
    fseeko(f, 0, SEEK_SET);
    uint8_t *d = (uint8_t *)malloc(*size ? *size : 1);
    if (d && fread(d, 1, *size, f) != *size) { free(d); d = NULL; }
    fclose(f);
    return d;
}

static uint32_t ld32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint64_t ld64(const uint8_t *p) { return (uint64_t)ld32(p) | ((uint64_t)ld32(p + 4) << 32); }

static void hex(const uint8_t *p, size_t n) { for (size_t i = 0; i < n; i++) printf("%02x", p[i]); }

static int cmd_mklayout(int argc, char **argv) {
    if (argc < 4) return 2;
    UsbCartSource src;
    if (open_source(argv[2], &src) != 0) return 1;
    char err[256] = {0};
    UsbCartBuffer out;
    const char *sd = argc > 4 ? argv[4] : argv[2];
    if (usbcart_build_nsp_layout(&src, sd, &out, err, sizeof(err)) != 0) {
        fprintf(stderr, "build failed: %s\n", err);
        return 1;
    }
    if (usbcart_layout_validate(out.data, out.size, err, sizeof(err)) != 0) {
        fprintf(stderr, "layout invalid: %s\n", err);
        return 1;
    }
    FILE *f = fopen(argv[3], "wb");
    if (!f || fwrite(out.data, 1, out.size, f) != out.size) { fprintf(stderr, "cannot write %s\n", argv[3]); return 1; }
    fclose(f);
    const UsbCartLayoutHeader *h = (const UsbCartLayoutHeader *)out.data;
    printf("layout: %zu bytes, %u extents, %u NCAs, %u ticket(s), card %" PRIu64 " bytes, secure at 0x%" PRIx64 ", app %016" PRIx64 "\n",
           out.size, h->extent_count, h->nca_count, h->ticket_count, h->virtual_size, h->secure_area_offset, h->application_id);
    usbcart_buffer_free(&out);
    fclose((FILE *)src.user);
    return 0;
}

static int cmd_render(int argc, char **argv) {
    if (argc < 5) return 2;
    size_t lsize = 0;
    uint8_t *layout = load_file(argv[2], &lsize);
    if (!layout) return 1;
    char err[256] = {0};
    if (usbcart_layout_validate(layout, lsize, err, sizeof(err)) != 0) { fprintf(stderr, "layout invalid: %s\n", err); return 1; }
    UsbCartSource img;
    if (open_source(argv[3], &img) != 0) return 1;
    const UsbCartLayoutHeader *h = (const UsbCartLayoutHeader *)layout;
    if (img.size != h->image_size) { fprintf(stderr, "image size differs from the one the layout was built for\n"); return 1; }

    FILE *out = fopen(argv[4], "wb");
    if (!out) { fprintf(stderr, "cannot write %s\n", argv[4]); return 1; }
    /* Odd-sized chunks on purpose: reads that straddle extents exercise the same path as FS will. */
    const size_t chunk = 0x40000 + 0x1234;
    uint8_t *buf = (uint8_t *)malloc(chunk);
    for (uint64_t off = 0; off < h->virtual_size; off += chunk) {
        size_t n = chunk;
        if (n > h->virtual_size - off) n = (size_t)(h->virtual_size - off);
        if (usbcart_layout_read(layout, &img, off, buf, n) != 0 || fwrite(buf, 1, n, out) != n) {
            fprintf(stderr, "read failed at 0x%" PRIx64 "\n", off);
            return 1;
        }
    }
    fclose(out);
    printf("rendered %" PRIu64 " bytes\n", h->virtual_size);
    return 0;
}

/* Verifies one HFS0 at `off`; returns its header size, or 0 on failure. */
static uint64_t check_hfs0(UsbCartSource *s, uint64_t off, uint64_t size, const char *label, int *bad) {
    uint8_t h[0x10];
    if (s->read(s->user, off, h, sizeof(h)) != 0 || ld32(h) != 0x30534648u) {
        printf("  %s: no HFS0 at 0x%" PRIx64 "\n", label, off);
        (*bad)++;
        return 0;
    }
    const uint32_t count = ld32(h + 4), strtab = ld32(h + 8);
    const uint64_t hsize = 0x10 + (uint64_t)count * 0x40 + strtab;
    uint8_t *t = (uint8_t *)malloc(hsize + 1);
    s->read(s->user, off, t, hsize);
    t[hsize] = 0;
    printf("  %s @0x%" PRIx64 ": %u file(s), header 0x%" PRIx64 "\n", label, off, count, hsize);
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *e = t + 0x10 + (size_t)i * 0x40;
        const uint64_t fo = ld64(e), fs = ld64(e + 8);
        const uint32_t name = ld32(e + 0x10), hashed = ld32(e + 0x14);
        const char *nm = (const char *)t + 0x10 + (size_t)count * 0x40 + name;
        int ok = 0;
        if (hashed <= fs && hsize + fo + fs <= size && off + hsize + fo + fs <= s->size) {
            uint8_t *d = (uint8_t *)malloc(hashed ? hashed : 1), dig[32];
            if (s->read(s->user, off + hsize + fo, d, hashed) == 0) {
                usbcart_sha256(d, hashed, dig);
                ok = memcmp(dig, e + 0x20, 32) == 0;
            }
            free(d);
        }
        if (!ok) (*bad)++;
        printf("    %-44s off 0x%-10" PRIx64 " size 0x%-10" PRIx64 " hashed 0x%-5x %s\n", nm, off + hsize + fo, fs, hashed, ok ? "hash OK" : "HASH BAD");
    }
    /* Recurse into root partitions. */
    if (strcmp(label, "root") == 0) {
        for (uint32_t i = 0; i < count; i++) {
            const uint8_t *e = t + 0x10 + (size_t)i * 0x40;
            const char *nm = (const char *)t + 0x10 + (size_t)count * 0x40 + ld32(e + 0x10);
            check_hfs0(s, off + hsize + ld64(e), ld64(e + 8), nm, bad);
        }
    }
    free(t);
    return hsize;
}

static int cmd_check(int argc, char **argv) {
    if (argc < 3) return 2;
    UsbCartSource s;
    if (open_source(argv[2], &s) != 0) return 1;
    uint8_t page[0x200];
    uint64_t base = 0;
    if (s.read(s.user, 0, page, sizeof(page)) != 0) return 1;
    if (ld32(page + 0x100) != 0x44414548u) {
        /* Full dump with the 0x1000 key area in front. */
        base = 0x1000;
        s.read(s.user, base, page, sizeof(page));
        if (ld32(page + 0x100) != 0x44414548u) { fprintf(stderr, "no HEAD magic\n"); return 1; }
    }
    const uint8_t *c = page + 0x100;
    printf("card header (base 0x%" PRIx64 ")\n", base);
    printf("  rom_area_start_page   0x%08x (0x%" PRIx64 ")\n", ld32(c + 4), (uint64_t)ld32(c + 4) * 0x200);
    printf("  backup_area_start     0x%08x\n", ld32(c + 8));
    printf("  key_index 0x%02x  rom_size 0x%02x  version 0x%02x  flags 0x%02x\n", c[0xC], c[0xD], c[0xE], c[0xF]);
    printf("  package_id            "); hex(c + 0x10, 8); printf("\n");
    printf("  valid_data_end_page   0x%08x (size 0x%" PRIx64 ", file 0x%" PRIx64 ")\n", ld32(c + 0x18), ((uint64_t)ld32(c + 0x18) + 1) * 0x200, s.size - base);
    printf("  iv                    "); hex(c + 0x20, 16); printf("\n");
    printf("  root hfs0             0x%" PRIx64 " size 0x%" PRIx64 "\n", ld64(c + 0x30), ld64(c + 0x38));
    printf("  sel_sec %u  sel_t1_key %u  sel_key %u  lim_area_page 0x%08x\n", ld32(c + 0x80), ld32(c + 0x84), ld32(c + 0x88), ld32(c + 0x8C));

    int bad = 0;
    const uint64_t root = ld64(c + 0x30), rsize = ld64(c + 0x38);
    uint8_t *rh = (uint8_t *)malloc(rsize), dig[32];
    s.read(s.user, base + root, rh, rsize);
    usbcart_sha256(rh, rsize, dig);
    const int root_ok = memcmp(dig, c + 0x40, 32) == 0;
    if (!root_ok) bad++;
    printf("  root header hash      %s\n", root_ok ? "OK" : "BAD");
    free(rh);

    check_hfs0(&s, base + root, s.size - base - root, "root", &bad);
    printf("%s (%d problem(s))\n", bad ? "FAILED" : "ALL GOOD", bad);
    return bad ? 1 : 0;
}

static int cmd_verify(int argc, char **argv) {
    if (argc < 4) return 2;
    size_t n = 0;
    uint8_t *l = load_file(argv[2], &n);
    if (!l) return 1;
    char err[256] = {0};
    if (usbcart_layout_validate(l, n, err, sizeof(err)) != 0) { fprintf(stderr, "invalid: %s\n", err); return 1; }
    UsbCartSource img;
    if (open_source(argv[3], &img) != 0) return 1;
    static char report[0x10000];
    const int bad = usbcart_layout_verify(l, &img, report, sizeof(report));
    fputs(report, stdout);
    printf("%s (%d problem(s))\n", bad ? "FAILED" : "ALL GOOD", bad);
    return bad ? 1 : 0;
}

static int cmd_info(int argc, char **argv) {
    if (argc < 3) return 2;
    size_t n = 0;
    uint8_t *l = load_file(argv[2], &n);
    if (!l) return 1;
    char err[256] = {0};
    if (usbcart_layout_validate(l, n, err, sizeof(err)) != 0) { fprintf(stderr, "invalid: %s\n", err); return 1; }
    const UsbCartLayoutHeader *h = (const UsbCartLayoutHeader *)l;
    printf("image %s (%" PRIu64 " bytes), card %" PRIu64 " bytes, secure 0x%" PRIx64 ", app %016" PRIx64 ", flags 0x%x\n",
           h->image_path, h->image_size, h->virtual_size, h->secure_area_offset, h->application_id, h->flags);
    const UsbCartExtent *e = (const UsbCartExtent *)(l + h->extents_offset);
    static const char *src[] = { "zero", "blob", "image" };
    for (uint32_t i = 0; i < h->extent_count; i++) {
        printf("  0x%010" PRIx64 " +0x%010" PRIx64 "  %-5s 0x%" PRIx64 "\n", e[i].virt_offset, e[i].size, src[e[i].source], e[i].src_offset);
    }
    return 0;
}

int main(int argc, char **argv) {
    int rc = 2;
    if (argc >= 2) {
        if      (!strcmp(argv[1], "mklayout")) rc = cmd_mklayout(argc, argv);
        else if (!strcmp(argv[1], "render"))   rc = cmd_render(argc, argv);
        else if (!strcmp(argv[1], "check"))    rc = cmd_check(argc, argv);
        else if (!strcmp(argv[1], "info"))     rc = cmd_info(argc, argv);
        else if (!strcmp(argv[1], "verify"))   rc = cmd_verify(argc, argv);
    }
    if (rc == 2) {
        fprintf(stderr,
            "usage:\n"
            "  usbcart_tool mklayout <in.nsp> <out.usbcartl> [sd path]\n"
            "  usbcart_tool render   <layout.usbcartl> <in.nsp> <out.xci>\n"
            "  usbcart_tool check    <card.xci>\n"
            "  usbcart_tool info     <layout.usbcartl>\n"
            "  usbcart_tool verify   <layout.usbcartl> <in.nsp>   (same check the test NRO runs on the console)\n");
    }
    return rc;
}
