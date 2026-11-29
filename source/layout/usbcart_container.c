#include "usbcart_container.h"
#include "usbcart_sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Package Package;
typedef struct {
    UsbCartSource source;
    uint64_t offset;
} Slice;
typedef struct {
    Slice slice;
    UsbCartSource logical;
    UsbCartNcz *ncz;
    Package *child;
    char name[0x100];
    uint64_t at;
    uint32_t hashed;
    uint64_t hash_offset;
} Member;
struct UsbCartContainer {
    Package *package;
    UsbCartNczCtr ctr;
    UsbCartNcz *active;
    uint8_t *prefix;
    size_t prefix_size;
    uint64_t size;
};
struct Package {
    UsbCartContainer *owner;
    Member *members;
    uint32_t count;
    uint8_t *header;
    size_t header_size;
    uint64_t size;
};
static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t le64(const uint8_t *p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }
static void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (i * 8));
}
static void put64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++)
        p[i] = (uint8_t)(v >> (i * 8));
}
static uint64_t align512(uint64_t x) { return (x + 511) & ~UINT64_C(511); }
static int suffix(const char *s, const char *tail) {
    size_t a = strlen(s), b = strlen(tail);
    if (a < b)
        return 0;
    for (size_t i = 0; i < b; i++) {
        char c = s[a - b + i];
        if (c >= 'A' && c <= 'Z')
            c += 32;
        if (c != tail[i])
            return 0;
    }
    return 1;
}
static int slice_read(void *user, uint64_t at, void *out, size_t size) {
    Slice *s = user;
    return s->source.read(s->source.user, s->offset + at, out, size);
}
static int member_read(Package *p, Member *m, uint64_t at, void *out, size_t size) {
    if (m->ncz && p->owner->active != m->ncz) {
        usbcart_ncz_release_cache(p->owner->active);
        p->owner->active = m->ncz;
    }
    return m->logical.read(m->logical.user, at, out, size);
}
static int package_read(void *user, uint64_t at, void *out, size_t size) {
    Package *p = user;
    if (at > p->size || size > p->size - at)
        return -1;
    uint8_t *dst = out;
    while (size) {
        size_t amount = size;
        if (at < p->header_size) {
            if (amount > p->header_size - at)
                amount = (size_t)(p->header_size - at);
            memcpy(dst, p->header + at, amount);
        } else {
            Member *m = NULL;
            uint64_t next = p->size;
            for (uint32_t i = 0; i < p->count; i++) {
                if (at >= p->members[i].at && at - p->members[i].at < p->members[i].logical.size) {
                    m = &p->members[i];
                    break;
                }
                if (p->members[i].at > at && p->members[i].at < next)
                    next = p->members[i].at;
            }
            if (m) {
                uint64_t within = at - m->at;
                if (amount > m->logical.size - within)
                    amount = (size_t)(m->logical.size - within);
                if (member_read(p, m, within, dst, amount))
                    return -1;
            } else {
                if (amount > next - at)
                    amount = (size_t)(next - at);
                memset(dst, 0, amount);
            }
        }
        if (!amount)
            return -1;
        at += amount;
        dst += amount;
        size -= amount;
    }
    return 0;
}
static void package_free(Package *p) {
    if (!p)
        return;
    for (uint32_t i = 0; i < p->count; i++) {
        usbcart_ncz_close(p->members[i].ncz);
        package_free(p->members[i].child);
    }
    free(p->members);
    free(p->header);
    free(p);
}
void usbcart_container_close(UsbCartContainer *c) {
    if (!c)
        return;
    package_free(c->package);
    free(c->prefix);
    free(c);
}

