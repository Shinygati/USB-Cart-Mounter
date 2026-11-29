/* Random access to an NCZ member. Decoded bytes are re-encrypted with the
 * section key/counter embedded by the NCZ encoder to recover original NCA bytes.
 * No console keys are stored here. Caller serializes reads. */
#pragma once
#include "usbcart_build.h"
typedef struct UsbCartNcz UsbCartNcz;
typedef int (*UsbCartNczCtr)(const uint8_t key[16], const uint8_t counter[16], uint64_t nca_offset, void *data,
                         size_t size);
int usbcart_ncz_open(const UsbCartSource *source, UsbCartNczCtr ctr, UsbCartNcz **out, UsbCartSource *decoded, char *err,
                 size_t err_size);
void usbcart_ncz_close(UsbCartNcz *ncz);
/* Release decoding buffers when switching members; the parsed index remains. */
void usbcart_ncz_release_cache(UsbCartNcz *ncz);
