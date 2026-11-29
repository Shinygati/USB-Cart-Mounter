/* USB Cart Mounter: Switch-side card preparation. See usbcart_mount.h. */
#include "usbcart_mount.h"
#include "../layout/usbcart_build.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define USBCART_MODULE        0x1CA
#define USBCART_RESULT(desc)  MAKERESULT(USBCART_MODULE, desc)

enum {
    UsbCartDesc_OpenFailed   = 1,
    UsbCartDesc_BuildFailed  = 2,
    UsbCartDesc_WriteFailed  = 3,
    UsbCartDesc_OutOfMemory  = 4,
};

static int file_read(void *user, uint64_t offset, void *buf, size_t size) {
    FILE *f = (FILE *)user;
    if (fseeko(f, (off_t)offset, SEEK_SET) != 0) return -1;
    return fread(buf, 1, size, f) == size ? 0 : -1;
}

static int ends_with(const char *s, const char *suffix) {
    const size_t a = strlen(s), b = strlen(suffix);
    return a >= b && strcasecmp(s + a - b, suffix) == 0;
}

/* es cmd 1: ImportTicket(InBuffer ticket, InBuffer cert). Same call as Virtual Game Card Manager. */
static Result import_ticket(const void *tik, size_t tik_size, const void *cert, size_t cert_size) {
    Service es;
    Result rc = smGetService(&es, "es");
    if (R_FAILED(rc)) return rc;
    rc = serviceDispatch(&es, 1,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In, SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
        .buffers      = { { tik, tik_size }, { cert, cert_size } },
    );
    serviceClose(&es);
    return rc;
}

void usbcartImportTicketsYielding(const UsbCartSource *src, UsbCartMountResult *out,
                             void (*yield)(void *), int (*resume)(void *), void *user) {
    if ((yield == NULL) != (resume == NULL)) return;
    UsbCartEntry *files = NULL;
    uint32_t count = 0;
    char err[128];
    if (usbcart_pfs0_list(src, &files, &count, err, sizeof(err)) != 0) return;

    for (uint32_t i = 0; i < count; i++) {
        const UsbCartEntry *t = &files[i];
        if (!ends_with(t->name, ".tik") || t->size == 0 || t->size > 0x1000) continue;

        /* Matching "<rights id>.cert"; fall back to any cert in the package. */
        const UsbCartEntry *c = NULL;
        const size_t stem = strlen(t->name) - 4;
        for (uint32_t j = 0; j < count; j++) {
            if (ends_with(files[j].name, ".cert") && strncasecmp(files[j].name, t->name, stem) == 0) { c = &files[j]; break; }
        }
        for (uint32_t j = 0; j < count && c == NULL; j++) {
            if (ends_with(files[j].name, ".cert")) c = &files[j];
        }
        if (c == NULL || c->size == 0 || c->size > 0x2000) { out->tickets_failed++; continue; }

        void *tik = malloc((size_t)t->size), *cert = malloc((size_t)c->size);
        Result rc = USBCART_RESULT(UsbCartDesc_OutOfMemory);
        int current = 1;
        if (tik && cert && src->read(src->user, t->offset, tik, (size_t)t->size) == 0 && src->read(src->user, c->offset, cert, (size_t)c->size) == 0) {
            if (yield) yield(user);
            rc = import_ticket(tik, (size_t)t->size, cert, (size_t)c->size);
            if (resume) current = resume(user);
        }
        free(tik);
        free(cert);
        if (R_SUCCEEDED(rc)) {
            out->tickets_imported++;
        } else {
            out->tickets_failed++;
            out->last_ticket_result = rc;
        }
        if (!current) break;
    }
    free(files);
}

void usbcartImportTickets(const UsbCartSource *src, UsbCartMountResult *out) {
    usbcartImportTicketsYielding(src, out, NULL, NULL, NULL);
}

Result usbcartWriteLayoutFile(const void *data, size_t size) {
    mkdir("sdmc:/config", 0777);
    mkdir("sdmc:/config/usbcart", 0777);
    const char *tmp = "sdmc:" USBCART_LAYOUT_PATH ".tmp";
    const char *dst = "sdmc:" USBCART_LAYOUT_PATH;

    FILE *f = fopen(tmp, "wb");
    if (!f) return USBCART_RESULT(UsbCartDesc_WriteFailed);
    const int ok = fwrite(data, 1, size, f) == size;
    fclose(f);
    if (!ok) { remove(tmp); return USBCART_RESULT(UsbCartDesc_WriteFailed); }

    /* FS rename does not replace: remove the old layout first. */
    remove(dst);
    if (rename(tmp, dst) != 0) { remove(tmp); return USBCART_RESULT(UsbCartDesc_WriteFailed); }
    return 0;
}

Result usbcartPrepareCard(const char *sd_path, UsbCartMountResult *out) {
    memset(out, 0, sizeof(*out));

    char full[0x320];
    snprintf(full, sizeof(full), "sdmc:%s", sd_path);
    FILE *f = fopen(full, "rb");
    if (!f) {
        snprintf(out->message, sizeof(out->message), "Cannot open %s", sd_path);
        return USBCART_RESULT(UsbCartDesc_OpenFailed);
    }
    fseeko(f, 0, SEEK_END);
    UsbCartSource src = { .read = file_read, .user = f, .size = (uint64_t)ftello(f) };

    char err[200] = {0};
    UsbCartBuffer layout;
    if (!ends_with(sd_path, ".nsp")) {
        fclose(f);
        snprintf(out->message, sizeof(out->message), "Only .nsp is supported so far");
        return USBCART_RESULT(UsbCartDesc_BuildFailed);
    }
    if (usbcart_build_nsp_layout(&src, sd_path, &layout, err, sizeof(err)) != 0) {
        fclose(f);
        snprintf(out->message, sizeof(out->message), "%s", err);
        return USBCART_RESULT(UsbCartDesc_BuildFailed);
    }

    const UsbCartLayoutHeader *h = (const UsbCartLayoutHeader *)layout.data;
    out->application_id = h->application_id;
    out->nca_count = h->nca_count;

    /* Tickets first: by the time FS shows the card, ns/es must be able to find the title keys. */
    if (h->flags & USBCART_FLAG_HAS_TICKETS) usbcartImportTickets(&src, out);
    fclose(f);

    const Result rc = usbcartWriteLayoutFile(layout.data, layout.size);
    usbcart_buffer_free(&layout);
    if (R_FAILED(rc)) {
        snprintf(out->message, sizeof(out->message), "Cannot write %s", USBCART_LAYOUT_PATH);
        return rc;
    }
    if (out->tickets_failed) {
        snprintf(out->message, sizeof(out->message), "Card ready, but %u ticket(s) failed (0x%x)", out->tickets_failed, out->last_ticket_result);
    } else {
        snprintf(out->message, sizeof(out->message), "Card ready: %u NCA(s), %u ticket(s)", out->nca_count, out->tickets_imported);
    }
    return 0;
}

Result usbcartEjectCard(void) {
    remove("sdmc:" USBCART_LAYOUT_PATH);
    return 0;
}
