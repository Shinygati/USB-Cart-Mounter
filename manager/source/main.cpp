/*
 * USB Cart Mounter Manager — mounts games after closing, converts NSZ -> NSP and XCZ -> XCI, and
 * installs update/DLC NSP/NSZ packages from the drive to the microSD card or system memory
 * (the output is written next to the original), through the cm_usb sysmodule.
 *
 * Runs as a normal homebrew app (hbmenu), so it has plenty of memory for any zstd level.
 * Uses cm_usb's image slot to read the source and its aux slot to write the output.
 */
#include <switch.h>
#include <zstd.h>
#include <string>
#include <vector>
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <memory>
#include <strings.h>
#include <sys/stat.h>

#include "usbcart_ipc.h"   /* includes cartmount_ipc.h (shared cm:usb commands) */
#include "usbcart_image_path.h"
#include "usbcart_game_cache.hpp"
#include "usbcart_build.h"
#include "usbcart_ncakey.h"
#include "ui.hpp"

namespace {

    /* ------------------------------------------------------------------ */
    /* cm:usb / cm:srv clients                                             */
    /* ------------------------------------------------------------------ */

    std::string g_error;
    void SetError(const std::string &e) { g_error = e; }

    /* Progress / cancel state (drawn by the UI from inside long conversions). */
    volatile bool g_cancel = false;
    constexpr Result ResultCancelled = MAKERESULT(0x1C5, 99);

    Service g_usb;
    Service g_srv;
    bool g_has_srv = false;

    bool HasService(const char *name) {
        const SmServiceName sn = smEncodeName(name);
        u8 has = 0;
        if (R_FAILED(tipcDispatchInOut(smGetServiceSessionTipc(), 65100, sn, has))) return false;
        return has != 0;
    }

    Result UsbListDevices(std::vector<CmUsbDevice> &out) {
        out.resize(16);
        u32 count = 0;
        Result rc = serviceDispatchOut(&g_usb, CmUsbCmd_ListDevices, count,
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
            .buffers      = { { out.data(), out.size() * sizeof(CmUsbDevice) } },
        );
        out.resize(R_SUCCEEDED(rc) ? std::min<u32>(count, 16) : 0);
        return rc;
    }

    Result UsbReadDirectory(const std::string &path, std::vector<CmDirEntry> &out) {
        out.clear();
        std::vector<CmDirEntry> buf(64);
        u32 offset = 0;
        while (true) {
            struct { u32 count; u32 total; } res = {};
            Result rc = serviceDispatchInOut(&g_usb, CmUsbCmd_ReadDirectory, offset, res,
                .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In, SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
                .buffers      = { { path.c_str(), path.size() + 1 }, { buf.data(), buf.size() * sizeof(CmDirEntry) } },
            );
            if (R_FAILED(rc)) return rc;
            for (u32 i = 0; i < res.count; i++) out.push_back(buf[i]);
            offset += res.count;
            if (res.count == 0 || offset >= res.total) break;
        }
        return 0;
    }

    Result UsbOpenImage(const std::string &path, CmUsbImageInfo *out) {
        return serviceDispatchOut(&g_usb, CmUsbCmd_OpenImage, *out,
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
            .buffers      = { { path.c_str(), path.size() + 1 } },
        );
    }

    Result UsbCloseImage(u32 gen) {
        return serviceDispatchIn(&g_usb, CmUsbCmd_CloseImage, gen);
    }

    Result UsbAuxOpen(const std::string &path, u32 mode) {
        u64 size = 0;
        return serviceDispatchInOut(&g_usb, CmUsbCmd_AuxOpen, mode, size,
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
            .buffers      = { { path.c_str(), path.size() + 1 } },
        );
    }

    Result UsbAuxWrite(const void *src, size_t size, u64 offset) {
        const u8 *p = (const u8 *)src;
        while (size > 0) {
            const size_t cur = std::min<size_t>(size, 0x400000);
            Result rc = serviceDispatchIn(&g_usb, CmUsbCmd_AuxWrite, offset,
                .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
                .buffers      = { { p, cur } },
            );
            if (R_FAILED(rc)) return rc;
            p += cur; offset += cur; size -= cur;
        }
        return 0;
    }

    Result UsbAuxClose() { return serviceDispatch(&g_usb, CmUsbCmd_AuxClose); }

    Result UsbRename(const std::string &from, const std::string &to) {
        return serviceDispatch(&g_usb, CmUsbCmd_Rename,
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In, SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
            .buffers      = { { from.c_str(), from.size() + 1 }, { to.c_str(), to.size() + 1 } },
        );
    }

    Result UsbDeleteFile(const std::string &path) {
        return serviceDispatch(&g_usb, CmUsbCmd_DeleteFile,
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
            .buffers      = { { path.c_str(), path.size() + 1 } },
        );
    }

    Result UsbClearReadOnly(const std::string &path, u32 *out_count) {
        return serviceDispatchOut(&g_usb, CmUsbCmd_ClearReadOnly, *out_count,
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
            .buffers      = { { path.c_str(), path.size() + 1 } },
        );
    }

    bool IsCardMounted() {
        /* USB Cart Mounter: a virtual card inserted in cm_usb holds the image slot. */
        UsbCartCardStatus vst{};
        if (R_SUCCEEDED(serviceDispatch(&g_usb, UsbCartCmd_GetCardStatus,
                .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
                .buffers      = { { &vst, sizeof(vst) } })) && vst.inserted)
            return true;
        /* CartMount v1's ams_mitm card, when that is the one running. */
        if (!g_has_srv) return false;
        CmSrvStatus st{};
        if (R_FAILED(serviceDispatch(&g_srv, CmSrvCmd_GetStatus,
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
            .buffers      = { { &st, sizeof(st) } },
        ))) return false;
        return st.state == CmState_Mounted || st.state == CmState_Busy;
    }

    /* Random-access reader over the cm_usb image slot. */
    class Image {
        public:
            u64 size = 0;
            u32 gen = 0;
            bool open = false;

            Result Open(const std::string &path) {
                CmUsbImageInfo info{};
                Result rc = UsbOpenImage(path, &info);
                if (R_SUCCEEDED(rc)) { size = info.size; gen = info.generation; open = true; }
                return rc;
            }
            void Close() { if (open) UsbCloseImage(gen); open = false; }
            ~Image() { Close(); }

            Result Read(u64 offset, void *dst, size_t len) {
                u8 *p = (u8 *)dst;
                while (len > 0) {
                    const size_t cur = std::min<size_t>(len, 0x400000);
                    const struct { u64 offset; u32 generation; u32 pad; } in = { offset, gen, 0 };
                    u64 read = 0;
                    Result rc = serviceDispatchInOut(&g_usb, CmUsbCmd_ReadImage, in, read,
                        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
                        .buffers      = { { p, cur } },
                    );
                    if (R_FAILED(rc)) return rc;
                    if (read != cur) return MAKERESULT(Module_Libnx, LibnxError_IoError);
                    p += cur; offset += cur; len -= cur;
                }
                return 0;
            }
    };

    /* ------------------------------------------------------------------ */
    /* Container formats                                                   */
    /* ------------------------------------------------------------------ */

    constexpr u32 Pfs0Magic = 0x30534650; /* "PFS0" */
    constexpr u32 Hfs0Magic = 0x30534648; /* "HFS0" */
    constexpr u32 HeadMagic = 0x44414548; /* "HEAD" */

    struct PartitionHeader { u32 magic, num_files, string_table_size, reserved; };
    struct Pfs0Entry { u64 offset, size; u32 name_offset, reserved; };
    struct Hfs0Entry { u64 offset, size; u32 name_offset, hashed_size; u64 reserved; u8 hash[0x20]; };

    struct FileEntry {
        std::string name;
        u64 offset;     /* absolute in the image */
        u64 size;
        u32 hashed_size;
        u8 hash[0x20];
    };

    struct Partition {
        bool is_hfs = false;
        u64 header_size = 0;
        std::vector<FileEntry> files;
    };

    Result ReadPartition(Image &img, u64 offset, u64 size, Partition &out) {
        PartitionHeader hdr;
        Result rc = img.Read(offset, &hdr, sizeof(hdr));
        if (R_FAILED(rc)) return rc;
        out.is_hfs = hdr.magic == Hfs0Magic;
        if (!out.is_hfs && hdr.magic != Pfs0Magic) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        if (hdr.num_files > 0x1000 || hdr.string_table_size > 0x100000) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        const size_t es = out.is_hfs ? sizeof(Hfs0Entry) : sizeof(Pfs0Entry);
        out.header_size = sizeof(hdr) + hdr.num_files * es + hdr.string_table_size;
        if (out.header_size > size) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        std::vector<u8> buf(out.header_size + 1, 0);
        rc = img.Read(offset, buf.data(), out.header_size);
        if (R_FAILED(rc)) return rc;
        const char *strtab = (const char *)buf.data() + sizeof(hdr) + hdr.num_files * es;
        for (u32 i = 0; i < hdr.num_files; i++) {
            FileEntry fe{};
            const u8 *e = buf.data() + sizeof(hdr) + i * es;
            u32 name_off;
            if (out.is_hfs) {
                const auto *h = (const Hfs0Entry *)e;
                fe.offset = offset + out.header_size + h->offset; fe.size = h->size; name_off = h->name_offset;
                fe.hashed_size = h->hashed_size; memcpy(fe.hash, h->hash, 0x20);
            } else {
                const auto *p = (const Pfs0Entry *)e;
                fe.offset = offset + out.header_size + p->offset; fe.size = p->size; name_off = p->name_offset;
            }
            if (name_off >= hdr.string_table_size) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
            fe.name = strtab + name_off;
            out.files.push_back(fe);
        }
        return 0;
    }

    bool EndsWith(const std::string &s, const char *suffix) {
        const size_t b = strlen(suffix);
        return s.size() >= b && strcasecmp(s.c_str() + s.size() - b, suffix) == 0;
    }

    /* ------------------------------------------------------------------ */
    /* NCZ                                                                 */
    /* ------------------------------------------------------------------ */

    constexpr u64 NczHeaderSize = 0x4000;

    struct NczSection { u64 offset, size, crypto_type, padding; u8 key[0x10]; u8 counter[0x10]; };

    struct NczInfo {
        std::vector<u8> header;
        std::vector<NczSection> sections;
        bool is_block = false;
        u32 block_exp = 0;
        u64 decompressed_size = 0;
        std::vector<u32> block_sizes;
        u64 data_offset = 0; /* relative to the NCZ start */
    };

    Result ParseNcz(Image &img, const FileEntry &f, NczInfo &out) {
        out.header.resize(NczHeaderSize);
        Result rc = img.Read(f.offset, out.header.data(), NczHeaderSize);
        if (R_FAILED(rc)) return rc;
        struct { char magic[8]; u64 count; } sh;
        rc = img.Read(f.offset + NczHeaderSize, &sh, sizeof(sh));
        if (R_FAILED(rc)) return rc;
        /* Updates with a patch romfs (BKTR) get one section per subsection: thousands are normal. */
        if (memcmp(sh.magic, "NCZSECTN", 8) != 0) { SetError(f.name + ": no NCZSECTN header"); return MAKERESULT(Module_Libnx, LibnxError_BadInput); }
        if (sh.count == 0 || sh.count > 0x40000) { SetError(f.name + ": bad section count"); return MAKERESULT(Module_Libnx, LibnxError_BadInput); }
        out.sections.resize(sh.count);
        rc = img.Read(f.offset + NczHeaderSize + sizeof(sh), out.sections.data(), sh.count * sizeof(NczSection));
        if (R_FAILED(rc)) return rc;
        std::sort(out.sections.begin(), out.sections.end(), [](const NczSection &a, const NczSection &b) { return a.offset < b.offset; });
        u64 pos = NczHeaderSize + sizeof(sh) + sh.count * sizeof(NczSection);
        struct { char magic[8]; u8 version, type, unused, exp; u32 num_blocks; u64 decompressed_size; } bh = {};
        if (pos + sizeof(bh) <= f.size) {
            rc = img.Read(f.offset + pos, &bh, sizeof(bh));
            if (R_FAILED(rc)) return rc;
        }
        if (memcmp(bh.magic, "NCZBLOCK", 8) == 0) {
            out.is_block = true;
            out.block_exp = bh.exp;
            out.decompressed_size = bh.decompressed_size;
            if (bh.exp < 12 || bh.exp > 30 || bh.num_blocks == 0) { SetError(f.name + ": bad block header"); return MAKERESULT(Module_Libnx, LibnxError_BadInput); }
            out.block_sizes.resize(bh.num_blocks);
            rc = img.Read(f.offset + pos + sizeof(bh), out.block_sizes.data(), bh.num_blocks * 4);
            if (R_FAILED(rc)) return rc;
            out.data_offset = pos + sizeof(bh) + bh.num_blocks * 4ull;
        } else {
            out.data_offset = pos;
        }
        return 0;
    }

