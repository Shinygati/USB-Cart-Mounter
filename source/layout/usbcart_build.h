/*
 * USB Cart Mounter: builds a virtual game card layout (see common/usbcart_layout.h) from an image.
 *
 * Portable C (no libnx, no malloc-heavy work): runs in the overlay/sysmodule on the Switch and in
 * the PC tools. All image access goes through a read callback so the same code works for files on
 * the SD card, on the PC, or on a USB drive behind cm:usb.
 */
#pragma once

#include <stdint.h>
#include <stddef.h>
#include "../../common/usbcart_layout.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Returns 0 on success, non-zero on failure. Must read exactly `size` bytes. */
typedef int (*UsbCartReadFn)(void *user, uint64_t offset, void *buf, size_t size);

typedef struct {
    UsbCartReadFn read;
    void     *user;
    uint64_t  size;
} UsbCartSource;

typedef struct {
    char     name[0x100];
    uint64_t offset;   /* absolute offset in the image */
    uint64_t size;
} UsbCartEntry;

typedef struct {
    uint8_t *data;
    size_t   size;
} UsbCartBuffer;

/* Optional NCA header rewriter, set by the sysmodule when console keys are available.
 * `header` is the NCA's first 0xC00 bytes as stored (encrypted); `tickets` holds `ticket_count`
 * tickets of USBCART_TICKET_SIZE bytes each from the same image. Return 1 after rewriting the
 * header in place (e.g. title-key crypto -> standard crypto), 0 to leave it as is. */
#define USBCART_NCA_HEADER_SIZE 0xC00u
#define USBCART_TICKET_SIZE     0x2C0u
/* NCA header rewriter: 1 = rewritten, 0 = left as it is, USBCART_NCA_FIX_WRONG_KEYS /
 * USBCART_NCA_FIX_MISSING_KEY = refuse the game (keys cannot serve it). */
#define USBCART_NCA_FIX_WRONG_KEYS   (-1)
#define USBCART_NCA_FIX_MISSING_KEY  (-2)
typedef int (*UsbCartNcaFixFn)(void *user, uint8_t *header, const uint8_t *tickets, uint32_t ticket_count);
void usbcart_set_nca_fixer(UsbCartNcaFixFn fn, void *user);
/* Number of NCA headers the last usbcart_build_nsp_layout() call rewrote. */
uint32_t usbcart_last_fixed_count(void);

/* Lists the files of a PFS0 (NSP) starting at offset 0. *out must be freed with free(). */
int usbcart_pfs0_list(const UsbCartSource *src, UsbCartEntry **out, uint32_t *out_count, char *err, size_t err_size);

/* Builds the layout for an NSP. `sd_path` is stored in the layout (path of the image on the SD). */
int usbcart_build_nsp_layout(const UsbCartSource *src, const char *sd_path, UsbCartBuffer *out, char *err, size_t err_size);

/* XCI passthrough; accepts raw images and images with a 0x1000-byte key-area prefix.
 * Encrypted card-info bytes are explicitly marked; a firmware adapter must decrypt
 * them with the native FS path before returning a plaintext card-info command. */
int usbcart_build_xci_layout(const UsbCartSource *src, const char *path, UsbCartBuffer *out, char *err, size_t err_size);

void usbcart_buffer_free(UsbCartBuffer *buf);

/* Layout access (used by the PC tools now, and is the logic the FS hook will carry). */
int usbcart_layout_validate(const uint8_t *layout, size_t layout_size, char *err, size_t err_size);
int usbcart_layout_read(const uint8_t *layout, const UsbCartSource *image, uint64_t offset, void *buf, size_t size);

/* Reads the virtual card back through the layout like FS would and checks the card header, the root
   header hash and every HFS0 hash. Writes a short report. Returns the number of problems (0 = good). */
int usbcart_layout_verify(const uint8_t *layout, const UsbCartSource *image, char *report, size_t report_size);

/* Title id from a ticket's rights id (first 8 bytes, big endian). Returns 0 if the ticket is unreadable. */
uint64_t usbcart_ticket_title_id(const uint8_t *tik, size_t tik_size);

#ifdef __cplusplus
}
#endif
