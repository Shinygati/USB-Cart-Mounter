#pragma once
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t h[8];
    uint64_t len;
    uint8_t  buf[64];
    size_t   fill;
} UsbCartSha256;

void usbcart_sha256_init(UsbCartSha256 *s);
void usbcart_sha256_update(UsbCartSha256 *s, const void *data, size_t size);
void usbcart_sha256_final(UsbCartSha256 *s, uint8_t out[32]);
void usbcart_sha256(const void *data, size_t size, uint8_t out[32]);

#ifdef __cplusplus
}
#endif