    /* Re-encrypts decompressed bytes at NCA offset `off` (AES-128-CTR, nsz counter layout). */
    void Reencrypt(const NczInfo &info, u64 off, u8 *data, size_t size) {
        const u64 end = off + size;
        /* Sections are sorted by offset: start at the last one that begins at or before `off`. */
        auto first = std::upper_bound(info.sections.begin(), info.sections.end(), off, [](u64 v, const NczSection &x) { return v < x.offset; });
        if (first != info.sections.begin()) --first;
        for (auto it = first; it != info.sections.end() && it->offset < end; ++it) {
            const auto &s = *it;
            if (s.crypto_type != 3 && s.crypto_type != 4) continue;
            const u64 lo = std::max(off, s.offset), hi = std::min(end, s.offset + s.size);
            if (lo >= hi) continue;
            u8 ctr[0x10];
            memcpy(ctr, s.counter, 8);
            const u64 blk = lo >> 4;
            for (int i = 0; i < 8; i++) ctr[8 + i] = (u8)(blk >> (56 - 8 * i));
            Aes128CtrContext ctx;
            aes128CtrContextCreate(&ctx, s.key, ctr);
            const size_t skip = lo & 0xF;
            if (skip) { u8 tmp[0x10] = {}; aes128CtrCrypt(&ctx, tmp, tmp, skip); }
            aes128CtrCrypt(&ctx, data + (lo - off), data + (lo - off), hi - lo);
        }
    }

    /* Streams the original NCA of an .ncz to `sink(data, size)`. */
    template<typename Sink, typename Tick>
    Result StreamNcz(Image &img, const FileEntry &f, u8 *buf, size_t buf_size, u64 *out_size, Sink sink, Tick tick) {
        NczInfo info;
        Result rc = ParseNcz(img, f, info);
        if (R_FAILED(rc)) return rc;

        u64 out_pos = 0;
        rc = sink(info.header.data(), NczHeaderSize);
        if (R_FAILED(rc)) return rc;
        out_pos = NczHeaderSize;

        auto emit = [&](u8 *data, size_t n) -> Result {
            Reencrypt(info, out_pos, data, n);
            Result r = sink(data, n);
            out_pos += n;
            return r;
        };

        if (info.is_block) {
            const size_t bs = size_t(1) << info.block_exp;
            std::vector<u8> in(bs), out(bs);
            ZSTD_DCtx *dctx = ZSTD_createDCtx();
            u64 raw = f.offset + info.data_offset;
            for (size_t i = 0; i < info.block_sizes.size(); i++) {
                const size_t cs = info.block_sizes[i];
                const size_t ds = (size_t)std::min<u64>(bs, info.decompressed_size - (u64)i * bs);
                if (cs > bs) { ZSTD_freeDCtx(dctx); SetError(f.name + ": bad block size"); return MAKERESULT(Module_Libnx, LibnxError_BadInput); }
                rc = img.Read(raw, in.data(), cs);
                if (R_FAILED(rc)) { ZSTD_freeDCtx(dctx); return rc; }
                raw += cs;
                if (cs < ds) {
                    const size_t r = ZSTD_decompressDCtx(dctx, out.data(), ds, in.data(), cs);
                    if (ZSTD_isError(r) || r != ds) { ZSTD_freeDCtx(dctx); SetError(std::string("zstd: ") + (ZSTD_isError(r) ? ZSTD_getErrorName(r) : "size mismatch")); return MAKERESULT(Module_Libnx, LibnxError_BadInput); }
                    rc = emit(out.data(), ds);
                } else {
                    rc = emit(in.data(), ds);
                }
                if (R_FAILED(rc)) { ZSTD_freeDCtx(dctx); return rc; }
                tick(raw - f.offset);
            }
            ZSTD_freeDCtx(dctx);
        } else {
            ZSTD_DStream *ds = ZSTD_createDStream();
            ZSTD_DCtx_setParameter(ds, ZSTD_d_windowLogMax, 31);
            ZSTD_initDStream(ds);
            const size_t in_cap = 0x400000;
            std::vector<u8> in(in_cap);
            u64 raw = info.data_offset;
            while (raw < f.size) {
                const size_t n = (size_t)std::min<u64>(in_cap, f.size - raw);
                rc = img.Read(f.offset + raw, in.data(), n);
                if (R_FAILED(rc)) { ZSTD_freeDStream(ds); return rc; }
                raw += n;
                ZSTD_inBuffer ib = { in.data(), n, 0 };
                while (ib.pos < ib.size) {
                    ZSTD_outBuffer ob = { buf, buf_size, 0 };
                    const size_t r = ZSTD_decompressStream(ds, &ob, &ib);
                    if (ZSTD_isError(r)) { SetError(std::string("zstd: ") + ZSTD_getErrorName(r)); ZSTD_freeDStream(ds); return MAKERESULT(Module_Libnx, LibnxError_BadInput); }
                    if (ob.pos) { rc = emit(buf, ob.pos); if (R_FAILED(rc)) { ZSTD_freeDStream(ds); return rc; } }
                }
                tick(raw);
            }
            /* Flush any buffered output. */
            while (true) {
                ZSTD_inBuffer ib = { nullptr, 0, 0 };
                ZSTD_outBuffer ob = { buf, buf_size, 0 };
                const size_t r = ZSTD_decompressStream(ds, &ob, &ib);
                if (ZSTD_isError(r)) break;
                if (ob.pos) { rc = emit(buf, ob.pos); if (R_FAILED(rc)) { ZSTD_freeDStream(ds); return rc; } }
                if (ob.pos == 0) break;
            }
            ZSTD_freeDStream(ds);
        }
        *out_size = out_pos;
        return 0;
    }

    /* ------------------------------------------------------------------ */
    /* Output writer (aux slot, sequential with header patch-up)          */
    /* ------------------------------------------------------------------ */

    class Writer {
        public:
            u64 pos = 0;
            std::vector<u8> buf;
            size_t fill = 0;
            Writer() : buf(0x400000) {}
            Result Flush() {
                if (fill == 0) return 0;
                Result rc = UsbAuxWrite(buf.data(), fill, pos - fill);
                fill = 0;
                return rc;
            }
            Result Write(const void *data, size_t size) {
                if (g_cancel) return ResultCancelled;
                const u8 *p = (const u8 *)data;
                while (size > 0) {
                    const size_t cur = std::min(size, buf.size() - fill);
                    memcpy(buf.data() + fill, p, cur);
                    fill += cur; pos += cur; p += cur; size -= cur;
                    if (fill == buf.size()) { Result rc = Flush(); if (R_FAILED(rc)) return rc; }
                }
                return 0;
            }
            Result Seek(u64 to) { Result rc = Flush(); pos = to; return rc; }
            Result WriteAt(u64 at, const void *data, size_t size) { Result rc = Flush(); if (R_FAILED(rc)) return rc; return UsbAuxWrite(data, size, at); }
    };

    /* ------------------------------------------------------------------ */
    /* Progress                                                            */
    /* ------------------------------------------------------------------ */

    u64 g_total = 1, g_done_base = 0, g_last_ms = 0;
    void DrawProgressFrame(u64 done, u64 total);

    void Progress(u64 within) {
        const u64 now = armTicksToNs(armGetSystemTick()) / 1000000;
        if (now - g_last_ms < 100) return;
        g_last_ms = now;
        DrawProgressFrame(std::min(g_total, g_done_base + within), g_total);
    }

    /* Copies a file (or converts an .ncz) into the writer; returns the written size. */
    Result EmitFile(Image &img, const FileEntry &f, Writer &w, u64 *out_size) {
        static std::vector<u8> buf(0x400000);
        if (EndsWith(f.name, ".ncz")) {
            Result rc = StreamNcz(img, f, buf.data(), buf.size(), out_size,
                [&](const void *d, size_t n) { return w.Write(d, n); },
                [&](u64 raw) { Progress(raw); });
            g_done_base += f.size;
            return rc;
        }
        u64 done = 0;
        while (done < f.size) {
            const size_t cur = (size_t)std::min<u64>(buf.size(), f.size - done);
            Result rc = img.Read(f.offset + done, buf.data(), cur);
            if (R_FAILED(rc)) return rc;
            rc = w.Write(buf.data(), cur);
            if (R_FAILED(rc)) return rc;
            done += cur;
            Progress(done);
        }
        g_done_base += f.size;
        *out_size = f.size;
        return 0;
    }

    std::string OutName(const std::string &n) {
        return EndsWith(n, ".ncz") ? n.substr(0, n.size() - 1) + "a" : n;
    }

    /* Builds a PFS0/HFS0 header for `files` with the given output sizes. */
    std::vector<u8> BuildHeader(const std::vector<FileEntry> &files, const std::vector<u64> &sizes, bool hfs, size_t align) {
        std::string strtab;
        std::vector<u32> name_offs;
        for (const auto &f : files) { name_offs.push_back(strtab.size()); strtab += OutName(f.name); strtab.push_back('\0'); }
        const size_t es = hfs ? sizeof(Hfs0Entry) : sizeof(Pfs0Entry);
        size_t raw = sizeof(PartitionHeader) + files.size() * es + strtab.size();
        const size_t total = (raw + align - 1) / align * align;
        strtab.resize(strtab.size() + (total - raw), '\0');
        std::vector<u8> out(total, 0);
        auto *h = (PartitionHeader *)out.data();
        h->magic = hfs ? Hfs0Magic : Pfs0Magic;
        h->num_files = files.size();
        h->string_table_size = strtab.size();
        u64 off = 0;
        for (size_t i = 0; i < files.size(); i++) {
            u8 *e = out.data() + sizeof(PartitionHeader) + i * es;
            if (hfs) {
                auto *x = (Hfs0Entry *)e;
                x->offset = off; x->size = sizes[i]; x->name_offset = name_offs[i];
                x->hashed_size = files[i].hashed_size; memcpy(x->hash, files[i].hash, 0x20);
            } else {
                auto *x = (Pfs0Entry *)e;
                x->offset = off; x->size = sizes[i]; x->name_offset = name_offs[i];
            }
            off += sizes[i];
        }
        memcpy(out.data() + sizeof(PartitionHeader) + files.size() * es, strtab.data(), strtab.size());
        return out;
    }

    /* Writes a partition (header placeholder, files, then the real header). Returns its total size and header. */
    Result WritePartition(Image &img, const std::vector<FileEntry> &files, bool hfs, Writer &w, u64 *out_size, std::vector<u8> *out_header) {
        std::vector<u64> sizes(files.size(), 0);
        std::vector<u8> header = BuildHeader(files, sizes, hfs, hfs ? 0x200 : 0x20);
        const u64 start = w.pos;
        Result rc = w.Write(header.data(), header.size());
        if (R_FAILED(rc)) return rc;
        for (size_t i = 0; i < files.size(); i++) {
            rc = EmitFile(img, files[i], w, &sizes[i]);
            if (R_FAILED(rc)) { if (g_error.empty()) SetError(files[i].name + " failed"); return rc; }
        }
        header = BuildHeader(files, sizes, hfs, hfs ? 0x200 : 0x20);
        rc = w.WriteAt(start, header.data(), header.size());
        if (R_FAILED(rc)) return rc;
        *out_size = w.pos - start;
        if (out_header) *out_header = header;
        return 0;
    }

    /* ------------------------------------------------------------------ */
    /* Conversions                                                         */
    /* ------------------------------------------------------------------ */

    Result ConvertNsz(Image &img, Writer &w) {
        Partition p;
        Result rc = ReadPartition(img, 0, img.size, p);
        if (R_FAILED(rc)) return rc;
        g_total = 0;
        for (const auto &f : p.files) g_total += f.size;
        u64 size = 0;
        return WritePartition(img, p.files, false, w, &size, nullptr);
    }

    Result ConvertCardToNsp(Image &img, Writer &w) {
        u8 header[0x200];
        u64 base = 0;
        Result rc = img.Read(0, header, sizeof(header));
        if (R_FAILED(rc)) return rc;
        if (*(u32 *)(header + 0x100) != HeadMagic) {
            base = 0x1000;
            rc = img.Read(base, header, sizeof(header));
            if (R_FAILED(rc)) return rc;
            if (*(u32 *)(header + 0x100) != HeadMagic) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        }
        const u64 root_offset = base + *(u64 *)(header + 0x130);
        if (root_offset >= img.size) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        Partition root;
        rc = ReadPartition(img, root_offset, img.size - root_offset, root);
        if (R_FAILED(rc)) return rc;
        for (const auto &entry : root.files) {
            if (entry.name != "secure") continue;
            Partition secure;
            rc = ReadPartition(img, entry.offset, entry.size, secure);
            if (R_FAILED(rc)) return rc;
            g_total = 0;
            for (const auto &file : secure.files) g_total += file.size;
            u64 size = 0;
            return WritePartition(img, secure.files, false, w, &size, nullptr);
        }
        SetError("The card has no secure partition");
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    }

    int ReadLayoutImage(void *user, uint64_t offset, void *data, size_t size) {
        return R_FAILED(static_cast<Image *>(user)->Read(offset, data, size)) ? -1 : 0;
    }

    Result ConvertNspToXci(Image &img, Writer &w) {
        UsbCartKeys keys{};
        bool loaded = false;
        for (const char *path : {"sdmc:/prod.keys", "sdmc:/switch/prod.keys", "sdmc:/config/usbcart/prod.keys"}) {
            FILE *file = fopen(path, "rb");
            if (!file) continue;
            std::vector<char> text(256 * 1024);
            const size_t size = fread(text.data(), 1, text.size(), file);
            const bool valid_read = !ferror(file) && size < text.size();
            fclose(file);
            loaded = valid_read && usbcart_keys_parse(&keys, text.data(), size) == USBCART_KEYS_OK;
            std::fill(text.begin(), text.end(), 0);
            break;
        }
        if (!loaded) {
            SetError("NSP to XCI requires a valid prod.keys on the SD card");
            return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        }
        UsbCartSource source{ReadLayoutImage, &img, img.size};
        UsbCartBuffer layout{};
        char error[256] = {};
        usbcart_set_nca_fixer(usbcart_nca_fix, &keys);
        const int result = usbcart_build_nsp_layout(&source, "/conversion.nsp", &layout, error, sizeof(error));
        usbcart_set_nca_fixer(nullptr, nullptr);
        const bool missing_ticket = keys.skipped_no_ticket || keys.skipped_personalized;
        memset(&keys, 0, sizeof(keys));
        if (result || missing_ticket) {
            usbcart_buffer_free(&layout);
            SetError(missing_ticket ? "A matching common ticket is required to export this NSP as XCI" : error);
            return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        }
        g_total = reinterpret_cast<const UsbCartLayoutHeader *>(layout.data)->virtual_size;
        std::vector<u8> buffer(0x400000);
        Result rc = 0;
        for (u64 offset = 0; offset < g_total && R_SUCCEEDED(rc);) {
            if (g_cancel) { rc = ResultCancelled; break; }
            const size_t size = std::min<u64>(buffer.size(), g_total - offset);
            if (usbcart_layout_read(layout.data, &source, offset, buffer.data(), size)) {
                SetError("Could not read rebuilt XCI data"); rc = MAKERESULT(Module_Libnx, LibnxError_IoError); break;
            }
            rc = w.Write(buffer.data(), size);
            offset += size;
            Progress(offset);
        }
        usbcart_buffer_free(&layout);
        return rc;
    }

