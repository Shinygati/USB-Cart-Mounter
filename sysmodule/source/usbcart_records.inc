/*
 * USB Cart Mounter: HOME application record repair before a card is inserted (ported from CartMount v1,
 * cm_records.cpp). An installed update / DLC only attaches to a game card if ns's application
 * record lists it together with the base game on GameCard storage. Before the virtual card appears
 * the record is checked and, only when something is missing or points at the wrong storage,
 * rewritten (ns IApplicationManagerInterface 17 ListApplicationRecordContentMeta,
 * 27 DeleteApplicationRecord, 16 PushApplicationRecord).
 *
 * Runs on the inserting thread (ncm / ns IPC only, never the SD card or FS game card paths).
 */

#define USBCART_META_APPLICATION  0x80
#define USBCART_META_PATCH        0x81
#define USBCART_STORAGE_GAMECARD  2
#define USBCART_MAX_RECORDS       128
#define USBCART_MAX_ADDONS        64

typedef struct { NcmContentMetaKey key; u8 storage_id; u8 reserved[7]; } UsbCartRecord;
_Static_assert(sizeof(UsbCartRecord) == 0x18, "ns ContentStorageRecord");

typedef struct { NcmContentMetaKey key; u8 storage; } UsbCartFound;

static bool usbcartSameKey(const NcmContentMetaKey *a, const NcmContentMetaKey *b) {
    return a->id == b->id && a->version == b->version && a->type == b->type;
}

/* Newest key for `id` on the SD card / system memory. */
static bool usbcartFindLatest(u64 id, UsbCartFound *out) {
    bool found = false;
    const NcmStorageId storages[] = { NcmStorageId_SdCard, NcmStorageId_BuiltInUser };
    for (size_t i = 0; i < 2; i++) {
        NcmContentMetaDatabase db;
        if (R_FAILED(ncmOpenContentMetaDatabase(&db, storages[i]))) continue;
        NcmContentMetaKey key;
        memset(&key, 0, sizeof(key));
        if (R_SUCCEEDED(ncmContentMetaDatabaseGetLatestContentMetaKey(&db, &key, id)) && (!found || key.version > out->key.version)) {
            out->key = key;
            out->storage = (u8)storages[i];
            found = true;
        }
        ncmContentMetaDatabaseClose(&db);
    }
    return found;
}

/* Every installed DLC of the application (newest version per id). */
static u32 usbcartFindAddOns(u64 application_id, UsbCartFound *out, u32 max) {
    u32 count = 0;
    static NcmContentMetaKey keys[256];
    const NcmStorageId storages[] = { NcmStorageId_SdCard, NcmStorageId_BuiltInUser };
    for (size_t s = 0; s < 2; s++) {
        NcmContentMetaDatabase db;
        if (R_FAILED(ncmOpenContentMetaDatabase(&db, storages[s]))) continue;
        s32 total = 0, written = 0;
        if (R_SUCCEEDED(ncmContentMetaDatabaseList(&db, &total, &written, keys, 256, NcmContentMetaType_AddOnContent, 0,
                                                   application_id + 0x1000, application_id + 0x1FFF, NcmContentInstallType_Full))) {
            for (s32 i = 0; i < written; i++) {
                bool merged = false;
                for (u32 j = 0; j < count; j++) {
                    if (out[j].key.id != keys[i].id) continue;
                    if (keys[i].version > out[j].key.version) { out[j].key = keys[i]; out[j].storage = (u8)storages[s]; }
                    merged = true;
                }
                if (!merged && count < max) { out[count].key = keys[i]; out[count].storage = (u8)storages[s]; count++; }
            }
        }
        ncmContentMetaDatabaseClose(&db);
    }
    return count;
}

/* Adds `key` on `storage`, replacing older versions of the same content. */
static bool usbcartEnsure(UsbCartRecord *r, s32 *count, const NcmContentMetaKey *key, u8 storage) {
    for (s32 i = 0; i < *count; i++) {
        if (!usbcartSameKey(&r[i].key, key)) continue;
        if (r[i].storage_id == storage) return false;
        r[i].storage_id = storage;
        return true;
    }
    for (s32 i = 0; i < *count; ) {
        if (r[i].key.id == key->id && r[i].key.type == key->type) { memmove(&r[i], &r[i + 1], (size_t)(*count - i - 1) * sizeof(*r)); (*count)--; }
        else i++;
    }
    if (*count >= USBCART_MAX_RECORDS) return false;
    memset(&r[*count], 0, sizeof(*r));
    r[*count].key = *key;
    r[*count].storage_id = storage;
    (*count)++;
    return true;
}

