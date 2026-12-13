using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;

namespace USBCartPatcher {
public static class Core {
    public static readonly string[] FirmwareLabels = { "23.5.0 exFAT", "23.6.0 exFAT" };
    public static Patch BundledPatch(int firmware) {
        if (firmware < 0 || firmware >= FirmwareLabels.Length) throw new ArgumentOutOfRangeException("firmware");
        return ReadPatch(Assembly.GetExecutingAssembly().GetManifestResourceStream(firmware == 0 ? "release.patch" : "23.6.0.patch"));
    }
    public const int Limit = 64 * 1024 * 1024;
    public const string KipEntry = "atmosphere/kips/usbcart/fs.kip";
    static readonly byte[] Magic = Encoding.ASCII.GetBytes("USBCPAT1");
    public static byte[] Hash(byte[] data) { using (var h = SHA256.Create()) return h.ComputeHash(data); }
    public static string Hex(byte[] data) { return BitConverter.ToString(data).Replace("-", "").ToLowerInvariant(); }
    static void Check(bool ok, string message) { if (!ok) throw new InvalidDataException(message); }
    static int Int(byte[] data, int at) {
        Check(at >= 0 && at <= data.Length - 4, "Truncated KIP/INI1 header.");
        uint n = BitConverter.ToUInt32(data, at);
        Check(n <= Limit, "KIP/INI1 size exceeds the supported limit."); return (int)n;
    }
    static byte[] Slice(byte[] data, int at, int count) {
        Check(at >= 0 && count >= 0 && at <= data.Length - count, "Truncated input data.");
        var result = new byte[count]; Buffer.BlockCopy(data, at, result, 0, count); return result;
    }
    static bool Is(byte[] data, int at, string magic) {
        return at >= 0 && at <= data.Length - magic.Length &&
            Encoding.ASCII.GetString(data, at, magic.Length) == magic;
    }
    // Bounds-checked Nintendo backwards LZ decompression for KIP1 segments.
    static byte[] Blz(byte[] data, int expected) {
        Check(data.Length >= 12, "Truncated BLZ footer.");
        int size = Int(data, data.Length - 12), init = Int(data, data.Length - 8), add = Int(data, data.Length - 4);
        Check(size >= 12 && size <= data.Length && init >= 12 && init <= size &&
            add <= Limit - data.Length && data.Length + add == expected, "Invalid BLZ sizes.");
        int prefix = data.Length - size;
        byte[] buf = new byte[size + add]; Buffer.BlockCopy(data, prefix, buf, 0, size);
        int input = size - init, output = buf.Length;
        while (output > 0) {
            Check(input > 0, "Truncated BLZ control byte."); int control = buf[--input];
            for (int bit = 0; bit < 8 && output > 0; bit++, control <<= 1) {
                if ((control & 128) != 0) {
                    Check(input >= 2, "Truncated BLZ reference."); input -= 2;
                    int v = buf[input] | (buf[input + 1] << 8);
                    int count = Math.Min((v >> 12) + 3, output), distance = (v & 4095) + 3;
                    output -= count;
                    Check(output >= input && output + count - 1 + distance < buf.Length, "Invalid BLZ reference.");
                    for (int j = count - 1; j >= 0; j--) buf[output + j] = buf[output + j + distance];
                } else {
                    Check(input > 0 && output >= input, "Truncated BLZ literal."); buf[--output] = buf[--input];
                }
            }
        }
        var result = new byte[expected]; Buffer.BlockCopy(data, 0, result, 0, prefix);
        Buffer.BlockCopy(buf, 0, result, prefix, buf.Length); return result;
    }
    static int StoredSize(byte[] raw, int start) {
        Check(Is(raw, start, "KIP1") && start <= raw.Length - 256, "Expected a complete KIP1 header.");
        int size = 256;
        for (int i = 0; i < 3; i++) {
            int count = Int(raw, start + 0x28 + i * 16);
            Check(count <= Limit - size, "KIP is too large."); size += count;
        }
        Check(start <= raw.Length - size, "Truncated KIP segments."); return size;
    }
    public static byte[] Normalize(byte[] raw) {
        Check(raw.Length <= Limit, "Input is too large. Select FS.kip1 or ini1.bin, not Package2.");
        if (Is(raw, 0, "INI1")) {
            Check(raw.Length >= 16, "Truncated INI1.");
            int size = Int(raw, 4), count = Int(raw, 8), at = 16, found = 0;
            Check(size == raw.Length && count > 0 && count <= 256, "Invalid INI1 size or module count.");
            byte[] fs = null;
            for (int i = 0; i < count; i++) {
                int length = StoredSize(raw, at);
                Check(at <= size - length, "INI1 module exceeds its container.");
                if (BitConverter.ToUInt64(raw, at + 16) == 0x0100000000000000UL) {
                    found++; fs = Slice(raw, at, length);
                }
                at += length;
            }
            Check(found == 1, "INI1 must contain exactly one FS module."); raw = fs;
        }
        int stored = StoredSize(raw, 0);
        Check(stored == raw.Length, "Unexpected trailing data. Select an extracted FS KIP or INI1.");
        Check(BitConverter.ToUInt64(raw, 16) == 0x0100000000000000UL, "This KIP is not the FS system module.");
        byte[] header = Slice(raw, 0, 256); header[31] &= 0xF8;
        using (var output = new MemoryStream()) {
            output.Write(header, 0, 256); int at = 256;
            for (int i = 0; i < 3; i++) {
                int expanded = Int(raw, 0x24 + i * 16), packed = Int(raw, 0x28 + i * 16);
                byte[] segment = Slice(raw, at, packed); at += packed;
                if ((raw[31] & (1 << i)) != 0 && packed != 0) segment = Blz(segment, expanded);
                Check(segment.Length == expanded && output.Length <= Limit - expanded, "Invalid KIP segment size.");
                byte[] n = BitConverter.GetBytes(expanded); long end = output.Position;
                output.Position = 0x28 + i * 16; output.Write(n, 0, 4); output.Position = end;
                output.Write(segment, 0, segment.Length);
            }
            return output.ToArray();
        }
    }
    public static byte[] ReadDump(string path) {
        Check(new FileInfo(path).Length <= Limit, "Input exceeds 64 MiB. Select an FS KIP or ini1.bin.");
        return Normalize(File.ReadAllBytes(path));
    }
    public sealed class Patch {
        public string Label; public byte[] SourceHash, TargetHash; public int SourceSize, TargetSize;
        internal byte[] Data;
    }
    public static Patch ReadPatch(Stream stream) {
        using (var r = new BinaryReader(stream, Encoding.UTF8)) {
            Check(r.ReadBytes(8).SequenceEqual(Magic), "Invalid patch format.");
            var p = new Patch { Label = r.ReadString(), SourceSize = r.ReadInt32(), SourceHash = r.ReadBytes(32),
                TargetSize = r.ReadInt32(), TargetHash = r.ReadBytes(32) };
            Check(p.SourceSize >= 256 && p.SourceSize <= Limit && p.TargetSize >= 256 && p.TargetSize <= Limit &&
                p.SourceHash.Length == 32 && p.TargetHash.Length == 32, "Invalid patch metadata.");
            using (var z = new DeflateStream(stream, CompressionMode.Decompress))
            using (var data = new MemoryStream()) {
                byte[] buffer = new byte[8192]; int n;
                while ((n = z.Read(buffer, 0, buffer.Length)) > 0) {
                    Check(data.Length + n <= Limit, "Patch data is too large."); data.Write(buffer, 0, n);
                }
                p.Data = data.ToArray();
            }
            return p;
        }
    }
    public static void Validate(byte[] source, Patch patch) {
        Check(source.Length == patch.SourceSize && Hash(source).SequenceEqual(patch.SourceHash),
            "This dump does not match " + patch.Label + ".\nUse an original, unmodified FS dump for the supported firmware and exFAT variant.");
    }
    public static byte[] Apply(byte[] source, Patch patch) {
        Validate(source, patch);
        using (var r = new BinaryReader(new MemoryStream(patch.Data)))
        using (var output = new MemoryStream()) {
            while (r.BaseStream.Position < r.BaseStream.Length) {
                byte op = r.ReadByte(); int at = op == 0 ? r.ReadInt32() : 0, count = r.ReadInt32();
                Check(count > 0 && output.Length <= patch.TargetSize - count, "Invalid patch operation size.");
                if (op == 0) { Check(at >= 0 && at <= source.Length - count, "Invalid patch source range."); output.Write(source, at, count); }
                else {
                    Check(op == 1 && count <= r.BaseStream.Length - r.BaseStream.Position, "Invalid patch literal.");
                    byte[] bytes = r.ReadBytes(count); output.Write(bytes, 0, bytes.Length);
                }
            }
            byte[] target = output.ToArray();
            Check(target.Length == patch.TargetSize && Hash(target).SequenceEqual(patch.TargetHash), "Output verification failed. No output was saved.");
            return target;
        }
    }
    // Copy unchanged blocks from the user's FS; store only new/changed data in the patch.
    public static void CreatePatch(byte[] source, byte[] target, string label, string path) {
        var blocks = new Dictionary<ulong, List<int>>();
        for (int i = 0; i <= source.Length - 16; i += 16) {
            ulong key = BitConverter.ToUInt64(source, i); List<int> positions;
            if (!blocks.TryGetValue(key, out positions)) blocks[key] = positions = new List<int>();
            if (positions.Count < 8) positions.Add(i);
        }
        using (var ops = new MemoryStream()) {
            using (var w = new BinaryWriter(ops, Encoding.UTF8, true)) {
                int at = 0, literal = 0;
                while (at < target.Length) {
                    int bestAt = 0, best = 0; List<int> positions;
                    if (at <= target.Length - 16 && blocks.TryGetValue(BitConverter.ToUInt64(target, at), out positions)) {
                        foreach (int pos in positions) {
                            int length = 8;
                            while (pos + length < source.Length && at + length < target.Length && source[pos + length] == target[at + length]) length++;
                            if (length > best) { best = length; bestAt = pos; }
                        }
                    }
                    if (best >= 16) {
                        if (at > literal) { w.Write((byte)1); w.Write(at - literal); w.Write(target, literal, at - literal); }
                        w.Write((byte)0); w.Write(bestAt); w.Write(best); at += best; literal = at;
                    } else at++;
                }
                if (at > literal) { w.Write((byte)1); w.Write(at - literal); w.Write(target, literal, at - literal); }
            }
            using (var file = File.Create(path)) {
                using (var w = new BinaryWriter(file, Encoding.UTF8, true)) {
                    w.Write(Magic); w.Write(label); w.Write(source.Length); w.Write(Hash(source)); w.Write(target.Length); w.Write(Hash(target));
                }
                using (var z = new DeflateStream(file, CompressionLevel.Optimal)) { byte[] bytes = ops.ToArray(); z.Write(bytes, 0, bytes.Length); }
            }
        }
    }
    public static bool IsKipPath(string name) {
        string extension = Path.GetExtension(name);
        return extension.Equals(".kip", StringComparison.OrdinalIgnoreCase) || extension.Equals(".kip1", StringComparison.OrdinalIgnoreCase) || extension.Equals(".kips", StringComparison.OrdinalIgnoreCase);
    }
    public static List<string> FindMatchingDumps(string directory, Patch patch) {
        var matches = new List<string>();
        foreach (string file in Directory.GetFiles(directory).OrderBy(p => p, StringComparer.OrdinalIgnoreCase)) {
            if (!IsKipPath(file)) continue;
            try { Validate(ReadDump(file), patch); matches.Add(file); }
            catch (InvalidDataException) { }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
            catch (ArgumentException) { }
        }
        return matches;
    }
    public static List<string> SdFiles(string folder) {
        Check(Directory.Exists(folder), "Keep the SD-Files folder beside the patcher to create a complete release.");
        var files = new List<string>(); var pending = new Stack<string>(); pending.Push(Path.GetFullPath(folder));
        while (pending.Count > 0) {
            string directory = pending.Pop();
            Check((File.GetAttributes(directory) & FileAttributes.ReparsePoint) == 0, "SD-Files must not contain linked folders.");
            foreach (string file in Directory.GetFiles(directory)) {
                Check((File.GetAttributes(file) & FileAttributes.ReparsePoint) == 0, "SD-Files must not contain linked files.");
                Check(!IsKipPath(file), "SD-Files unexpectedly contains a KIP. Keep generated KIPs outside this folder.");
                files.Add(file);
            }
            foreach (string child in Directory.GetDirectories(directory)) pending.Push(child);
        }
        Check(files.Count > 0, "The SD-Files folder is empty."); return files;
    }
    public static void WriteOutput(string destination, byte[] kip, string sdFolder, bool zip) {
        string full = Path.GetFullPath(destination), folder = Path.GetDirectoryName(full);
        string temporary = Path.Combine(folder, ".usbcart-" + Guid.NewGuid().ToString("N") + ".tmp");
        try {
            if (zip) {
                string root = Path.GetFullPath(sdFolder).TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
                Check(!full.StartsWith(root, StringComparison.OrdinalIgnoreCase), "Save the generated ZIP outside the SD-Files folder.");
                var files = SdFiles(sdFolder);
                using (var dst = ZipFile.Open(temporary, ZipArchiveMode.Create)) {
                    foreach (string file in files) {
                        string name = file.Substring(root.Length).Replace('\\', '/');
                        var copy = dst.CreateEntry(name, CompressionLevel.Optimal);
                        using (var input = File.OpenRead(file)) using (var output = copy.Open()) input.CopyTo(output);
                    }
                    var fs = dst.CreateEntry(KipEntry, CompressionLevel.Optimal);
                    using (var output = fs.Open()) output.Write(kip, 0, kip.Length);
                }
            } else File.WriteAllBytes(temporary, kip);
            if (File.Exists(full)) File.Replace(temporary, full, null); else File.Move(temporary, full);
        } finally { if (File.Exists(temporary)) File.Delete(temporary); }
    }
}
}