    u8 RomSizeCode(u64 size) {
        if (size <= (1ull << 30)) return 0xFA;
        if (size <= (2ull << 30)) return 0xF8;
        if (size <= (4ull << 30)) return 0xF0;
        if (size <= (8ull << 30)) return 0xE0;
        if (size <= (16ull << 30)) return 0xE1;
        return 0xE2;
    }

    Result ConvertXcz(Image &img, Writer &w) {
        /* Card header (optionally behind a 0x1000 key area). */
        u8 hdr[0x200];
        u64 base = 0;
        Result rc = img.Read(0, hdr, sizeof(hdr));
        if (R_FAILED(rc)) return rc;
        if (*(u32 *)(hdr + 0x100) != HeadMagic) {
            base = 0x1000;
            rc = img.Read(base, hdr, sizeof(hdr));
            if (R_FAILED(rc)) return rc;
            if (*(u32 *)(hdr + 0x100) != HeadMagic) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        }
        const u64 root_off = base + *(u64 *)(hdr + 0x130);

        Partition root;
        rc = ReadPartition(img, root_off, img.size - root_off, root);
        if (R_FAILED(rc)) return rc;

        /* Everything before the root partition data is copied verbatim (key area, header, cert, padding, root header). */
        g_total = img.size;
        const u64 root_data = root_off + root.header_size;
        {
            std::vector<u8> buf(0x100000);
            u64 done = 0;
            while (done < root_data) {
                const size_t cur = (size_t)std::min<u64>(buf.size(), root_data - done);
                rc = img.Read(done, buf.data(), cur);
                if (R_FAILED(rc)) return rc;
                rc = w.Write(buf.data(), cur);
                if (R_FAILED(rc)) return rc;
                done += cur;
            }
        }

        /* Root partitions in data order; the secure one is rebuilt, others copied. */
        std::vector<size_t> order(root.files.size());
        for (size_t i = 0; i < order.size(); i++) order[i] = i;
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return root.files[a].offset < root.files[b].offset; });

        std::vector<u64> new_sizes(root.files.size());
        std::vector<u64> new_offsets(root.files.size());
        for (size_t idx : order) {
            auto &part = root.files[idx];
            /* Keep each partition at its original alignment relative to the root data. */
            while ((w.pos - root_data) % 0x200) { const u8 z = 0; rc = w.Write(&z, 1); if (R_FAILED(rc)) return rc; }
            new_offsets[idx] = w.pos - root_data;
            if (part.name == "secure") {
                Partition sec;
                rc = ReadPartition(img, part.offset, part.size, sec);
                if (R_FAILED(rc)) return rc;
                std::vector<u8> sec_header;
                u64 sz = 0;
                rc = WritePartition(img, sec.files, true, w, &sz, &sec_header);
                if (R_FAILED(rc)) return rc;
                new_sizes[idx] = sz;
                part.hashed_size = sec_header.size();
                sha256CalculateHash(part.hash, sec_header.data(), sec_header.size());
            } else {
                rc = EmitFile(img, part, w, &new_sizes[idx]);
                if (R_FAILED(rc)) return rc;
            }
        }
        const u64 total = w.pos;

        /* Rewrite the root HFS0 header with new offsets/sizes/secure hash. */
        std::vector<u8> root_hdr(root.header_size);
        rc = img.Read(root_off, root_hdr.data(), root_hdr.size());
        if (R_FAILED(rc)) return rc;
        for (size_t i = 0; i < root.files.size(); i++) {
            auto *e = (Hfs0Entry *)(root_hdr.data() + sizeof(PartitionHeader) + i * sizeof(Hfs0Entry));
            e->offset = new_offsets[i];
            e->size = new_sizes[i];
            if (root.files[i].name == "secure") { e->hashed_size = root.files[i].hashed_size; memcpy(e->hash, root.files[i].hash, 0x20); }
        }
        rc = w.WriteAt(root_off, root_hdr.data(), root_hdr.size());
        if (R_FAILED(rc)) return rc;

        /* Card header: root header hash, valid data end, ROM size. (Its RSA signature no longer matches; CartMount does not check it.) */
        sha256CalculateHash(hdr + 0x140, root_hdr.data(), *(u64 *)(hdr + 0x138) ? std::min<u64>(*(u64 *)(hdr + 0x138), root_hdr.size()) : root_hdr.size());
        *(u32 *)(hdr + 0x118) = (u32)((total - base + 0x1FF) / 0x200 - 1);
        if (RomSizeCode(total - base) < hdr[0x10D]) hdr[0x10D] = RomSizeCode(total - base);
        rc = w.WriteAt(base, hdr, sizeof(hdr));
        if (R_FAILED(rc)) return rc;
        return w.Flush();
    }

    /* ------------------------------------------------------------------ */
    /* UI                                                                  */
    /* ------------------------------------------------------------------ */

    struct Item { std::string path; u64 size; };

    /* Both frontends consume cm_usb's published caches. This waiter only polls
     * status and SD cache files; closing Manager leaves the scan running. */
    struct SharedGameList {
        std::vector<usbcart_cache::Entry> entries[2];
        bool pending[2] = {true, true}, force[2] = {}, requested[2] = {}, failed[2] = {};
        u64 last_poll = 0;
        bool dirty = true;
        void Refresh(unsigned source, bool fresh) {
            pending[source] = true; force[source] = fresh; requested[source] = failed[source] = false;
            entries[source].clear(); dirty = true; last_poll = 0;
        }
        bool Loading() const { return pending[0] || pending[1]; }
        bool Poll() {
            const u64 now = armTicksToNs(armGetSystemTick());
            if (last_poll && now - last_poll < 250000000) return false;
            last_poll = now;
            UsbCartGameScanStatus status{};
            const Result state_rc = serviceDispatchOut(&g_usb, UsbCartCmd_GetGameScan, status);
            if (R_FAILED(state_rc) || status.version != 1) {
                pending[0] = pending[1] = false; failed[0] = failed[1] = true;
                return false;
            }
            for (unsigned source = 0; source < 2; source++) {
                if (status.sd_source == source && status.state == UsbCartScan_Running) continue;
                if (requested[source] && status.sd_source == source && status.state == UsbCartScan_Failed) {
                    pending[source] = requested[source] = false; failed[source] = true;
                }
                if (force[source]) continue;
                std::vector<usbcart_cache::Entry> loaded;
                bool mounted = false, unsupported = false;
                if (usbcart_cache::Load(source != 0, loaded, mounted, unsupported, false)) {
                    bool changed = loaded.size() != entries[source].size();
                    for (size_t i = 0; !changed && i < loaded.size(); i++)
                        changed = loaded[i].path != entries[source][i].path || loaded[i].size != entries[source][i].size;
                    if (changed) { entries[source].swap(loaded); dirty = true; }
                    pending[source] = requested[source] = failed[source] = false;
                } else {
                    if (!entries[source].empty()) { entries[source].clear(); dirty = true; }
                    if (!failed[source]) pending[source] = true;
                    if (requested[source] && status.sd_source == source && status.state == UsbCartScan_Complete)
                        force[source] = true; /* malformed/missing publication: rebuild it */
                }
            }
            // Join an existing job first. Otherwise scan SD before waiting for a USB drive.
            const unsigned first = status.state == UsbCartScan_Running ? status.sd_source : 1u;
            for (unsigned turn = 0; turn < 2; turn++) {
                const unsigned source = turn ? 1u - first : first;
                if (!pending[source] || requested[source]) continue;
                const u32 flags = (source ? UsbCartScan_SourceSd : 0u) | (force[source] ? UsbCartScan_Force : 0u);
                if (R_SUCCEEDED(serviceDispatchIn(&g_usb, UsbCartCmd_StartGameScan, flags))) {
                    requested[source] = true; force[source] = false;
                }
                break;
            }
            const bool changed = dirty; dirty = false;
            return changed;
        }
    };

    std::vector<u64> TitleIdsIn(const std::string &file);
    u64 TitleIdFromTicket(const std::string &path);
    bool ContainsNoCase(const std::string &hay, const char *needle);

    std::string BaseName(const std::string &p) {
        const auto pos = p.find_last_of('/');
        return pos == std::string::npos ? p : p.substr(pos + 1);
    }

    /* "Name [0100...][v0] (4.29 GB).nsz" -> "Name" */
    std::string DisplayName(const std::string &file) {
        std::string out;
        int depth = 0;
        for (char c : file) {
            if (c == '[' || c == '(') { depth++; continue; }
            if (c == ']' || c == ')') { if (depth) depth--; continue; }
            if (depth == 0) out += c;
        }
        const auto dot = out.find_last_of('.');
        if (dot != std::string::npos) out.erase(dot);
        while (!out.empty() && out.back() == ' ') out.pop_back();
        while (!out.empty() && out.front() == ' ') out.erase(0, 1);
        return out.empty() ? file : out;
    }

    std::string TitleIdOf(const std::string &file) {
        const auto l = file.find('[');
        if (l != std::string::npos && l + 17 < file.size() && file[l + 17] == ']') return file.substr(l + 1, 16);
        return "";
    }

    std::string GiB(u64 v) {
        char b[32];
        if (v >= (1ull << 30)) snprintf(b, sizeof(b), "%.2f GiB", v / double(1ull << 30));
        else snprintf(b, sizeof(b), "%.1f MiB", v / double(1ull << 20));
        return b;
    }

    bool g_output_xci = false;
    std::string OutputPath(const Item &it) {
        UsbCartImageName image{};
        if (!usbcartImageName(it.path.c_str(), &image)) return "";
        const auto slash = it.path.find_last_of('/');
        const std::string name(image.image_name);
        return it.path.substr(0, slash + 1) + name.substr(0, name.size() - 4) + (g_output_xci ? ".xci" : ".nsp");
    }

    struct InstallItem { std::string path; u64 size; u64 tid; bool is_update; u32 version; };

    bool ContainsNoCase(const std::string &hay, const char *needle) {
        std::string a = hay, b = needle;
        for (auto &c : a) c = (char)tolower((unsigned char)c);
        for (auto &c : b) c = (char)tolower((unsigned char)c);
        return a.find(b) != std::string::npos;
    }

    /* Version from "[v65536]" in a file name. */
    u32 VersionOf(const std::string &file) {
        for (size_t l = file.find("[v"); l != std::string::npos; l = file.find("[v", l + 1)) {
            size_t i = l + 2; u64 v = 0; bool digits = false;
            while (i < file.size() && file[i] >= '0' && file[i] <= '9') { v = v * 10 + (file[i] - '0'); i++; digits = true; }
            if (digits && i < file.size() && file[i] == ']') return (u32)v;
        }
        return 0;
    }

    /* Update/DLC packages: NSP/NSZ whose title id is not a base game ([UPD]/[DLC] tags also count). */
    int HexValue(char c);

    /* Every "[16 hex digits]" in a file name. */
    std::vector<u64> TitleIdsIn(const std::string &file) {
        std::vector<u64> ids;
        for (size_t l = file.find('['); l != std::string::npos; l = file.find('[', l + 1)) {
            if (l + 17 >= file.size() || file[l + 17] != ']') continue;
            bool ok = true;
            for (size_t i = l + 1; i < l + 17; i++) if (HexValue(file[i]) < 0) ok = false;
            if (ok) ids.push_back(strtoull(file.substr(l + 1, 16).c_str(), nullptr, 16));
        }
        return ids;
    }

    /* Title id from the package's ticket name (rights id = title id + key generation). 0 if none. */
    u64 TitleIdFromTicket(const std::string &path) {
        Image img;
        if (R_FAILED(img.Open(path))) return 0;
        Partition p;
        if (R_FAILED(ReadPartition(img, 0, img.size, p))) return 0;
        for (const auto &f : p.files) {
            if (EndsWith(f.name, ".tik") && f.name.size() >= 36) {
                bool ok = true;
                for (int i = 0; i < 16; i++) if (HexValue(f.name[i]) < 0) ok = false;
                if (ok) return strtoull(f.name.substr(0, 16).c_str(), nullptr, 16);
            }
        }
        return 0;
    }

    /* Update/DLC packages. The title id comes from the file name (any bracket), or from the ticket
       when the name has none or only a base-game id. */
    void ScanInstall(const std::string &dir, int depth, std::vector<InstallItem> &out) {
        if (depth > 8) return;
        std::vector<CmDirEntry> entries;
        if (R_FAILED(UsbReadDirectory(dir, entries))) return;
        for (const auto &e : entries) {
            if (e.name[0] == '.') continue;
            std::string full = dir + (dir.back() == '/' ? "" : "/") + e.name;
            if (e.is_dir) {
                if (strcasecmp(e.name, "System Volume Information") != 0 && strcasecmp(e.name, "cartmount_cache") != 0) ScanInstall(full, depth + 1, out);
                continue;
            }
            if (!EndsWith(full, ".nsp") && !EndsWith(full, ".nsz")) continue;
            const std::string file = e.name;
            InstallItem it{ full, e.size, 0, false, VersionOf(file) };
            for (const u64 id : TitleIdsIn(file)) if ((id & 0xFFF) != 0) { it.tid = id; break; }
            const bool tagged = ContainsNoCase(file, "dlc") || ContainsNoCase(file, "upd") || ContainsNoCase(file, "update");
            if (it.tid == 0 && (tagged || TitleIdsIn(file).empty())) it.tid = TitleIdFromTicket(full);
            if (it.tid == 0 || (it.tid & 0xFFF) == 0) continue; /* base game (or unknown) */
            it.is_update = (it.tid & 0xFFF) == 0x800;
            out.push_back(it);
        }
    }

    /* ------------------------------------------------------------------ */
    /* Screens                                                             */
    /* ------------------------------------------------------------------ */

    std::string g_drive_label = "No USB drive";
    int g_tab = 3; /* 0 = Convert, 1 = Updates, 2 = DLC, 3 = Games */
    PadState g_pad;

    // Directional input with hold-to-repeat: -1 up, +1 down, 0 none. Fires once on
    // press, then repeats while the dpad or stick is held (AnyUp/AnyDown include the
    // analog stick). Call exactly once per frame.
    int HoldNav() {
        const u64 held = padGetButtons(&g_pad);
        const int dir = (held & HidNpadButton_AnyDown) ? 1 : (held & HidNpadButton_AnyUp) ? -1 : 0;
        static int lastDir = 0;
        static u64 t0 = 0, last = 0;
        if (dir == 0) { lastDir = 0; return 0; }
        const u64 ns = armTicksToNs(armGetSystemTick());
        if (dir != lastDir) { lastDir = dir; t0 = last = ns; return dir; }
        if (ns - t0 < 350000000ULL) return 0;              // initial hold delay
        if (ns - last >= 55000000ULL) { last = ns; return dir; }  // repeat rate
        return 0;
    }

    /* Progress screen state. */
    std::string g_job_title, g_job_output, g_job_queue, g_job_verb = "Converting", g_job_line;

    void Header() {
        /* Icon tile */
        ui::RoundRect(30, 22, 34, 34, 9, ui::Rgb(0x1B3A3B));
        ui::RoundRect(40, 30, 14, 18, 3, ui::Accent);
        ui::RoundRect(42, 32, 10, 14, 2, ui::Rgb(0x1B3A3B));
        ui::FillRect(44, 36, 6, 2, ui::Accent);
        ui::FillRect(44, 40, 6, 2, ui::Accent);
        ui::DrawText(76, 16, "USB Cart Mounter Manager", 28, ui::Text);
        ui::DrawText(77, 50, g_tab == 3 ? "USB / MicroSD  /  Mount games" : g_tab == 0 ? "USB drive  /  Convert NSP / XCI" : g_tab == 1 ? "USB drive  /  Updates" : "USB drive  /  DLC", 15, ui::TextDim);

        const std::string pill = g_drive_label;
        const int pw = ui::TextWidth(pill, 15) + 36;
        ui::RoundRect(1250 - pw, 26, pw, 28, 9, ui::Rgb(0x16252B));
        ui::RoundRect(1250 - pw + 12, 37, 6, 6, 3, ui::Accent);
        ui::DrawText(1250 - pw + 24, 31, pill, 15, ui::Text);

        ui::FillRect(30, 76, 1220, 1, ui::Divider);
    }

    void Footer(const std::vector<std::tuple<std::string, std::string, bool>> &left, const std::string &right_key, const std::string &right_label) {
        ui::FillRect(30, 650, 1220, 1, ui::Divider);
        int x = 30;
        for (const auto &[k, l, primary] : left) x = ui::KeyHint(x, 668, k, l, primary);
        if (!right_key.empty()) {
            const int w = ui::KeyHintWidth(right_key, right_label) - 24;
            ui::KeyHint(1250 - w, 668, right_key, right_label);
        }
    }

    void DrawProgressFrame(u64 done, u64 total) {
        /* Cancel with B. */
        padUpdate(&g_pad);
        if (padGetButtonsDown(&g_pad) & HidNpadButton_B) g_cancel = true;

        ui::BeginFrame();
        ui::Background();
        Header();

        ui::RoundRectOutlined(30, 96, 1220, 230, 14, ui::Panel, ui::PanelEdge);
        ui::DrawText(62, 118, g_cancel ? "Cancelling..." : g_job_verb, 30, ui::Text);
        ui::DrawText(64, 162, ui::Ellipsize(g_job_line, 20, 1150), 20, ui::Accent);

        const int bx = 64, by = 214, bw = 1150, bh = 10;
        ui::RoundRect(bx, by, bw, bh, 5, ui::Rgb(0x26363E));
        const int fw = total ? (int)((double)done / total * bw) : 0;
        if (fw > 0) ui::RoundRect(bx, by, std::max(fw, bh), bh, 5, ui::Accent);

        char line[96];
        snprintf(line, sizeof(line), "%s / %s", GiB(done).c_str(), GiB(total).c_str());
        ui::DrawText(64, 236, line, 16, ui::TextDim);
        char pct[16];
        snprintf(pct, sizeof(pct), "%d%%", total ? (int)(done * 100 / total) : 0);
        ui::DrawTextRight(1214, 236, pct, 16, ui::Text);
        ui::DrawText(64, 276, ui::Ellipsize(g_job_title, 17, 900), 17, ui::Text);
        if (!g_job_queue.empty()) ui::DrawTextRight(1214, 276, g_job_queue, 16, ui::TextDim);

        Footer({ { "B", "Cancel", false } }, "", "");
        ui::EndFrame();
    }

    struct JobResult { std::string name; bool ok; std::string detail; };

    Result Convert(const Item &it, bool delete_original, std::string *detail) {
        UsbCartImageName input{};
        if (!usbcartImageName(it.path.c_str(), &input)) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        const bool card = !strcmp(input.extension, ".xci") || !strcmp(input.extension, ".xcz");
        const std::string out = OutputPath(it);
        if (out == it.path) { *detail = "Already in the selected format; choose the other output with ZR"; return MAKERESULT(Module_Libnx, LibnxError_BadInput); }
        const std::string part = out + ".part";
        std::vector<CmDirEntry> siblings;
        const std::string parent = out.substr(0, out.find_last_of('/'));
        Result list_rc = UsbReadDirectory(parent, siblings);
        if (R_FAILED(list_rc)) { *detail = "Cannot check the output directory"; return list_rc; }
        bool source_directory = false;
        for (const auto &entry : siblings)
            if (entry.is_dir && !strcasecmp(entry.name, BaseName(it.path).c_str())) source_directory = true;
        for (const auto &entry : siblings) if (!strcasecmp(entry.name, BaseName(out).c_str())) {
            *detail = "Output already exists; it was left unchanged"; return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        }
        g_job_title = DisplayName(BaseName(it.path));
        g_job_output = BaseName(out);
        g_job_verb = "Converting";
        g_job_line = "Writing " + g_job_output;
        g_error.clear();
        DrawProgressFrame(0, it.size);

        Image img;
        Result rc = img.Open(it.path);
        if (R_FAILED(rc)) { char b[64]; snprintf(b, sizeof(b), "Cannot open source (0x%x)", rc); *detail = b; return rc; }
        std::string intermediate;
        if (g_output_xci && !strcmp(input.extension, ".nsz")) {
            const std::string folder = parent + "/cartmount_cache";
            rc = serviceDispatch(&g_usb, CmUsbCmd_MakeDirectory,
                .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In }, .buffers = { {folder.c_str(), folder.size() + 1} });
            char name[64]; snprintf(name, sizeof(name), "/convert-%016lx.nsp", armGetSystemTick());
            intermediate = folder + name;
            if (R_SUCCEEDED(rc)) rc = UsbAuxOpen(intermediate, CmAuxMode_Write);
            if (R_SUCCEEDED(rc)) {
                g_job_line = "Unpacking NSZ before rebuilding XCI";
                Writer temporary;
                g_done_base = 0; g_last_ms = 0;
                rc = ConvertNsz(img, temporary);
                if (R_SUCCEEDED(rc)) rc = temporary.Flush();
                UsbAuxClose();
            }
            img.Close();
            if (R_SUCCEEDED(rc)) rc = img.Open(intermediate);
            if (R_FAILED(rc)) { UsbDeleteFile(intermediate); *detail = g_cancel ? "Cancelled" : "Could not unpack the temporary NSP: " + g_error; return rc; }
            g_job_line = "Rebuilding XCI";
        }
        rc = UsbAuxOpen(part, CmAuxMode_Write);
        if (R_FAILED(rc)) { img.Close(); if (!intermediate.empty()) UsbDeleteFile(intermediate); char b[64]; snprintf(b, sizeof(b), "Cannot create output (0x%x)", rc); *detail = b; return rc; }

        g_done_base = 0; g_last_ms = 0;
        Writer w;
        rc = g_output_xci ? (card ? ConvertXcz(img, w) : ConvertNspToXci(img, w))
                          : (card ? ConvertCardToNsp(img, w) : ConvertNsz(img, w));
        if (R_SUCCEEDED(rc) && g_cancel) rc = ResultCancelled;
        if (R_SUCCEEDED(rc)) rc = w.Flush();
        UsbAuxClose();
        img.Close();
        if (!intermediate.empty()) UsbDeleteFile(intermediate);
        if (R_FAILED(rc)) {
            UsbDeleteFile(part);
            if (rc == ResultCancelled) { *detail = "Cancelled"; return rc; }
            char b[160]; snprintf(b, sizeof(b), "Failed (0x%x)%s%s", rc, g_error.empty() ? "" : ": ", g_error.c_str());
            *detail = b;
            return rc;
        }
        rc = UsbRename(part, out);
        if (R_FAILED(rc)) { char b[64]; snprintf(b, sizeof(b), "Rename failed (0x%x)", rc); *detail = b; return rc; }
        *detail = "Saved " + BaseName(out) + " (" + GiB(w.pos) + ")";
        mkdir("sdmc:/config", 0777); mkdir("sdmc:/config/usbcart", 0777);
        if (!usbcart_cache::RecordConverted(out)) *detail += "; could not save the preferred output";
        if (delete_original) {
            if (input.split || source_directory) { *detail += ", split originals kept"; return 0; }
            rc = UsbDeleteFile(it.path);
            if (R_SUCCEEDED(rc)) {
                *detail += ", original deleted";
            } else {
                CmUsbStatus st{};
                serviceDispatch(&g_usb, CmUsbCmd_GetStatus, .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out }, .buffers = { { &st, sizeof(st) } });
                char b[96];
                snprintf(b, sizeof(b), ", original could not be deleted (0x%x, errno %u)", rc, st.last_errno);
                *detail += b;
            }
        }
        return 0;
    }

    /* ------------------------------------------------------------------ */
    /* Update / DLC installer                                              */
    /* ------------------------------------------------------------------ */

    constexpr u8 MetaType_Application  = 0x80;
    constexpr u8 MetaType_Patch        = 0x81;
    constexpr u8 MetaType_AddOnContent = 0x82;

    struct PackagedMetaHeader {
        u64 id; u32 version; u8 type; u8 platform; u16 extended_header_size;
        u16 content_count; u16 content_meta_count; u8 attributes; u8 storage_id; u8 install_type; u8 committed;
        u32 required_download_system_version; u32 reserved;
    };
    static_assert(sizeof(PackagedMetaHeader) == 0x20);

    struct ContentStorageRecord { NcmContentMetaKey key; u8 storage_id; u8 reserved[7]; };
    static_assert(sizeof(ContentStorageRecord) == 0x18);

    bool g_ncm_ok = false;

    int HexValue(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    bool ParseContentId(NcmContentId *out, const std::string &name) {
        if (name.size() < 32) return false;
        for (int i = 0; i < 16; i++) {
            const int hi = HexValue(name[2 * i]), lo = HexValue(name[2 * i + 1]);
            if (hi < 0 || lo < 0) return false;
            out->c[i] = (u8)((hi << 4) | lo);
        }
        return true;
    }

    u64 InfoSize(const NcmContentInfo &ci) { return (u64)ci.size_low | ((u64)ci.size_high << 32); }

    const char *StorageName(NcmStorageId id) { return id == NcmStorageId_BuiltInUser ? "system memory" : "microSD card"; }

    /* Newest installed version of `id` on either storage. */
    bool GetInstalled(u64 id, NcmContentMetaKey *out_key, NcmStorageId *out_storage) {
        if (!g_ncm_ok) return false;
        bool found = false;
        for (const auto storage : { NcmStorageId_SdCard, NcmStorageId_BuiltInUser }) {
            NcmContentMetaDatabase db;
            if (R_FAILED(ncmOpenContentMetaDatabase(&db, storage))) continue;
            NcmContentMetaKey key{};
            if (R_SUCCEEDED(ncmContentMetaDatabaseGetLatestContentMetaKey(&db, &key, id)) && (!found || key.version > out_key->version)) {
                *out_key = key; *out_storage = storage; found = true;
            }
            ncmContentMetaDatabaseClose(&db);
        }
        return found;
    }

    Result ImportTicket(const std::vector<u8> &tik, const std::vector<u8> &cert) {
        Service es;
        Result rc = smGetService(&es, "es");
        if (R_FAILED(rc)) return rc;
        rc = serviceDispatch(&es, 1,
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In, SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
            .buffers      = { { tik.data(), tik.size() }, { cert.data(), cert.size() } },
        );
        serviceClose(&es);
        return rc;
    }

    /* IApplicationManagerInterface. On [3.0.0+] libnx does not open it in nsInitialize(): it must be fetched
       from ns:am2 (cmd 7996), otherwise every call goes to an empty session and fails. */
    Result OpenAppManager(Service *out) {
        if (hosversionAtLeast(3, 0, 0)) return nsGetApplicationManagerInterface(out);
        *out = *nsGetServiceSession_ApplicationManagerInterface();
        return 0;
    }
    void CloseAppManager(Service *srv) { if (hosversionAtLeast(3, 0, 0)) serviceClose(srv); }

    /* Rewrites HOME's application record: the new key replaces any older one with the same id, and the base
       game is listed on the game card when it is not installed (it comes from the CartMount virtual card). */
    Result PushApplicationRecord(u64 application_id, const NcmContentMetaKey &key, NcmStorageId storage) {
        Result rc = nsInitialize();
        if (R_FAILED(rc)) return rc;
        Service am_srv;
        rc = OpenAppManager(&am_srv);
        if (R_FAILED(rc)) { nsExit(); return rc; }
        Service *am = &am_srv;
        std::vector<ContentStorageRecord> records;
        {
            std::vector<ContentStorageRecord> buf(64);
            const struct { s32 offset; u32 pad; u64 application_id; } in = { 0, 0, application_id };
            s32 count = 0;
            if (R_SUCCEEDED(serviceDispatchInOut(am, 17, in, count,
                .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
                .buffers      = { { buf.data(), buf.size() * sizeof(ContentStorageRecord) } },
            ))) {
                for (s32 i = 0; i < count && i < 64; i++) if (buf[i].key.id != key.id) records.push_back(buf[i]);
            }
        }
        ContentStorageRecord rec{};
        rec.key = key; rec.storage_id = (u8)storage;
        records.push_back(rec);

        bool has_base = false;
        for (const auto &r : records) if (r.key.id == application_id && r.key.type == MetaType_Application) has_base = true;
        if (!has_base) {
            NcmContentMetaKey ik{}; NcmStorageId is = NcmStorageId_None;
            ContentStorageRecord base{};
            base.key.id = application_id;
            base.key.type = MetaType_Application;
            base.key.install_type = NcmContentInstallType_Full;
            if (GetInstalled(application_id, &ik, &is)) { base.key = ik; base.storage_id = (u8)is; }
            else base.storage_id = NcmStorageId_GameCard;
            records.insert(records.begin(), base);
        }

        serviceDispatchIn(am, 27, application_id);
        const struct { u8 last_modified_event; u8 pad[7]; u64 application_id; } in = { 3, {}, application_id };
        rc = serviceDispatchIn(am, 16, in,
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
            .buffers      = { { records.data(), records.size() * sizeof(ContentStorageRecord) } },
        );
        CloseAppManager(am);
        nsExit();
        return rc;
    }

    /* Streams a package file's original NCA bytes (.nca copied, .ncz decompressed). */
    template<typename Sink>
    Result StreamContent(Image &img, const FileEntry &f, Sink sink) {
        static std::vector<u8> buf(0x400000);
        if (EndsWith(f.name, ".ncz")) {
            u64 sz = 0;
            return StreamNcz(img, f, buf.data(), buf.size(), &sz, sink, [&](u64 raw) { Progress(raw); });
        }
        u64 done = 0;
        while (done < f.size) {
            const size_t cur = (size_t)std::min<u64>(buf.size(), f.size - done);
            Result rc = img.Read(f.offset + done, buf.data(), cur);
            if (R_FAILED(rc)) return rc;
            rc = sink(buf.data(), cur);
            if (R_FAILED(rc)) return rc;
            done += cur;
            Progress(done);
        }
        return 0;
    }

    /* Writes one content into a placeholder and registers it. */
    Result InstallContent(NcmContentStorage &cs, Image &img, const FileEntry &f, const NcmContentId &cid, u64 size) {
        NcmPlaceHolderId ph;
        Result rc = ncmContentStorageGeneratePlaceHolderId(&cs, &ph);
        if (R_FAILED(rc)) return rc;
        ncmContentStorageDeletePlaceHolder(&cs, &ph);
        rc = ncmContentStorageCreatePlaceHolder(&cs, &cid, &ph, (s64)size);
        if (R_FAILED(rc)) { SetError("Not enough free space?"); return rc; }
        u64 off = 0;
        rc = StreamContent(img, f, [&](const void *d, size_t n) -> Result {
            if (g_cancel) return ResultCancelled;
            if (off + n > size) { SetError(f.name + ": larger than its record"); return MAKERESULT(Module_Libnx, LibnxError_BadInput); }
            Result r = ncmContentStorageWritePlaceHolder(&cs, &ph, off, d, n);
            off += n;
            return r;
        });
        if (R_SUCCEEDED(rc) && off != size) { SetError(f.name + ": size mismatch"); rc = MAKERESULT(Module_Libnx, LibnxError_BadInput); }
        if (R_SUCCEEDED(rc)) rc = ncmContentStorageRegister(&cs, &cid, &ph);
        if (R_FAILED(rc)) ncmContentStorageDeletePlaceHolder(&cs, &ph);
        g_done_base += f.size;
        return rc;
    }

    /* Reads the packaged .cnmt out of a registered meta NCA (the system decrypts it). */
    Result ReadPackagedMeta(NcmContentStorage &cs, const NcmContentId &cid, std::vector<u8> &out) {
        char path[FS_MAX_PATH] = {};
        Result rc = ncmContentStorageGetPath(&cs, path, sizeof(path), &cid);
        if (R_FAILED(rc)) return rc;
        FsFileSystem fs;
        rc = fsOpenFileSystemWithId(&fs, 0, FsFileSystemType_ContentMeta, path, FsContentAttributes_None);
        if (R_FAILED(rc)) { SetError("Cannot open the content meta (keys/firmware too old?)"); return rc; }
        FsDir dir;
        rc = fsFsOpenDirectory(&fs, "/", FsDirOpenMode_ReadFiles, &dir);
        std::string name;
        if (R_SUCCEEDED(rc)) {
            FsDirectoryEntry e; s64 n = 0;
            while (R_SUCCEEDED(fsDirRead(&dir, &n, 1, &e)) && n == 1) {
                if (EndsWith(e.name, ".cnmt")) { name = std::string("/") + e.name; break; }
            }
            fsDirClose(&dir);
        }
        if (R_SUCCEEDED(rc) && name.empty()) rc = MAKERESULT(Module_Libnx, LibnxError_NotFound);
        if (R_SUCCEEDED(rc)) {
            FsFile file;
            rc = fsFsOpenFile(&fs, name.c_str(), FsOpenMode_Read, &file);
            if (R_SUCCEEDED(rc)) {
                s64 size = 0;
                rc = fsFileGetSize(&file, &size);
                if (R_SUCCEEDED(rc) && (size < (s64)sizeof(PackagedMetaHeader) || size > 0x100000)) rc = MAKERESULT(Module_Libnx, LibnxError_BadInput);
                if (R_SUCCEEDED(rc)) {
                    out.resize(size);
                    u64 read = 0;
                    rc = fsFileRead(&file, 0, out.data(), size, FsReadOption_None, &read);
                    if (R_SUCCEEDED(rc) && read != (u64)size) rc = MAKERESULT(Module_Libnx, LibnxError_IoError);
                }
                fsFileClose(&file);
            }
        }
        fsFsClose(&fs);
        return rc;
    }

    /* Removes an installed content meta and its contents (except ids in `keep`). */
    void RemoveInstalled(NcmStorageId storage, const NcmContentMetaKey &key, const std::vector<NcmContentId> &keep) {
        NcmContentMetaDatabase db; NcmContentStorage cs;
        if (R_FAILED(ncmOpenContentMetaDatabase(&db, storage))) return;
        if (R_SUCCEEDED(ncmOpenContentStorage(&cs, storage))) {
            std::vector<NcmContentInfo> infos(64);
            s32 n = 0;
            if (R_SUCCEEDED(ncmContentMetaDatabaseListContentInfo(&db, &n, infos.data(), infos.size(), &key, 0))) {
                for (s32 i = 0; i < n; i++) {
                    bool shared = false;
                    for (const auto &k : keep) if (memcmp(&k, &infos[i].content_id, sizeof(NcmContentId)) == 0) shared = true;
                    if (!shared) ncmContentStorageDelete(&cs, &infos[i].content_id);
                }
            }
            ncmContentStorageClose(&cs);
        }
        ncmContentMetaDatabaseRemove(&db, &key);
        ncmContentMetaDatabaseCommit(&db);
        ncmContentMetaDatabaseClose(&db);
    }

    /* Installs one update/DLC package. *detail gets a one-line outcome. With `force`, any installed
       version (same, older or newer) is removed first and the package is installed from scratch. */
    Result Install(const InstallItem &it, NcmStorageId target, bool force, std::string *detail) {
        g_job_title = DisplayName(BaseName(it.path));
        g_job_output = std::string(it.is_update ? "update" : "DLC") + " to " + StorageName(target);
        g_job_verb = "Installing";
        g_job_line = "Installing " + g_job_output;
        g_error.clear();
        g_done_base = 0; g_last_ms = 0;
        g_total = it.size;
        DrawProgressFrame(0, it.size);
        auto fail = [&](const char *what, Result rc) {
            char b[200]; snprintf(b, sizeof(b), "%s (0x%x)%s%s", what, rc, g_error.empty() ? "" : ": ", g_error.c_str());
            *detail = b; return rc;
        };

        Image img;
        Result rc = img.Open(it.path);
        if (R_FAILED(rc)) return fail("Cannot open package", rc);
        Partition p;
        rc = ReadPartition(img, 0, img.size, p);
        if (R_FAILED(rc) || p.is_hfs) return fail("Not an NSP/NSZ", R_FAILED(rc) ? rc : MAKERESULT(Module_Libnx, LibnxError_BadInput));

        const FileEntry *cnmt = nullptr;
        for (const auto &f : p.files) if (EndsWith(f.name, ".cnmt.nca") || EndsWith(f.name, ".cnmt.ncz")) cnmt = &f;
        NcmContentId meta_id;
        if (cnmt == nullptr || !ParseContentId(&meta_id, cnmt->name)) return fail("No content meta in package", MAKERESULT(Module_Libnx, LibnxError_NotFound));

        NcmContentStorage cs;
        rc = ncmOpenContentStorage(&cs, target);
        if (R_FAILED(rc)) return fail("Cannot open storage", rc);
        std::vector<NcmContentId> added;
        auto rollback = [&]() { for (const auto &c : added) ncmContentStorageDelete(&cs, &c); };

        /* 1. Meta NCA first: the system decrypts it for us once it is registered. */
        bool has = false;
        ncmContentStorageHas(&cs, &has, &meta_id);
        u64 meta_size = 0;
        if (!has) {
            std::vector<u8> meta_nca;
            rc = StreamContent(img, *cnmt, [&](const void *d, size_t n) -> Result {
                if (meta_nca.size() + n > 0x1000000) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
                meta_nca.insert(meta_nca.end(), (const u8 *)d, (const u8 *)d + n); return 0;
            });
            if (R_SUCCEEDED(rc)) {
                NcmPlaceHolderId ph;
                rc = ncmContentStorageGeneratePlaceHolderId(&cs, &ph);
                if (R_SUCCEEDED(rc)) {
                    ncmContentStorageDeletePlaceHolder(&cs, &ph);
                    rc = ncmContentStorageCreatePlaceHolder(&cs, &meta_id, &ph, (s64)meta_nca.size());
                    if (R_SUCCEEDED(rc)) rc = ncmContentStorageWritePlaceHolder(&cs, &ph, 0, meta_nca.data(), meta_nca.size());
                    if (R_SUCCEEDED(rc)) rc = ncmContentStorageRegister(&cs, &meta_id, &ph);
                    if (R_FAILED(rc)) ncmContentStorageDeletePlaceHolder(&cs, &ph);
                }
            }
            if (R_FAILED(rc)) { ncmContentStorageClose(&cs); return fail("Meta install failed", rc); }
            added.push_back(meta_id);
            meta_size = meta_nca.size();
        } else {
            s64 sz = 0;
            ncmContentStorageGetSizeFromContentId(&cs, &sz, &meta_id);
            meta_size = (u64)sz;
        }
        g_done_base += cnmt->size;

        std::vector<u8> meta;
        rc = ReadPackagedMeta(cs, meta_id, meta);
        if (R_FAILED(rc)) { rollback(); ncmContentStorageClose(&cs); return fail("Cannot read content meta", rc); }
        const auto *mh = (const PackagedMetaHeader *)meta.data();
        const size_t ext = mh->extended_header_size;
        const size_t infos_off = sizeof(PackagedMetaHeader) + ext;
        if (infos_off + mh->content_count * sizeof(NcmPackagedContentInfo) + mh->content_meta_count * sizeof(NcmContentMetaInfo) > meta.size()) {
            rollback(); ncmContentStorageClose(&cs); return fail("Corrupt content meta", MAKERESULT(Module_Libnx, LibnxError_BadInput));
        }
        if (mh->type != MetaType_Patch && mh->type != MetaType_AddOnContent) {
            rollback(); ncmContentStorageClose(&cs);
            *detail = mh->type == MetaType_Application ? "This is a base game; mount it in the USB Cart Mounter overlay instead" : "Not an update or DLC";
            return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        }
        const u64 app_id = ext >= 8 ? *(const u64 *)(meta.data() + sizeof(PackagedMetaHeader)) : 0;
        const char *kind = mh->type == MetaType_Patch ? "Update" : "DLC";

        NcmContentMetaKey key{};
        key.id = mh->id; key.version = mh->version; key.type = mh->type; key.install_type = NcmContentInstallType_Full;

        /* Already installed (same or newer)? Just make sure HOME's record is right. */
        NcmContentMetaKey old_key{}; NcmStorageId old_storage = NcmStorageId_None;
        bool had_old = GetInstalled(mh->id, &old_key, &old_storage);
        if (force) {
            /* Remove every installed version on both storages; keep only the meta NCA just registered. */
            for (const auto st : { NcmStorageId_SdCard, NcmStorageId_BuiltInUser }) {
                NcmContentMetaDatabase db;
                if (R_FAILED(ncmOpenContentMetaDatabase(&db, st))) continue;
                NcmContentMetaKey k{};
                std::vector<NcmContentMetaKey> keys;
                while (R_SUCCEEDED(ncmContentMetaDatabaseGetLatestContentMetaKey(&db, &k, mh->id)) && keys.size() < 16) {
                    keys.push_back(k);
                    ncmContentMetaDatabaseClose(&db);
                    RemoveInstalled(st, k, st == target ? std::vector<NcmContentId>{ meta_id } : std::vector<NcmContentId>{});
                    if (R_FAILED(ncmOpenContentMetaDatabase(&db, st))) break;
                }
                ncmContentMetaDatabaseClose(&db);
            }
            had_old = false;
        }
        if (had_old && old_key.version >= mh->version) {
            rollback(); ncmContentStorageClose(&cs);
            const Result rr = PushApplicationRecord(app_id, old_key, old_storage);
            char b[160]; snprintf(b, sizeof(b), "%s v%u is already installed (%s), HOME record %s", kind, old_key.version, StorageName(old_storage), R_SUCCEEDED(rr) ? "updated" : "NOT updated");
            *detail = b;
            return 0;
        }

        /* 2. Tickets (titlekey-encrypted content). */
        for (const auto &f : p.files) {
            if (!EndsWith(f.name, ".tik")) continue;
            const std::string cert_name = f.name.substr(0, f.name.size() - 4) + ".cert";
            const FileEntry *cert = nullptr;
            for (const auto &c : p.files) if (c.name == cert_name) cert = &c;
            if (cert == nullptr || f.size > 0x1000 || cert->size > 0x2000) continue;
            std::vector<u8> tik(f.size), crt(cert->size);
            if (R_FAILED(img.Read(f.offset, tik.data(), tik.size())) || R_FAILED(img.Read(cert->offset, crt.data(), crt.size()))) continue;
            const Result r = ImportTicket(tik, crt);
            if (R_FAILED(r)) { rollback(); ncmContentStorageClose(&cs); return fail("Ticket import failed", r); }
        }

        /* 3. Contents. */
        const auto *pinfos = (const NcmPackagedContentInfo *)(meta.data() + infos_off);
        std::vector<NcmContentInfo> kept;
        for (u16 i = 0; i < mh->content_count; i++) {
            const NcmContentInfo &ci = pinfos[i].info;
            if (ci.content_type == NcmContentType_DeltaFragment) continue;
            kept.push_back(ci);
            if (ci.content_type == NcmContentType_Meta) continue;
            bool present = false;
            ncmContentStorageHas(&cs, &present, &ci.content_id);
            if (present) continue;
            const FileEntry *src = nullptr;
            for (const auto &f : p.files) {
                NcmContentId id;
                if ((EndsWith(f.name, ".nca") || EndsWith(f.name, ".ncz")) && ParseContentId(&id, f.name) && memcmp(&id, &ci.content_id, sizeof(id)) == 0) src = &f;
            }
            if (src == nullptr) { rollback(); ncmContentStorageClose(&cs); return fail("Package is missing a content file", MAKERESULT(Module_Libnx, LibnxError_NotFound)); }
            rc = InstallContent(cs, img, *src, ci.content_id, InfoSize(ci));
            if (R_FAILED(rc)) {
                rollback(); ncmContentStorageClose(&cs);
                if (rc == ResultCancelled) { *detail = "Cancelled"; return rc; }
                return fail("Content install failed", rc);
            }
            added.push_back(ci.content_id);
        }

        /* 4. Content meta database entry (packaged meta -> installed meta layout). */
        std::vector<u8> conv;
        {
            NcmContentMetaHeader h{};
            h.extended_header_size = mh->extended_header_size;
            h.content_count = (u16)(kept.size() + 1);
            h.content_meta_count = mh->content_meta_count;
            h.attributes = mh->attributes;
            h.storage_id = mh->platform;
            NcmContentInfo mi{};
            mi.content_id = meta_id;
            mi.size_low = (u32)meta_size; mi.size_high = (u8)(meta_size >> 32);
            mi.content_type = NcmContentType_Meta;
            auto put = [&](const void *d, size_t n) { conv.insert(conv.end(), (const u8 *)d, (const u8 *)d + n); };
            put(&h, sizeof(h));
            put(meta.data() + sizeof(PackagedMetaHeader), ext);
            put(&mi, sizeof(mi));
            for (const auto &ci : kept) put(&ci, sizeof(ci));
            put(meta.data() + infos_off + mh->content_count * sizeof(NcmPackagedContentInfo), mh->content_meta_count * sizeof(NcmContentMetaInfo));
        }
        NcmContentMetaDatabase db;
        rc = ncmOpenContentMetaDatabase(&db, target);
        if (R_SUCCEEDED(rc)) {
            rc = ncmContentMetaDatabaseSet(&db, &key, conv.data(), conv.size());
            if (R_SUCCEEDED(rc)) rc = ncmContentMetaDatabaseCommit(&db);
            ncmContentMetaDatabaseClose(&db);
        }
        if (R_FAILED(rc)) { rollback(); ncmContentStorageClose(&cs); return fail("Database update failed", rc); }
        ncmContentStorageClose(&cs);

        /* 5. Remove the older version this one replaces (frees its space). */
        if (had_old) {
            std::vector<NcmContentId> keep{ meta_id };
            for (const auto &k : kept) keep.push_back(k.content_id);
            RemoveInstalled(old_storage, old_key, keep);
        }

        /* 6. HOME's application record. */
        rc = PushApplicationRecord(app_id, key, target);
        char b[160];
        char rec[48] = "";
        if (R_FAILED(rc)) snprintf(rec, sizeof(rec), " (HOME record not updated, 0x%x)", rc);
        snprintf(b, sizeof(b), "%s v%u %sinstalled to %s%s", kind, mh->version, force ? "re" : "", StorageName(target), rec);
        *detail = b;
        return 0;
    }

    /* ------------------------------------------------------------------ */
    /* Diagnostics: what HOME / ncm think about an application             */
    /* ------------------------------------------------------------------ */

    std::string Hex16(u64 v) { char b[20]; snprintf(b, sizeof(b), "%016lX", v); return b; }

    const char *StorageShort(u8 s) {
        switch (s) { case 2: return "GameCard"; case 3: return "System"; case 4: return "NAND"; case 5: return "SD"; case 6: return "Any"; default: return "?"; }
    }
    const char *TypeShort(u8 t) {
        switch (t) { case 0x80: return "App"; case 0x81: return "Patch"; case 0x82: return "DLC"; case 0x83: return "Delta"; default: return "?"; }
    }

    std::vector<std::string> Diagnose(u64 app_id) {
        std::vector<std::string> out;
        char b[256];
        auto add = [&](const char *fmt, auto... args) { snprintf(b, sizeof(b), fmt, args...); out.push_back(b); };
        const u64 patch_id = app_id | 0x800;
        add("Application %s  (update %s)", Hex16(app_id).c_str(), Hex16(patch_id).c_str());

        if (g_has_srv) {
            CmSrvStatus st{};
            serviceDispatch(&g_srv, CmSrvCmd_GetStatus, .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out }, .buffers = { { &st, sizeof(st) } });
            add("CartMount v1 card state: %u", st.state);
        }

        /* ncm */
        for (const auto storage : { NcmStorageId_SdCard, NcmStorageId_BuiltInUser }) {
            const char *sn = storage == NcmStorageId_SdCard ? "SD" : "NAND";
            NcmContentMetaDatabase db;
            Result rc = ncmOpenContentMetaDatabase(&db, storage);
            if (R_FAILED(rc)) { add("ncm %s: open db 0x%x", sn, rc); continue; }
            NcmContentStorage cs;
            const bool cs_ok = R_SUCCEEDED(ncmOpenContentStorage(&cs, storage));
            for (const u64 id : { app_id, patch_id }) {
                NcmContentMetaKey key{};
                rc = ncmContentMetaDatabaseGetLatestContentMetaKey(&db, &key, id);
                if (R_FAILED(rc)) { add("ncm %s: %s none (0x%x)", sn, id == app_id ? "app" : "patch", rc); continue; }
                add("ncm %s: %s v%u type %s", sn, Hex16(key.id).c_str(), key.version, TypeShort(key.type));
                std::vector<NcmContentInfo> infos(32);
                s32 n = 0;
                rc = ncmContentMetaDatabaseListContentInfo(&db, &n, infos.data(), infos.size(), &key, 0);
                if (R_FAILED(rc)) { add("    list contents 0x%x", rc); continue; }
                for (s32 i = 0; i < n; i++) {
                    bool has = false;
                    if (cs_ok) ncmContentStorageHas(&cs, &has, &infos[i].content_id);
                    char id[33];
                    for (int j = 0; j < 16; j++) snprintf(id + 2 * j, 3, "%02x", infos[i].content_id.c[j]);
                    add("    type %u %s %s %s", infos[i].content_type, id, GiB(InfoSize(infos[i])).c_str(), has ? "present" : "MISSING");
                }
            }
            if (cs_ok) ncmContentStorageClose(&cs);
            ncmContentMetaDatabaseClose(&db);
        }

        /* ns */
        Result rc = nsInitialize();
        if (R_FAILED(rc)) { add("nsInitialize 0x%x", rc); return out; }
        {
            Service am_srv;
            const Result orc = OpenAppManager(&am_srv);
            if (R_FAILED(orc)) add("ns app manager: open 0x%x", orc);
            Service *am = &am_srv;
            std::vector<ContentStorageRecord> recs(32);
            const struct { s32 offset; u32 pad; u64 application_id; } in = { 0, 0, app_id };
            s32 count = 0;
            rc = serviceDispatchInOut(am, 17, in, count,
                .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
                .buffers      = { { recs.data(), recs.size() * sizeof(ContentStorageRecord) } },
            );
            if (R_SUCCEEDED(orc)) CloseAppManager(am);
            add("ns record: rc 0x%x, %d entries", rc, count);
            for (s32 i = 0; i < count && i < 32; i++)
                add("    %s v%u %s on %s", Hex16(recs[i].key.id).c_str(), recs[i].key.version, TypeShort(recs[i].key.type), StorageShort(recs[i].storage_id));
        }
        {
            std::vector<NsApplicationContentMetaStatus> st(16);
            s32 n = 0;
            rc = nsListApplicationContentMetaStatus(app_id, 0, st.data(), st.size(), &n);
            add("ns meta status: rc 0x%x, %d entries", rc, n);
            for (s32 i = 0; i < n && i < 16; i++)
                add("    %s v%u on %s rights_check %u", TypeShort(st[i].meta_type), st[i].version, StorageShort(st[i].storageID), st[i].rights_check);
        }
        {
            NsApplicationView view{};
            rc = nsGetApplicationView(&view, &app_id, 1);
            std::string hex;
            const u8 *v = (const u8 *)&view;
            for (size_t i = 8; i < sizeof(view) && i < 0x48; i++) { char h[4]; snprintf(h, sizeof(h), "%02x", v[i]); hex += h; if (i % 8 == 7) hex += ' '; }
            add("ns view: rc 0x%x", rc);
            add("    %s", hex.c_str());
        }
        rc = nsCheckApplicationLaunchVersion(app_id);
        add("ns launch version check: 0x%x%s", rc, R_SUCCEEDED(rc) ? " (OK)" : " (update required)");
        nsExit();
        return out;
    }

    void TextScreen(const std::string &title, const std::vector<std::string> &lines, const std::string &note) {
        size_t top = 0;
        constexpr size_t Rows = 18;
        while (appletMainLoop()) {
            padUpdate(&g_pad);
            const u64 k = padGetButtonsDown(&g_pad);
            if (k & (HidNpadButton_A | HidNpadButton_B | HidNpadButton_Plus)) break;
            const int nav = HoldNav();
            if (nav > 0 && top + Rows < lines.size()) top++;
            if (nav < 0 && top > 0) top--;
            ui::BeginFrame();
            ui::Background();
            Header();
            ui::RoundRectOutlined(30, 90, 1220, 550, 14, ui::Panel, ui::PanelEdge);
            ui::DrawText(56, 100, title, 24, ui::Text);
            ui::DrawTextRight(1224, 106, note, 15, ui::TextDim);
            for (size_t i = top; i < lines.size() && i < top + Rows; i++) {
                const auto &l = lines[i];
                const bool bad = l.find("MISSING") != std::string::npos || l.find("update required") != std::string::npos;
                ui::DrawText(56, 140 + (int)(i - top) * 27, ui::Ellipsize(l, 16, 1170), 16, bad ? ui::Error : ui::TextDim);
            }
            Footer({ { "UP / DOWN", "Scroll", false }, { "A", "OK", true } }, "", "");
            ui::EndFrame();
        }
    }

    void Message(const std::string &title, const std::string &body, ui::Color accent) {
        while (appletMainLoop()) {
            padUpdate(&g_pad);
            const u64 k = padGetButtonsDown(&g_pad);
            if (k & (HidNpadButton_A | HidNpadButton_B | HidNpadButton_Plus)) break;
            ui::BeginFrame();
            ui::Background();
            Header();
            ui::RoundRectOutlined(30, 96, 1220, 200, 14, ui::Panel, ui::PanelEdge);
            ui::DrawText(62, 118, title, 30, ui::Text);
            int y = 168;
            size_t start = 0;
            while (start <= body.size()) {
                size_t nl = body.find('\n', start);
                if (nl == std::string::npos) nl = body.size();
                ui::DrawText(64, y, body.substr(start, nl - start), 18, y == 168 ? accent : ui::TextDim);
                y += 28;
                start = nl + 1;
            }
            Footer({ { "A", "OK", true } }, "", "");
            ui::EndFrame();
        }
    }

    void Results(const std::vector<JobResult> &res) {
        size_t ok = 0;
        for (const auto &r : res) ok += r.ok;
        /* Full list in a log so nothing is lost when there are many. */
        mkdir("sdmc:/config", 0777);
        mkdir("sdmc:/config/usbcart", 0777);
        if (FILE *f = fopen(g_tab == 0 ? "sdmc:/config/usbcart/convert.log" : "sdmc:/config/usbcart/install.log", "w")) {
            fprintf(f, "%zu of %zu ok\n", ok, res.size());
            for (const auto &r : res) fprintf(f, "%s  %s\n    %s\n", r.ok ? "OK  " : "FAIL", r.name.c_str(), r.detail.c_str());
            fclose(f);
        }
        /* Failures first. */
        std::vector<const JobResult *> order;
        for (const auto &r : res) if (!r.ok) order.push_back(&r);
        for (const auto &r : res) if (r.ok) order.push_back(&r);
        size_t top = 0;
        constexpr size_t Rows = 8;
        while (appletMainLoop()) {
            padUpdate(&g_pad);
            const u64 k = padGetButtonsDown(&g_pad);
            if (k & (HidNpadButton_A | HidNpadButton_B)) break;
            const int nav = HoldNav();
            if (nav > 0 && top + Rows < order.size()) top++;
            if (nav < 0 && top > 0) top--;
            ui::BeginFrame();
            ui::Background();
            Header();
            const int h = 120 + (int)std::min<size_t>(order.size(), Rows) * 54;
            ui::RoundRectOutlined(30, 96, 1220, h, 14, ui::Panel, ui::PanelEdge);
            char t[96];
            snprintf(t, sizeof(t), ok == res.size() ? "Done" : "Finished with errors");
            ui::DrawText(62, 118, t, 30, ui::Text);
            snprintf(t, sizeof(t), g_tab == 0 ? "%zu of %zu converted" : "%zu of %zu installed", ok, res.size());
            ui::DrawText(64, 160, t, 18, ok == res.size() ? ui::Accent : ui::Warn);
            ui::DrawTextRight(1214, 162, g_tab == 0 ? "Saved to sd:/config/usbcart/convert.log" : "Saved to sd:/config/usbcart/install.log", 15, ui::TextDim);
            int y = 200;
            for (size_t i = top; i < order.size() && i < top + Rows; i++) {
                const JobResult &r = *order[i];
                ui::RoundRect(62, y, 1156, 46, 10, ui::Info);
                ui::RoundRect(78, y + 19, 8, 8, 4, r.ok ? ui::Accent : ui::Error);
                ui::DrawText(98, y + 4, ui::Ellipsize(r.name, 17, 1100), 17, ui::Text);
                ui::DrawText(98, y + 25, ui::Ellipsize(r.detail, 14, 1100), 14, r.ok ? ui::TextDim : ui::Error);
                y += 54;
            }
            Footer(order.size() > Rows ? std::vector<std::tuple<std::string, std::string, bool>>{ { "UP / DOWN", "Scroll", false }, { "A", "OK", true } }
                                       : std::vector<std::tuple<std::string, std::string, bool>>{ { "A", "OK", true } }, "", "");
            ui::EndFrame();
        }
    }

}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&g_pad);
    if (!ui::Initialize()) {
        consoleInit(NULL);
        printf("USB Cart Mounter Manager: could not initialise graphics.\nPress + to exit.\n");
        while (appletMainLoop()) { padUpdate(&g_pad); if (padGetButtonsDown(&g_pad) & HidNpadButton_Plus) break; consoleUpdate(NULL); }
        consoleExit(NULL);
        return 0;
    }
    appletSetAutoSleepDisabled(true);
    appletSetMediaPlaybackState(true);

    if (!HasService(CM_USB_SERVICE_NAME) || R_FAILED(smGetService(&g_usb, CM_USB_SERVICE_NAME))) {
        Message("USB Cart Mounter is not running", "The USB service (cm_usb) was not found.\nBoot the USB Cart Mounter entry in hekate, then open USB Cart Mounter Manager again.", ui::Warn);
        ui::Exit();
        return 0;
    }
    g_has_srv = HasService(CM_SRV_SERVICE_NAME) && R_SUCCEEDED(smGetService(&g_srv, CM_SRV_SERVICE_NAME));

    g_ncm_ok = R_SUCCEEDED(ncmInitialize());

    std::vector<Item> items, games;
    std::vector<bool> marked;
    std::vector<InstallItem> pkg_lists[2];   /* [0] updates, [1] DLC */
    std::vector<bool> pmark_lists[2];
    SharedGameList shared_list;
    auto rebuild_games = [&]() {
        games.clear(); items.clear();
        for (unsigned source = 0; source < 2; source++) {
            auto preferred = shared_list.entries[source];
            usbcart_cache::PreferConverted(preferred);
            for (const auto &entry : preferred) games.push_back(Item{entry.path, entry.size});
            for (const auto &entry : shared_list.entries[source]) {
                if (!source) items.push_back(Item{entry.path, entry.size});
            }
        }
        auto sorted = [](const Item &a, const Item &b) { return strcasecmp(DisplayName(BaseName(a.path)).c_str(), DisplayName(BaseName(b.path)).c_str()) < 0; };
        std::sort(games.begin(), games.end(), sorted);
        std::sort(items.begin(), items.end(), sorted);
        marked.assign(items.size(), false);
    };
    bool utility_scanned = false;
    auto rescan = [&]() {
        std::vector<InstallItem> pkgs;
        std::vector<CmUsbDevice> devs;
        g_drive_label = "No USB drive";
        if (R_SUCCEEDED(UsbListDevices(devs))) {
            for (const auto &d : devs) {
                if (g_tab == 1 || g_tab == 2) {
                    ScanInstall(std::string(d.name) + "/", 0, pkgs);
                }
            }
            if (!devs.empty()) g_drive_label = std::string(devs[0].name) + "  /  " + GiB(devs[0].capacity);
        }
        std::sort(pkgs.begin(), pkgs.end(), [](const InstallItem &a, const InstallItem &b) {
            const int c = strcasecmp(DisplayName(BaseName(a.path)).c_str(), DisplayName(BaseName(b.path)).c_str());
            if (c != 0) return c < 0;
            if (a.tid != b.tid) return a.tid < b.tid;
            return a.version > b.version;
        });
        for (int i = 0; i < 2; i++) pkg_lists[i].clear();
        for (const auto &p : pkgs) pkg_lists[p.is_update ? 0 : 1].push_back(p);
        for (int i = 0; i < 2; i++) pmark_lists[i].assign(pkg_lists[i].size(), false);
        utility_scanned = g_tab == 1 || g_tab == 2;
    };

    /* Clear read-only / hidden / system flags on the whole drive, so originals can always be deleted. */
    auto fix_read_only = [&]() {
        ui::BeginFrame(); ui::Background(); Header();
        ui::RoundRectOutlined(30, 96, 1220, 120, 14, ui::Panel, ui::PanelEdge);
        ui::DrawText(62, 118, "Preparing USB drive...", 30, ui::Text);
        ui::DrawText(64, 164, "Clearing read-only flags and looking for games.", 18, ui::TextDim);
        ui::EndFrame();
        std::vector<CmUsbDevice> devs;
        if (R_SUCCEEDED(UsbListDevices(devs))) {
            for (const auto &d : devs) { u32 n = 0; UsbClearReadOnly(std::string(d.name) + "/", &n); }
        }
    };
    rescan();

    bool to_nand = false;
    {
        FILE *f = fopen("sdmc:/config/usbcart/install_to_nand", "rb");
        if (f) { to_nand = true; fclose(f); }
    }

    size_t sel[4] = {}, top[4] = {};
    bool del = false;
    constexpr size_t Visible = 8;
    std::string convert_request;

    /* Convert request from the USB Cart Mounter overlay (a game it could not unpack): open on Convert with it marked. */
    if (FILE *f = fopen("sdmc:/config/usbcart/convert_request.txt", "rb")) {
        char req[CM_PATH_MAX] = {};
        const size_t n = fread(req, 1, sizeof(req) - 1, f);
        fclose(f);
        remove("sdmc:/config/usbcart/convert_request.txt");
        std::string want(req, n);
        while (!want.empty() && (want.back() == '\n' || want.back() == '\r' || want.back() == ' ')) want.pop_back();
        convert_request = want;
        if (!IsCardMounted()) { g_tab = 0; rescan(); }
        for (size_t i = 0; i < items.size(); i++) {
            if (items[i].path != want) continue;
            g_tab = 0;
            marked[i] = true;
            sel[0] = i;
            top[0] = i >= Visible ? i - Visible + 1 : 0;
            break;
        }
    }

    while (appletMainLoop()) {
        if (shared_list.Poll()) rebuild_games();
        if (!convert_request.empty()) {
            for (size_t i = 0; i < items.size(); i++) if (items[i].path == convert_request) {
                g_tab = 0; marked[i] = true; sel[0] = i; top[0] = i >= Visible ? i - Visible + 1 : 0;
                UsbCartImageName image{}; usbcartImageName(convert_request.c_str(), &image);
                g_output_xci = !strcmp(image.extension, ".xcz");
                convert_request.clear(); break;
            }
        }
        padUpdate(&g_pad);
        const u64 k = padGetButtonsDown(&g_pad);
        if (k & HidNpadButton_Plus) break;
        if (k & HidNpadButton_L) g_tab = (g_tab + 3) % 4;
        if (k & HidNpadButton_R) g_tab = (g_tab + 1) % 4;
        if ((g_tab == 1 || g_tab == 2) && !utility_scanned) {
            if (IsCardMounted()) {
                Message("Virtual game card is mounted", "Eject it in the overlay before scanning conversion or update/DLC files.", ui::Warn);
                g_tab = 3;
            } else {
                fix_read_only();
                rescan();
            }
        }
        auto &pkgs = pkg_lists[g_tab == 2 ? 1 : 0];
        auto &pmarked = pmark_lists[g_tab == 2 ? 1 : 0];

        const size_t count = g_tab == 3 ? games.size() : g_tab == 0 ? items.size() : pkgs.size();
        std::vector<bool> &mk = g_tab == 0 ? marked : pmarked;
        size_t &s = sel[g_tab], &t = top[g_tab];
        if (s >= count) s = count ? count - 1 : 0;
        if (count) {
            const int nav = HoldNav();
            if (nav > 0) s = (s + 1) % count;
            if (nav < 0) s = (s + count - 1) % count;
            if (g_tab != 3 && (k & HidNpadButton_X)) mk[s] = !mk[s];
            if (g_tab != 3 && (k & HidNpadButton_ZL)) {
                bool all = true;
                for (bool m : mk) all = all && m;
                mk.assign(count, !all);
            }
        }

        if (g_tab != 3 && (k & HidNpadButton_Y)) {
            if (g_tab == 0) {
                del = !del;
            } else {
                to_nand = !to_nand;
                mkdir("sdmc:/config", 0777);
                mkdir("sdmc:/config/usbcart", 0777);
                if (to_nand) { FILE *f = fopen("sdmc:/config/usbcart/install_to_nand", "wb"); if (f) fclose(f); }
                else remove("sdmc:/config/usbcart/install_to_nand");
            }
        }
        if (g_tab == 0 && (k & HidNpadButton_ZR)) g_output_xci = !g_output_xci;
        if (k & HidNpadButton_Minus) {
            if (g_tab == 0 || g_tab == 3) {
                shared_list.Refresh(0, true); shared_list.Refresh(1, true); rebuild_games();
            } else {
                if (IsCardMounted()) { Message("Virtual game card is mounted", "Eject it in the overlay before rescanning these files.", ui::Warn); continue; }
                fix_read_only();
            }
            rescan(); for (int i = 0; i < 4; i++) sel[i] = top[i] = 0; continue;
        }
        if (s < t) t = s;
        if (s >= t + Visible) t = s - Visible + 1;

        if ((k & HidNpadButton_StickR) && (g_tab == 1 || g_tab == 2) && count) {
            const InstallItem &pk = pkgs[s];
            if (pk.tid == 0) {
                Message("No title id", "This file name has no [title id], so the game cannot be looked up.", ui::Warn);
            } else {
                const u64 app_id = pk.is_update ? (pk.tid & ~0xFFFull) : ((pk.tid - 0x1000) & ~0xFFFull);
                const auto lines = Diagnose(app_id);
                mkdir("sdmc:/config", 0777);
                mkdir("sdmc:/config/usbcart", 0777);
                FILE *f = fopen("sdmc:/config/usbcart/check.txt", "w");
                if (f) { for (const auto &l : lines) fprintf(f, "%s\n", l.c_str()); fclose(f); }
                TextScreen("Install check", lines, f ? "Saved to sd:/config/usbcart/check.txt" : "");
            }
            continue;
        }

        size_t nmarked = 0;
        if (g_tab != 3) for (bool m : mk) nmarked += m;

        if (g_tab == 3 && (k & HidNpadButton_A) && count) {
            const std::string &path = games[s].path;
            const Result rc = serviceDispatch(&g_usb, UsbCartCmd_QueueInsert,
                .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
                .buffers = { { path.c_str(), path.size() + 1 } });
            if (R_SUCCEEDED(rc)) break; /* close the UI, then release the session to mount */
            char error[160];
            snprintf(error, sizeof(error), "Could not queue the mount (0x%x).\nUse the matching cm_usb sysmodule and boot through USB Cart Mounter.", rc);
            Message("Could not mount game", error, ui::Warn);
        }

        const bool force_job = (k & HidNpadButton_ZR) && (g_tab == 1 || g_tab == 2);
        if (g_tab != 3 && ((k & HidNpadButton_A) || force_job) && count) {
            if (IsCardMounted()) {
                Message("Virtual game card is mounted", "Eject it in the USB Cart Mounter overlay first.\nThe converter reads the drive through the same slot.", ui::Warn);
            } else {
                std::vector<size_t> jobs;
                for (size_t i = 0; i < count; i++) if (mk[i]) jobs.push_back(i);
                if (jobs.empty()) jobs.push_back(s);
                std::vector<JobResult> results;
                g_cancel = false;
                for (size_t j = 0; j < jobs.size(); j++) {
                    char q[48];
                    snprintf(q, sizeof(q), jobs.size() > 1 ? "%zu of %zu" : "", j + 1, jobs.size());
                    g_job_queue = q;
                    std::string detail;
                    Result rc;
                    std::string name;
                    if (g_tab == 0) {
                        rc = Convert(items[jobs[j]], del, &detail);
                        name = DisplayName(BaseName(items[jobs[j]].path));
                    } else {
                        rc = Install(pkgs[jobs[j]], to_nand ? NcmStorageId_BuiltInUser : NcmStorageId_SdCard, force_job, &detail);
                        name = BaseName(pkgs[jobs[j]].path);
                    }
                    results.push_back(JobResult{ name, R_SUCCEEDED(rc), detail });
                    if (g_cancel) break;
                }
                g_cancel = false;
                /* The overlay's cached game list is now out of date. */
                if (g_tab == 0) {
                    bool changed = false;
                    for (const auto &result : results) changed |= result.ok;
                    if (changed) { shared_list.Refresh(0, true); shared_list.Poll(); rebuild_games(); }
                }
                Results(results);
                if (g_tab == 0) { rescan(); sel[0] = top[0] = 0; }
                else pmarked.assign(pkgs.size(), false);
            }
            continue;
        }

        /* ---------- main screen ---------- */
        ui::BeginFrame();
        ui::Background();
        Header();

        /* Tabs */
        {
            char n1[32], n2[32];
            snprintf(n1, sizeof(n1), "Updates (%zu)", pkg_lists[0].size());
            snprintf(n2, sizeof(n2), "DLC (%zu)", pkg_lists[1].size());
            const char *names[4] = { "Convert", n1, n2, "Games" };
            int x = 30;
            for (int i = 0; i < 4; i++) {
                const int w = ui::TextWidth(names[i], 16) + 32;
                ui::RoundRect(x, 88, w, 30, 10, i == g_tab ? ui::Accent : ui::Card);
                ui::DrawText(x + 16, 93, names[i], 16, i == g_tab ? ui::BgTop : ui::TextDim);
                x += w + 10;
            }
            ui::DrawText(x + 6, 95, "L / R", 14, ui::TextDim);
        }

        char label[96];
        if (count == 0) {
            ui::RoundRectOutlined(30, 130, 420, 64, 12, ui::Card, ui::PanelEdge);
            ui::DrawText(46, 141, (g_tab == 3 || g_tab == 0) && shared_list.Loading() ? "Loading game list..." : g_tab == 3 ? "No games found" : g_tab == 0 ? "Nothing to convert" : "Nothing to install", 18, ui::Text);
            ui::DrawText(46, 165, g_tab == 3 ? "USB drive or sd:/games" : g_tab == 0 ? "NSP / XCI / NSZ / XCZ inputs" : g_tab == 1 ? "No update .nsp or .nsz files" : "No DLC .nsp or .nsz files", 14, ui::TextDim);
        }
        for (size_t i = t; i < count && i < t + Visible; i++) {
            const int y = 130 + (int)(i - t) * 64;
            const bool sl = i == s;
            ui::RoundRectOutlined(30, y, 420, 56, 12, sl ? ui::CardSel : ui::Card, sl ? ui::Accent : ui::PanelEdge);
            std::string name, sub;
            if (g_tab == 0 || g_tab == 3) {
                const Item &it = g_tab == 3 ? games[i] : items[i];
                name = DisplayName(BaseName(it.path));
                UsbCartImageName image{};
                usbcartImageName(it.path.c_str(), &image);
                sub = std::string(image.extension + 1) + "  /  " + GiB(it.size);
            } else {
                const auto &pk = pkgs[i];
                name = DisplayName(BaseName(pk.path));
                char v[48]; snprintf(v, sizeof(v), "  v%u", pk.version);
                sub = std::string(pk.is_update ? "Update" : "DLC") + v + "  /  " + GiB(pk.size);
            }
            ui::DrawText(46, y + 7, ui::Ellipsize(name, 18, 340), 18, sl ? ui::Accent : ui::Text);
            ui::DrawText(46, y + 31, sub, 14, ui::TextDim);
            if (g_tab != 3 && mk[i]) {
                ui::RoundRect(414, y + 17, 22, 22, 6, ui::Accent);
                ui::DrawText(419, y + 17, "x", 17, ui::BgTop);
            } else if (sl) {
                ui::RoundRect(422, y + 25, 6, 6, 3, ui::Accent);
            }
        }
        if (count > Visible) {
            const int track = (int)Visible * 64 - 8;
            const int th = std::max(30, (int)(track * Visible / count));
            const int ty = 130 + (int)((track - th) * t / (count - Visible));
            ui::RoundRect(456, 130, 4, track, 2, ui::Divider);
            ui::RoundRect(456, ty, 4, th, 2, ui::AccentDim);
        }

        /* Detail panel */
        ui::RoundRectOutlined(470, 130, 780, 290, 14, ui::Panel, ui::PanelEdge);
        if (count && g_tab == 3) {
            const Item &it = games[s];
            ui::DrawText(500, 148, ui::Ellipsize(DisplayName(BaseName(it.path)), 30, 720), 30, ui::Text);
            ui::DrawText(502, 196, ui::Ellipsize(it.path, 15, 720), 15, ui::TextDim);
            ui::FillRect(500, 222, 720, 1, ui::Divider);
            ui::DrawText(502, 242, "A closes Manager and mounts this game.", 20, ui::Accent);
            ui::DrawText(502, 282, "Wait for the game card icon on the HOME menu.", 17, ui::Text);
            ui::DrawText(502, 322, "An inserted virtual card is replaced. Remove any physical cartridge.", 15, ui::TextDim);
            ui::DrawText(502, 354, "If mounting fails, open the overlay to read its status.", 15, ui::TextDim);
        } else if (count && g_tab == 0) {
            const Item &it = items[s];
            const std::string file = BaseName(it.path);
            ui::DrawText(500, 148, ui::Ellipsize(DisplayName(file), 30, 720), 30, ui::Text);
            UsbCartImageName image{}; usbcartImageName(it.path.c_str(), &image);
            std::string type = image.extension + 1;
            for (auto &c : type) c = (char)toupper((unsigned char)c);
            std::string sub = type + (g_output_xci ? "  to  XCI" : "  to  NSP");
            const std::string tid = TitleIdOf(file);
            if (!tid.empty()) sub += "  /  " + tid;
            ui::DrawText(502, 190, sub, 15, ui::TextDim);
            ui::FillRect(500, 222, 720, 1, ui::Divider);
            ui::DrawText(502, 236, "Source size", 15, ui::TextDim);
            ui::DrawText(502, 258, GiB(it.size), 20, ui::Text);
            ui::DrawText(720, 236, g_output_xci ? "Output: XCI (ZR to change)" : "Output: NSP (ZR to change)", 15, ui::TextDim);
            ui::DrawText(720, 258, ui::Ellipsize(BaseName(OutputPath(it)), 20, 500), 20, ui::Text);
            ui::RoundRect(500, 306, 720, 92, 10, ui::Info);
            if (nmarked > 0) {
                snprintf(label, sizeof(label), "%zu game%s marked", nmarked, nmarked == 1 ? "" : "s");
                ui::DrawText(518, 320, label, 16, ui::Accent);
                ui::DrawText(518, 344, "A converts every marked game, one after another.", 15, ui::TextDim);
            } else {
                ui::DrawText(518, 320, "Ready to convert", 16, ui::Accent);
                ui::DrawText(518, 344, "Written next to the original; a .part file until it is complete.", 15, ui::TextDim);
            }
            ui::DrawText(518, 368, del ? "The source is deleted after successful conversion." : "The source is kept. Y enables deletion after conversion.", 15, del ? ui::Warn : ui::TextDim);
        } else if (count) {
            const InstallItem &pk = pkgs[s];
            const std::string file = BaseName(pk.path);
            ui::DrawText(500, 148, ui::Ellipsize(DisplayName(file), 30, 720), 30, ui::Text);
            std::string sub = std::string(pk.is_update ? "Update" : "DLC") + (EndsWith(file, ".nsz") ? "  /  NSZ" : "  /  NSP");
            const std::string tid = TitleIdOf(file);
            if (!tid.empty()) sub += "  /  " + tid;
            ui::DrawText(502, 190, sub, 15, ui::TextDim);
            ui::FillRect(500, 222, 720, 1, ui::Divider);
            ui::DrawText(502, 236, "Package version", 15, ui::TextDim);
            snprintf(label, sizeof(label), "v%u", pk.version);
            ui::DrawText(502, 258, label, 20, ui::Text);
            ui::DrawText(720, 236, "Installed", 15, ui::TextDim);
            NcmContentMetaKey ik{}; NcmStorageId is = NcmStorageId_None;
            bool up_to_date = false;
            if (pk.tid && GetInstalled(pk.tid, &ik, &is)) {
                snprintf(label, sizeof(label), "v%u on %s", ik.version, StorageName(is));
                up_to_date = ik.version >= pk.version;
            } else {
                snprintf(label, sizeof(label), pk.tid ? "Not installed" : "Unknown");
            }
            ui::DrawText(720, 258, label, 20, up_to_date ? ui::Accent : ui::Text);
            ui::RoundRect(500, 306, 720, 92, 10, ui::Info);
            if (nmarked > 0) {
                snprintf(label, sizeof(label), "%zu package%s marked", nmarked, nmarked == 1 ? "" : "s");
                ui::DrawText(518, 320, label, 16, ui::Accent);
                ui::DrawText(518, 344, "A installs every marked package, one after another.", 15, ui::TextDim);
            } else {
                ui::DrawText(518, 320, up_to_date ? "Already installed" : "Ready to install", 16, up_to_date ? ui::TextDim : ui::Accent);
                ui::DrawText(518, 344, "A keeps same/newer installed versions. ZR force-reinstalls (removes any installed one).", 15, ui::TextDim);
            }
            snprintf(label, sizeof(label), "Install to: %s  (Y to change)", to_nand ? "System memory" : "microSD card");
            ui::DrawText(518, 368, label, 15, ui::Text);
        } else {
            ui::DrawText(500, 148, "Nothing selected", 30, ui::Text);
            ui::DrawText(502, 190, g_tab == 3 ? "Put games on USB or in sd:/games, then press - to rescan." : g_tab == 0 ? "Put NSP, XCI, NSZ or XCZ games on USB; - refreshes the shared list."
                                              : "Put update/DLC .nsp or .nsz files on the USB drive, then press - to rescan.", 15, ui::TextDim);
        }

        if (g_tab == 3) {
            Footer({ { "UP / DOWN", "Select", false }, { "-", "Rescan", false }, { "A", "Mount and close", true } }, "+", "Exit");
        } else if (g_tab == 0) {
            Footer({ { "X", "Mark", false }, { "Y", del ? "Delete source: On" : "Delete source: Off", false }, { "ZR", g_output_xci ? "Output: XCI" : "Output: NSP", false }, { "ZL", "Mark all", false }, { "-", "Rescan", false }, { "A", nmarked ? "Convert marked" : "Convert", true } }, "+", "Exit");
        } else {
            Footer({ { "X", "Mark", false }, { "Y", to_nand ? "To: System" : "To: microSD", false }, { "ZL", "Mark all", false }, { "-", "Rescan", false }, { "RS", "Check", false }, { "ZR", "Force Install", false }, { "A", nmarked ? "Install marked" : "Install", true } }, "+", "Exit");
        }
        ui::EndFrame();
    }

    if (g_ncm_ok) ncmExit();
    if (g_has_srv) serviceClose(&g_srv);
    appletSetMediaPlaybackState(false);
    appletSetAutoSleepDisabled(false);
    ui::Exit();
    /* Closing this session releases the queued mount only after UI teardown. */
    serviceClose(&g_usb);
    return 0;
}