/* Writes a short summary ("update v524288, 1 DLC") of what is attached; empty if nothing. */
static void usbcartRefreshApplicationRecord(u64 application_id, char *summary, size_t summary_size) {
    summary[0] = 0;
    if (application_id == 0) return;
    if (R_FAILED(ncmInitialize())) { logLine("records: ncm unavailable"); return; }

    UsbCartFound base, patch;
    static UsbCartFound addons[USBCART_MAX_ADDONS];
    memset(&base, 0, sizeof(base));
    memset(&patch, 0, sizeof(patch));
    const bool has_base  = usbcartFindLatest(application_id, &base) && base.key.type == USBCART_META_APPLICATION;
    const bool has_patch = usbcartFindLatest(application_id | 0x800, &patch) && patch.key.type == USBCART_META_PATCH;
    const u32 addon_count = usbcartFindAddOns(application_id, addons, USBCART_MAX_ADDONS);
    ncmExit();
    if (!has_patch && addon_count == 0) {
        logLine("records: %016lx has no installed update or DLC (nothing to attach)", application_id);
        return;
    }

    if (R_FAILED(nsInitialize())) { logLine("records: ns unavailable"); return; }
    Service am;
    Result rc = nsGetApplicationManagerInterface(&am);
    if (R_FAILED(rc)) { logLine("records: app manager 0x%x", rc); nsExit(); return; }

    static UsbCartRecord records[USBCART_MAX_RECORDS];
    s32 count = 0;
    const struct { s32 offset; u32 pad; u64 application_id; } list_in = { 0, 0, application_id };
    if (R_FAILED(serviceDispatchInOut(&am, 17, list_in, count,
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
            .buffers      = { { records, sizeof(records) } })))
        count = 0;
    if (count < 0) count = 0;
    if (count > USBCART_MAX_RECORDS) count = USBCART_MAX_RECORDS;

    bool changed = false;
    /* Base game: the installed copy if there is one, otherwise the game card. A base entry left
       pointing at SD/NAND after the installed base game was deleted is moved back to the card. */
    bool base_listed = false;
    for (s32 i = 0; i < count; i++) {
        if (records[i].key.id != application_id || records[i].key.type != USBCART_META_APPLICATION) continue;
        base_listed = true;
        if (!has_base && records[i].storage_id != USBCART_STORAGE_GAMECARD) {
            logLine("records: base entry pointed at storage %u but the base game is not installed -> game card", records[i].storage_id);
            records[i].storage_id = USBCART_STORAGE_GAMECARD;
            changed = true;
        }
    }
    if (has_base) {
        changed |= usbcartEnsure(records, &count, &base.key, base.storage);
    } else if (!base_listed && count < USBCART_MAX_RECORDS) {
        memmove(&records[1], &records[0], (size_t)count * sizeof(records[0]));
        memset(&records[0], 0, sizeof(records[0]));
        records[0].key.id = application_id;
        records[0].key.type = USBCART_META_APPLICATION;
        records[0].key.install_type = NcmContentInstallType_Full;
        records[0].storage_id = USBCART_STORAGE_GAMECARD;
        count++;
        changed = true;
    }
    if (has_patch) changed |= usbcartEnsure(records, &count, &patch.key, patch.storage);
    for (u32 i = 0; i < addon_count; i++) changed |= usbcartEnsure(records, &count, &addons[i].key, addons[i].storage);

    char what[96];
    if (has_patch) snprintf(what, sizeof(what), "update v%u, %u DLC", patch.key.version, addon_count);
    else           snprintf(what, sizeof(what), "%u DLC", addon_count);

    if (!changed) {
        logLine("records: %016lx already lists %s", application_id, what);
        snprintf(summary, summary_size, "%s", what);
    } else {
        serviceDispatchIn(&am, 27, application_id);
        const struct { u8 last_modified_event; u8 pad[7]; u64 application_id; } push_in = { 3, {0}, application_id };
        rc = serviceDispatchIn(&am, 16, push_in,
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
            .buffers      = { { records, (size_t)count * sizeof(records[0]) } });
        logLine("records: %016lx rewritten (%d entries: %s) -> 0x%x", application_id, count, what, rc);
        if (R_SUCCEEDED(rc)) snprintf(summary, summary_size, "%s", what);
    }
    serviceClose(&am);
    nsExit();
}
