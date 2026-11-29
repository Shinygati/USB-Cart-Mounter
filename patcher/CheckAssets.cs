using System;
using System.IO;
using USBCartPatcher;

static class CheckAssets {
    static int Main(string[] args) {
        try {
            Core.Patch patch;
            using (var stream = File.OpenRead(args[0])) patch = Core.ReadPatch(stream);
            // Validate copy/literal ranges without a source dump or constructing any KIP.
            using (var reader = new BinaryReader(new MemoryStream(patch.Data))) {
                long outputSize = 0;
                while (reader.BaseStream.Position < reader.BaseStream.Length) {
                    byte operation = reader.ReadByte();
                    int offset = operation == 0 ? reader.ReadInt32() : 0;
                    int length = reader.ReadInt32();
                    if (length <= 0 || outputSize + length > patch.TargetSize) throw new InvalidDataException("Invalid delta operation size.");
                    if (operation == 0) {
                        if (offset < 0 || offset > patch.SourceSize - length) throw new InvalidDataException("Invalid delta copy range.");
                    } else if (operation == 1 && length <= reader.BaseStream.Length - reader.BaseStream.Position) reader.BaseStream.Position += length;
                    else throw new InvalidDataException("Invalid delta operation.");
                    outputSize += length;
                }
                if (outputSize != patch.TargetSize) throw new InvalidDataException("Delta output length mismatch.");
            }
            Console.WriteLine("PASS: bundled delta is structurally valid (" + patch.Label + ")");
            Console.WriteLine("PASS: SD-Files contains " + Core.SdFiles(args[1]).Count + " project files and no KIP");
            Console.WriteLine("No FS dump was read and no KIP was generated.");
            return 0;
        } catch (Exception ex) { Console.Error.WriteLine(ex.Message); return 1; }
    }
}
