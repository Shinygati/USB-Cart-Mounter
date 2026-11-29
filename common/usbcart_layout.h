/*
 * USB Cart Mounter: card layout file format.
 *
 * A layout describes a *virtual game card image* (laid out exactly like an XCI / a raw card dump
 * without the key area) as a sorted list of extents. Each extent says where its bytes come from:
 *   - ZERO  : padding,
 *   - BLOB  : synthesized bytes stored inside the layout file (card header, HFS0 headers),
 *   - IMAGE : bytes copied 1:1 from the source image (NSP/XCI) at src_offset.
 *
 * The overlay/sysmodule builds the layout (usbcart_build.c) and writes it to USBCART_LAYOUT_PATH. The FS
 * hook only has to load it and answer card reads with a binary search over the extents, so the
 * code living inside FS stays small and never has to parse NSPs, tickets or HFS0 itself.
 *
 * Plain C with fixed-size types: shared by the PC tools, the libnx side and the FS hook.
 */
#pragma once

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define USBCART_LAYOUT_MAGIC      0x4C4D4356u  /* "VCML" */
#define USBCART_LAYOUT_VERSION    1u
#define USBCART_LAYOUT_PATH       "/config/usbcart/card.layout"   /* on the SD card */

#define USBCART_PAGE_SIZE         0x200u       /* game card page */
#define USBCART_CERT_OFFSET       0x7000u      /* card certificate page in an XCI */
#define USBCART_ROOT_HFS0_OFFSET  0xF000u      /* where real cards / XCIs put the root HFS0 */
#define USBCART_SECURE_ALIGN      0x8000u      /* secure area start alignment (real cards) */

enum {
    USBCART_SRC_ZERO  = 0,
    USBCART_SRC_BLOB  = 1,
    USBCART_SRC_IMAGE = 2,
};

enum {
    USBCART_KIND_XCI = 0,
    USBCART_KIND_NSP = 1,
};

enum {
    USBCART_FLAG_HAS_TICKETS = 1u << 0,   /* image contains .tik files: import them into es before inserting */
    USBCART_FLAG_TITLEKEY    = 1u << 1,   /* at least one NCA uses titlekey crypto (rights id set)          */
    USBCART_FLAG_ENCRYPTED_CARD_INFO = 1u << 2, /* XCI header info is ciphertext, not plaintext */
};

typedef struct {
    uint32_t magic;               /* USBCART_LAYOUT_MAGIC                                   */
    uint32_t version;             /* USBCART_LAYOUT_VERSION                                 */
    uint32_t header_size;         /* sizeof(UsbCartLayoutHeader)                            */
    uint32_t kind;                /* USBCART_KIND_*                                         */

    uint64_t virtual_size;        /* size of the virtual card image, page aligned       */
    uint64_t secure_area_offset;  /* byte offset of the secure area (secure HFS0)       */
    uint64_t image_size;          /* size of the source image file                      */
    uint64_t application_id;      /* from the ticket's rights id, 0 if unknown          */

    uint32_t extent_count;
    uint32_t extents_offset;      /* from the start of the file                         */
    uint32_t blob_size;
    uint32_t blob_offset;         /* from the start of the file                         */
    uint32_t ticket_count;
    uint32_t flags;               /* USBCART_FLAG_*                                         */
    uint32_t nca_count;
    uint32_t reserved0;

    uint8_t  card_header[0x200];  /* page 0: RSA signature (zero) + CardHeader ("HEAD") */
    uint8_t  card_info[0x70];     /* CardHeaderEncryptedData, *plaintext*               */
    uint8_t  reserved1[0x10];
    uint8_t  card_cert[0x200];    /* T1 card certificate page (0xFF = none)              */
    uint8_t  card_id_set[0x10];   /* CardId1, CardId2, CardId3 (0xC bytes) + padding     */
    char     image_path[0x300];   /* source image, path on the SD card ("/...")          */
    uint8_t  reserved2[0x420];
} UsbCartLayoutHeader;

typedef struct {
    uint64_t virt_offset;
    uint64_t size;
    uint64_t src_offset;          /* offset in the image (IMAGE) or in the blob (BLOB)  */
    uint32_t source;              /* USBCART_SRC_*                                          */
    uint32_t reserved;
} UsbCartExtent;

#ifdef __cplusplus
static_assert(sizeof(UsbCartLayoutHeader) == 0xC00, "UsbCartLayoutHeader size");
static_assert(sizeof(UsbCartExtent) == 0x20, "UsbCartExtent size");
#else
_Static_assert(sizeof(UsbCartLayoutHeader) == 0xC00, "UsbCartLayoutHeader size");
_Static_assert(sizeof(UsbCartExtent) == 0x20, "UsbCartExtent size");
#endif

#ifdef __cplusplus
}
#endif
