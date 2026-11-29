/*
 * USB Cart Mounter: title-key NCAs -> standard-crypto NCAs, like a real game card.
 *
 * eShop NSPs encrypt each NCA with a per-title key from a ticket. Game cards never do: their NCAs
 * carry the key in the NCA header's key area. Some titles (seen: GTA San Andreas DE with its update)
 * only launch from a card in that form, so with console keys available the layout builder rewrites
 * every title-key NCA header: rights id cleared, decrypted title key stored in key area slot 2
 * (encrypted with the application key-area key), header re-encrypted. Only the 0xC00-byte header
 * changes; the FS payload accepts the now-unsigned header (see fs_hook: NCA header signature).
 *
 * Keys come from a Lockpick_RCM prod.keys file on the SD card. Portable C (host-tested).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define USBCART_KEY_GENERATIONS 0x20u

typedef struct {
    uint8_t  header_key[32];
    uint8_t  titlekek[USBCART_KEY_GENERATIONS][16];
    uint8_t  key_area_key_application[USBCART_KEY_GENERATIONS][16];
    int      has_header_key;
    uint32_t has_titlekek;  /* bit per generation */
    uint32_t has_kaek;      /* bit per generation */
    /* Cross-check (prod.keys lists the master keys and the key sources the keys above are
     * derived from): bit per generation whose titlekek / key-area key were re-derived and
     * matched; header_verified when header_key was. Wiped after parsing. */
    uint8_t  master_key[USBCART_KEY_GENERATIONS][16];
    uint32_t has_master_key;
    uint8_t  titlekek_source[16], kaek_source[16], kek_gen_source[16], key_gen_source[16];
    uint8_t  header_kek_source[16], header_key_source[32];
    uint32_t has_sources;   /* USBCART_SRC_* bits */
    uint32_t verified_titlekek, verified_kaek;
    int      header_verified;
    /* Statistics of the last builds (for the log). */
    uint32_t fixed, skipped_no_ticket, skipped_personalized, skipped_no_key;
} UsbCartKeys;

/* usbcart_keys_parse results. */
#define USBCART_KEYS_OK            0
#define USBCART_KEYS_INCOMPLETE  (-1) /* no header_key, or no titlekek + key-area key pair      */
#define USBCART_KEYS_CORRUPT     (-2) /* a key does not match what its master key + source give */

/* Parses prod.keys text ("name = hex" lines). Every titlekek_XX, key_area_key_application_XX and
 * the header_key are re-derived from master_key_XX and the *_source keys when the file lists
 * them (Lockpick_RCM does); one mismatch makes the whole file USBCART_KEYS_CORRUPT. */
int usbcart_keys_parse(UsbCartKeys *keys, const char *text, size_t length);

/* usbcart_nca_fix results besides 1 (rewritten) and 0 (left as it is). The layout builder
 * refuses the game on these. */
#ifndef USBCART_NCA_FIX_WRONG_KEYS
#define USBCART_NCA_FIX_WRONG_KEYS   (-1) /* header_key does not decrypt this NCA header       */
#define USBCART_NCA_FIX_MISSING_KEY  (-2) /* no titlekek / key-area key for its key generation */
#endif

/* UsbCartNcaFixFn for usbcart_set_nca_fixer(); `user` is a UsbCartKeys. */
int usbcart_nca_fix(void *user, uint8_t *header, const uint8_t *tickets, uint32_t ticket_count);

/* Exposed for tests. */
void usbcart_aes128_encrypt_block(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]);
void usbcart_aes128_decrypt_block(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]);
void usbcart_nca_header_crypt(const uint8_t header_key[32], uint8_t *header, size_t size, int encrypt);

#ifdef __cplusplus
}
#endif