static Package *package_open(UsbCartContainer *owner, const UsbCartSource *source, int hfs, int root, char *err,
                             size_t err_size) {
    uint8_t head[16];
    if (source->size < 16 || source->read(source->user, 0, head, 16) ||
        memcmp(head, hfs ? "HFS0" : "PFS0", 4))
        return NULL;
    uint32_t count = le32(head + 4), strings = le32(head + 8);
    size_t entry_size = hfs ? 0x40 : 0x18;
    if (count > 0x1000 || strings > 0x100000)
        return NULL;
    size_t table_size = 16 + (size_t)count * entry_size + strings;
    if (table_size > source->size)
        return NULL;
    uint8_t *table = malloc(table_size);
    Package *p = calloc(1, sizeof(*p));
    if (!table || !p) {
        free(table);
        free(p);
        return NULL;
    }
    p->owner = owner;
    p->count = count;
    p->members = calloc(count ? count : 1, sizeof(Member));
    if (!p->members || source->read(source->user, 0, table, table_size))
        goto fail;
    size_t names = 0;
    for (uint32_t i = 0; i < count; i++) {
        Member *m = &p->members[i];
        const uint8_t *e = table + 16 + (size_t)i * entry_size;
        uint64_t off = le64(e), size = le64(e + 8);
        uint32_t name = le32(e + 16);
        if (off > source->size - table_size || size > source->size - table_size - off || name >= strings)
            goto fail;
        const char *nm = (const char *)table + 16 + (size_t)count * entry_size + name;
        const char *end = memchr(nm, 0, strings - name);
        if (!end || (size_t)(end - nm) >= sizeof(m->name))
            goto fail;
        memcpy(m->name, nm, (size_t)(end - nm) + 1);
        m->slice = (Slice){*source, table_size + off};
        m->logical = (UsbCartSource){slice_read, &m->slice, size};
        if (hfs) {
            m->hashed = le32(e + 20);
            m->hash_offset = le64(e + 24);
        }
        if (root) {
            /* XCZ partitions contain HFS0 members; require the known partition names. */
            if (strcmp(nm, "secure") && strcmp(nm, "normal") && strcmp(nm, "update"))
                goto fail;
            m->child = package_open(owner, &m->logical, 1, 0, err, err_size);
            if (!m->child)
                goto fail;
            m->logical = (UsbCartSource){package_read, m->child, m->child->size};
            m->hashed = (uint32_t)m->child->header_size;
            m->hash_offset = 0;
        } else if (suffix(nm, ".ncz")) {
            UsbCartSource raw = m->logical;
            if (usbcart_ncz_open(&raw, owner->ctr, &m->ncz, &m->logical, err, err_size))
                goto fail;
            memcpy(m->name + strlen(m->name) - 4, ".nca", 5);
        }
        names += strlen(m->name) + 1;
    }
    p->header_size = 16 + (size_t)count * entry_size + names;
    if (hfs)
        p->header_size = (size_t)align512(p->header_size);
    p->header = calloc(1, p->header_size);
    if (!p->header)
        goto fail;
    memcpy(p->header, hfs ? "HFS0" : "PFS0", 4);
    put32(p->header + 4, count);
    put32(p->header + 8, (uint32_t)(p->header_size - 16 - (size_t)count * entry_size));
    uint64_t cursor = p->header_size;
    uint32_t name_at = 0;
    for (uint32_t i = 0; i < count; i++) {
        Member *m = &p->members[i];
        if (hfs) {
            if (cursor > UINT64_MAX - 511)
                goto fail;
            cursor = align512(cursor);
        }
        m->at = cursor;
        if (m->logical.size > UINT64_MAX - cursor)
            goto fail;
        cursor += m->logical.size;
        uint8_t *e = p->header + 16 + (size_t)i * entry_size;
        put64(e, m->at - p->header_size);
        put64(e + 8, m->logical.size);
        put32(e + 16, name_at);
        char *name = (char *)p->header + 16 + (size_t)count * entry_size + name_at;
        strcpy(name, m->name);
        name_at += (uint32_t)strlen(name) + 1;
        if (hfs) {
            if (m->hashed > 0x100000 || m->hash_offset > m->logical.size ||
                m->hashed > m->logical.size - m->hash_offset)
                goto fail;
            put32(e + 20, m->hashed);
            put64(e + 24, m->hash_offset);
            uint8_t *hashed = malloc(m->hashed ? m->hashed : 1);
            if (!hashed)
                goto fail;
            int failed = member_read(p, m, m->hash_offset, hashed, m->hashed);
            if (!failed)
                usbcart_sha256(hashed, m->hashed, e + 32);
            free(hashed);
            if (failed)
                goto fail;
        }
    }
    if (hfs && cursor > UINT64_MAX - 511)
        goto fail;
    p->size = hfs ? align512(cursor) : cursor;
    free(table);
    return p;
fail:
    free(table);
    package_free(p);
    return NULL;
}

