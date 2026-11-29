/*
 * USB Cart Mounter: Switch-side "prepare a card" step (libnx).
 *
 * Called by the overlay (later possibly a small sysmodule) when the user picks a game:
 *   1. builds the layout for the image (usbcart_build.c),
 *   2. imports the image's tickets into es (titlekey NCAs need them, exactly like an install),
 *   3. writes the layout atomically to sdmc:/config/usbcart/card.layout.
 * After that the patched FS only has to notice the new layout and "insert" the card.
 */
#pragma once

#include <switch.h>
#include "../layout/usbcart_build.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    u64  application_id;
    u32  nca_count;
    u32  tickets_imported;
    u32  tickets_failed;
    Result last_ticket_result;
    char message[256];   /* human readable result / error, for the overlay */
} UsbCartMountResult;

/* `sd_path` is a path on the SD card, e.g. "/switch/games/Foo.nsp" (no "sdmc:" prefix). */
Result usbcartPrepareCard(const char *sd_path, UsbCartMountResult *out);

/* Imports every .tik (+ matching .cert) of the NSP behind `src` into es. Counts go into `out`. */
void usbcartImportTickets(const UsbCartSource *src, UsbCartMountResult *out);

/* Load each ticket/cert before yielding the card lock around ES IPC. Resume must
 * reacquire the lock and return nonzero only if the source generation is unchanged. */
void usbcartImportTicketsYielding(const UsbCartSource *src, UsbCartMountResult *out,
                             void (*yield)(void *), int (*resume)(void *), void *user);

/* Writes sdmc:/config/usbcart/card.layout atomically (fsdev "sdmc" must be mounted). */
Result usbcartWriteLayoutFile(const void *data, size_t size);

/* Removes the layout (the hook then reports the card as removed). Tickets stay installed. */
Result usbcartEjectCard(void);

#ifdef __cplusplus
}
#endif
