/* SPDX-License-Identifier: GPL-2.0-only
 * USB Cart Mounter integration for hekate 6.5.5. No emuMMC code is modified. */
#include "usbcart_layout.h"
#include "usbcart236_layout.h"
#include "usbcart236_module.h"

static bool usbcart_is236;
static const u8 usbcart236_stock_fs_id[8] = {0x18,0xa5,0xc2,0x0a,0xca,0x04,0xad,0x0c};
static const u8 usbcart236_plain_fs_hash[32] = {0x87,0xd3,0xae,0xe8,0x06,0x9d,0xf4,0xb9,0xdb,0x0d,0x3f,0x52,0x3b,0xc9,0x6e,0xf0,0x4d,0x41,0xd4,0xe1,0xa1,0x67,0xf3,0xec,0xcb,0x01,0xbd,0x85,0x7a,0xd5,0x5e,0x41};
static const u8 *usbcart_current_kip_hash(void) { return usbcart_is236 ? usbcart236_kip_hash : usbcart_kip_hash; }
static u32 usbcart_fs_base(void) { return usbcart_is236 ? USBCART236_FS_BASE : USBCART_FS_BASE; }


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
    usbcart_is236 = false;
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
        usbcart_is236 = !memcmp(hash, usbcart236_stock_fs_id, 8) || !memcmp(hash, usbcart236_plain_fs_hash, 32);
        supported = usbcart_is236 || !memcmp(hash, usbcart_stock_fs_id, 8) || !memcmp(hash, usbcart_plain_fs_hash, 32);
        break;
    }
    if (!supported)
    {
        usbcart_boot_status("UNSUPPORTED: FS firmware/variant is not supported by this build. USB Cart Mounter disabled; booting the selected NAND normally.\n");
        gfx_printf("USB Cart Mounter: unsupported FS; skipping replacement.\n");
        return 0;
    }
    if (replacement->tid != 0x0100000000000000ULL || strcmp((char *)replacement->name, "FS") ||
        _pkg2_calc_kip1_size(replacement) != (usbcart_is236 ? USBCART236_KIP_SIZE : USBCART_KIP_SIZE) ||
        se_sha_hash_256_oneshot(hash, replacement, _pkg2_calc_kip1_size(replacement)) ||
        memcmp(hash, usbcart_current_kip_hash(), 32))
    {
        usbcart_boot_status("ERROR: FS KIP does not match this compatibility bootloader. Regenerate it with the matching USB Cart Mounter patcher.\n");
        return -1;
    }
    usbcart_active = true;
    usbcart_boot_status(usbcart_is236 ? "SUPPORTED: FS 23.6.0 exFAT; USB Cart Mounter enabled.\n" : "SUPPORTED: FS 23.5.0 exFAT; USB Cart Mounter enabled.\n");
    return 1;
}

static u32 usbcart_branch(u32 from, u32 to)
{
    return 0x14000000 | (((to - from) >> 2) & 0x03ffffff);
}

static int usbcart_inject_official_emummc(pkg2_kip1_info_t *ki)
{
    u32 size = 0, hash[8];
    const char *module_path = usbcart_is236 ? "bootloader/sys/usbcart-emummc-2360.kipm" : "bootloader/sys/emummc.kipm";
    u32 module_size = usbcart_is236 ? USBCART236_EMUMMC_SIZE : USBCART_EMUMMC_SIZE;
    u32 fs_base = usbcart_fs_base();
    u32 entry_branch = usbcart_is236 ? USBCART236_ENTRY_BRANCH : USBCART_ENTRY_BRANCH;
    u32 bridge_enter = usbcart_is236 ? USBCART236_BRIDGE_ENTER : USBCART_BRIDGE_ENTER;
    u32 bridge_resume = usbcart_is236 ? USBCART236_BRIDGE_RESUME : USBCART_BRIDGE_RESUME;
    u8 *module = sd_file_read(module_path, &size);
    if (!module) return 1;
    bool valid = size == module_size + sizeof(ki->kip1->caps) &&
        !se_sha_hash_256_oneshot(hash, module, size) && !memcmp(hash, (usbcart_is236 ? usbcart236_module_hash : usbcart_emummc_hash), 32);
    if (!valid)
    {
        free(module);
        usbcart_boot_status("ERROR: restore the matching emuMMC module from the release (23.5.0: official emummc.kipm; 23.6.0: usbcart-emummc-2360.kipm).\n");
        return 1;
    }
    u8 *text = ki->kip1->data;
    u32 original = *(u32 *)(text + fs_base);
    if ((original & 0xfc000000) != 0x14000000 || *(u32 *)text != 0xd10443ff ||
        *(u32 *)(text + entry_branch) != usbcart_branch(entry_branch, fs_base))
    {
        free(module);
        return 1;
    }
    for (u32 i = USBCART_PREFIX_SIZE; i < fs_base; i++)
        if (text[i]) { free(module); return 1; }

    /* emuMMC is copied byte-for-byte into its reserved area. The bridge briefly
     * separates RX mappings so official QueryMemory resolves its correct base. */
    memcpy(ki->kip1->caps, module, sizeof(ki->kip1->caps));
    memcpy(text + USBCART_PREFIX_SIZE, module + sizeof(ki->kip1->caps), module_size);
    free(module);
    s32 entry_displacement = (s32)(original << 6) >> 4;
    u32 native_entry = fs_base + entry_displacement;
    *(u32 *)text = usbcart_branch(0, bridge_enter);
    *(u32 *)(text + fs_base) = usbcart_branch(fs_base, bridge_resume);
    *(u32 *)(text + entry_branch) = usbcart_branch(entry_branch, native_entry);
    return 0;
}

/* Normal 23.6.0 emuMMC entries use the same verified upstream module. */
static int usbcart_inject_236_emummc(pkg2_kip1_info_t *ki)
{
    u32 size = 0, hash[8];
    u8 *module = sd_file_read("bootloader/sys/usbcart-emummc-2360.kipm", &size);
    if (!module) return 1;
    bool valid = size == USBCART236_EMUMMC_SIZE + sizeof(ki->kip1->caps) &&
        !se_sha_hash_256_oneshot(hash, module, size) && !memcmp(hash, usbcart236_module_hash, 32);
    free(module);
    if (!valid) return 1;
    return _kipm_inject("bootloader/sys/usbcart-emummc-2360.kipm", "FS", ki);
}