static int container_read(void *user, uint64_t at, void *out, size_t size) {
    UsbCartContainer *c = user;
    if (at > c->size || size > c->size - at)
        return -1;
    if (!size)
        return 0;
    uint8_t *dst = out;
    if (at < c->prefix_size) {
        size_t amount = c->prefix_size - (size_t)at;
        if (amount > size)
            amount = size;
        memcpy(dst, c->prefix + at, amount);
        dst += amount;
        at += amount;
        size -= amount;
    }
    if (!size)
        return 0;
    return package_read(c->package, at - c->prefix_size, dst, size);
}

int usbcart_container_open(const UsbCartSource *source, UsbCartNczCtr ctr, UsbCartContainer **out, UsbCartSource *decoded,
                       int *is_xci, char *err, size_t err_size) {
    if (!source || !source->read || !out || !decoded || !is_xci)
        return -1;
    *out = NULL;
    *decoded = (UsbCartSource){0};
    *is_xci = 0;
    UsbCartContainer *c = calloc(1, sizeof(*c));
    if (!c)
        return -1;
    c->ctr = ctr;
    uint8_t head[0x200];
    size_t amount = source->size < sizeof(head) ? (size_t)source->size : sizeof(head);
    if (amount < 16 || source->read(source->user, 0, head, amount))
        goto fail;
    if (!memcmp(head, "PFS0", 4))
        c->package = package_open(c, source, 0, 0, err, err_size);
    else {
        if (amount < sizeof(head) || memcmp(head + 0x100, "HEAD", 4))
            goto fail;
        uint64_t root = le64(head + 0x130);
        if (root < sizeof(head) || root > 0x100000 || root >= source->size || root % 512)
            goto fail;
        c->prefix_size = (size_t)root;
        c->prefix = malloc(c->prefix_size);
        if (!c->prefix || source->read(source->user, 0, c->prefix, c->prefix_size))
            goto fail;
        Slice slice = {*source, root};
        UsbCartSource root_source = {slice_read, &slice, source->size - root};
        c->package = package_open(c, &root_source, 1, 1, err, err_size);
        if (!c->package)
            goto fail;
        /* Flatten the temporary root slice from each direct child. */
        for (uint32_t i = 0; i < c->package->count; i++) {
            Member *m = &c->package->members[i];
            m->slice.source = *source;
            m->slice.offset += root;
        }
        *is_xci = 1;
    }
    if (!c->package || c->package->size > UINT64_MAX - c->prefix_size)
        goto fail;
    c->size = c->prefix_size + c->package->size;
    if (c->prefix) {
        uint64_t secure = 0;
        for (uint32_t i = 0; i < c->package->count; i++)
            if (!strcmp(c->package->members[i].name, "secure"))
                secure = c->prefix_size + c->package->members[i].at;
        if (!secure || secure / 512 > UINT32_MAX || c->size / 512 > UINT32_MAX)
            goto fail;
        put32(c->prefix + 0x104, (uint32_t)(secure / 512));
        put32(c->prefix + 0x118, (uint32_t)(c->size / 512 - 1));
        put64(c->prefix + 0x138, c->package->header_size);
        usbcart_sha256(c->package->header, c->package->header_size, c->prefix + 0x140);
    }
    *out = c;
    *decoded = (UsbCartSource){container_read, c, c->size};
    return 0;
fail:
    if (err && err_size && !err[0])
        snprintf(err, err_size, "Invalid NSZ/XCZ container");
    usbcart_container_close(c);
    return -1;
}
