#include "usbcart_fs_backend.h"
#include <limits.h>
#include <string.h>

static void publish(UsbCartFsBackend *b, const UsbCartCardInfo *next) {
    int changed =
        !b->initialized || b->info.generation != next->generation || b->info.inserted != next->inserted;
    b->info = *next;
    b->initialized = 1;
    if (changed && b->transport.changed)
        b->transport.changed(b->transport.user, next->generation, next->inserted != 0);
}

UsbCartFsResult usbcartFsBackendInit(UsbCartFsBackend *b, const UsbCartFsTransport *t) {
    if (!b || !t || !t->get_info || !t->read)
        return UsbCartFs_InvalidArgument;
    memset(b, 0, sizeof(*b));
    b->transport = *t;
    return 0;
}

UsbCartFsResult usbcartFsBackendRefresh(UsbCartFsBackend *b) {
    if (!b || !b->transport.get_info)
        return UsbCartFs_InvalidArgument;
    UsbCartCardInfo next = {0};
    UsbCartFsResult rc = b->transport.get_info(b->transport.user, &next);
    if (!rc && next.inserted &&
        (next.inserted != 1 || next.virtual_size < USBCART_CARD_PAGE_SIZE ||
         (next.virtual_size % USBCART_CARD_PAGE_SIZE) || next.secure_area_offset >= next.virtual_size ||
         (next.secure_area_offset % USBCART_CARD_PAGE_SIZE) || memcmp(next.card_header + 0x100, "HEAD", 4)))
        rc = UsbCartFs_InvalidCard;
    if (rc) {
        /* A transport failure removes the cached card; never retain stale media. */
        memset(&next, 0, sizeof(next));
        next.generation = b->info.generation;
    }
    publish(b, &next);
    return rc;
}

static UsbCartFsResult check(UsbCartFsBackend *b, uint32_t generation) {
    if (!b || !b->initialized || !b->info.inserted)
        return UsbCartFs_NoCard;
    return b->info.generation == generation ? 0 : UsbCartFs_StaleCard;
}

UsbCartFsResult usbcartFsBackendOpen(UsbCartFsBackend *b, uint32_t *generation) {
    if (!generation)
        return UsbCartFs_InvalidArgument;
    UsbCartFsResult rc = usbcartFsBackendRefresh(b);
    if (rc)
        return rc;
    if (!b->info.inserted)
        return UsbCartFs_NoCard;
    *generation = b->info.generation;
    return 0;
}

UsbCartFsResult usbcartFsBackendRead(UsbCartFsBackend *b, uint32_t generation, uint64_t offset, void *buffer,
                             size_t size) {
    if (!buffer && size)
        return UsbCartFs_InvalidArgument;
    UsbCartFsResult rc = check(b, generation);
    if (rc)
        return rc;
    if (offset > b->info.virtual_size || size > b->info.virtual_size - offset)
        return UsbCartFs_InvalidArgument;
    uint8_t *dst = buffer;
    size_t done = 0;
    while (done < size) {
        size_t amount = size - done;
        if (amount > USBCART_CARD_READ_MAX)
            amount = USBCART_CARD_READ_MAX;
        UsbCartCardReadRequest req = {offset + done, generation, 0};
        rc = b->transport.read(b->transport.user, &req, dst + done, amount);
        if (rc) {
            /* Partial reads must not look like a successful card read. The firmware
             * adapter must propagate the result, and never retry on physical media. */
            memset(buffer, 0, size);
            UsbCartCardInfo removed = {0};
            removed.generation = b->info.generation;
            publish(b, &removed);
            return rc;
        }
        done += amount;
    }
    return 0;
}

UsbCartFsResult usbcartFsBackendReadPages(UsbCartFsBackend *b, uint32_t generation, uint64_t page, uint64_t count,
                                  void *buffer, size_t capacity) {
    if (page > UINT64_MAX / USBCART_CARD_PAGE_SIZE || count > SIZE_MAX / USBCART_CARD_PAGE_SIZE)
        return UsbCartFs_InvalidArgument;
    size_t size = (size_t)count * USBCART_CARD_PAGE_SIZE;
    if (size > capacity)
        return UsbCartFs_InvalidArgument;
    return usbcartFsBackendRead(b, generation, page * USBCART_CARD_PAGE_SIZE, buffer, size);
}

UsbCartFsResult usbcartFsBackendCardInfo(UsbCartFsBackend *b, uint32_t generation, UsbCartCardInfo *out) {
    if (!out)
        return UsbCartFs_InvalidArgument;
    UsbCartFsResult rc = check(b, generation);
    if (!rc)
        *out = b->info;
    return rc;
}

UsbCartFsResult usbcartFsBackendPlainInfo(UsbCartFsBackend *b, uint32_t generation, void *out, size_t size) {
    if (!out || size != sizeof(b->info.card_info))
        return UsbCartFs_InvalidArgument;
    UsbCartFsResult rc = check(b, generation);
    if (rc)
        return rc;
    if (b->info.flags & USBCART_CARD_INFO_ENCRYPTED)
        return UsbCartFs_EncryptedInfo;
    memcpy(out, b->info.card_info, size);
    return 0;
}
