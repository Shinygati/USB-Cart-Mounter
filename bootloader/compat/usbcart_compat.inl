/* SPDX-License-Identifier: GPL-2.0-only
 * USB Cart Mounter integration for hekate 6.5.5. No emuMMC code is modified. */
#include "usbcart_layout.h"

static bool usbcart_active;
static const u8 usbcart_stock_fs_id[8] = {0x7b,0x90,0x28,0x37,0xf2,0x00,0x27,0x49};
static const u8 usbcart_plain_fs_hash[32] = {
    0x32,0x42,0xeb,0xce,0x2e,0xac,0x25,0x8b,0xd3,0x5c,0xac,0x7b,0xc1,0x11,0xba,0xc6,
    0x65,0xcb,0x0c,0x6e,0x07,0xf6,0x80,0xa4,0xfe,0x5f,0xcc,0xf9,0xb1,0x1d,0x69,0x36
};

static void usbcart_boot_status(const char *message)
{
    f_mkdir("config");
    f_mkdir("config/usbcart");
    sd_save_to_file(message, strlen(message), "config/usbcart/boot_status.txt");
}

void pkg2_usbcart_begin(bool enabled)
{
    usbcart_active = false;
    if (enabled)
        usbcart_boot_status("PENDING: checking FS firmware compatibility.\n");
    else
        usbcart_boot_status("DISABLED: normal boot entry; USB Cart Mounter not requested.\n");
}

/* Before replacement, fingerprint the FS from the selected NAND. A mismatch
 * skips only USB Cart Mounter; the original boot target/config is retained. */
int pkg2_usbcart_prepare(link_t *info, pkg2_kip1_t *replacement)
{
    if (usbcart_active) return -1; /* Multiple FS overrides are ambiguous. */
    bool supported = false;
    u32 hash[8];
    LIST_FOREACH_ENTRY(pkg2_kip1_info_t, ki, info, link)
    {
        if (ki->kip1->tid != 0x0100000000000000ULL) continue;
        if (se_sha_hash_256_oneshot(hash, ki->kip1, ki->size)) return -1;
        supported = !memcmp(hash, usbcart_stock_fs_id, 8) || !memcmp(hash, usbcart_plain_fs_hash, 32);
        break;
    }
    if (!supported)
    {
        usbcart_boot_status("UNSUPPORTED: FS firmware/variant is not 23.5.0 exFAT. USB Cart Mounter disabled; booting the selected NAND normally.\n");
        gfx_printf("USB Cart Mounter: unsupported FS; skipping replacement.\n");
        return 0;
    }
    if (replacement->tid != 0x0100000000000000ULL || strcmp((char *)replacement->name, "FS") ||
        _pkg2_calc_kip1_size(replacement) != USBCART_KIP_SIZE ||
        se_sha_hash_256_oneshot(hash, replacement, USBCART_KIP_SIZE) ||
        memcmp(hash, usbcart_kip_hash, 32))
    {
        usbcart_boot_status("ERROR: FS KIP does not match this compatibility bootloader. Regenerate it with the matching USB Cart Mounter patcher.\n");
        return -1;
    }
    usbcart_active = true;
    usbcart_boot_status("SUPPORTED: FS 23.5.0 exFAT; USB Cart Mounter enabled.\n");
    return 1;
}

static u32 usbcart_branch(u32 from, u32 to)
{
    return 0x14000000 | (((to - from) >> 2) & 0x03ffffff);
}

static int usbcart_inject_official_emummc(pkg2_kip1_info_t *ki)
{
    u32 size = 0, hash[8];
    u8 *module = sd_file_read("bootloader/sys/emummc.kipm", &size);
    if (!module) return 1;
    bool valid = size == USBCART_EMUMMC_SIZE + sizeof(ki->kip1->caps) &&
        !se_sha_hash_256_oneshot(hash, module, size) && !memcmp(hash, usbcart_emummc_hash, 32);
    if (!valid)
    {
        free(module);
        usbcart_boot_status("ERROR: restore the official hekate 6.5.5 bootloader/sys/emummc.kipm.\n");
        return 1;
    }
    u8 *text = ki->kip1->data;
    u32 original = *(u32 *)(text + USBCART_FS_BASE);
    if ((original & 0xfc000000) != 0x14000000 || *(u32 *)text != 0xd10443ff ||
        *(u32 *)(text + USBCART_ENTRY_BRANCH) != usbcart_branch(USBCART_ENTRY_BRANCH, USBCART_FS_BASE))
    {
        free(module);
        return 1;
    }
    for (u32 i = USBCART_PREFIX_SIZE; i < USBCART_FS_BASE; i++)
        if (text[i]) { free(module); return 1; }

    /* emuMMC is copied byte-for-byte into its reserved area. The bridge briefly
     * separates RX mappings so official QueryMemory resolves its correct base. */
    memcpy(ki->kip1->caps, module, sizeof(ki->kip1->caps));
    memcpy(text + USBCART_PREFIX_SIZE, module + sizeof(ki->kip1->caps), USBCART_EMUMMC_SIZE);
    free(module);
    s32 entry_displacement = (s32)(original << 6) >> 4;
    u32 native_entry = USBCART_FS_BASE + entry_displacement;
    *(u32 *)text = usbcart_branch(0, USBCART_BRIDGE_ENTER);
    *(u32 *)(text + USBCART_FS_BASE) = usbcart_branch(USBCART_FS_BASE, USBCART_BRIDGE_RESUME);
    *(u32 *)(text + USBCART_ENTRY_BRANCH) = usbcart_branch(USBCART_ENTRY_BRANCH, native_entry);
    return 0;
}
