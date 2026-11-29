#pragma once
#include "usbcart_ncz.h"
typedef struct UsbCartContainer UsbCartContainer;
/* Builds a virtual decompressed PFS0 (NSZ) or XCI (XCZ), without writing a
 * decompressed copy. Only one NCZ member retains decoding buffers at a time. */
int usbcart_container_open(const UsbCartSource *source, UsbCartNczCtr ctr, UsbCartContainer **out, UsbCartSource *decoded,
                       int *is_xci, char *err, size_t err_size);
void usbcart_container_close(UsbCartContainer *container);
