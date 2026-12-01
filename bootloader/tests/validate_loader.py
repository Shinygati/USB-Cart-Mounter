#!/usr/bin/env python3
"""Validate ARM loader section order and reconstruct its two-part LZ image.

Usage: python validate_loader.py loader.elf hekate.bin hekate_unc.bin
No Switch dump or third-party Python packages are required.
"""
import argparse
from pathlib import Path
import struct


def symbols(raw):
    if raw[:6] != b"\x7fELF\x01\x01":
        raise ValueError("Expected little-endian ELF32")
    offset = struct.unpack_from("<I", raw, 32)[0]
    width, count = struct.unpack_from("<HH", raw, 46)
    sections = [struct.unpack_from("<10I", raw, offset + i * width) for i in range(count)]
    result = {}
    for section in sections:
        if section[1] != 2:
            continue
        names = sections[section[6]]
        strings = raw[names[4]:names[4] + names[5]]
        for at in range(section[4], section[4] + section[5], section[9]):
            name, value, size, _, _, _ = struct.unpack_from("<IIIBBH", raw, at)
            end = strings.find(b"\0", name)
            result[strings[name:end].decode()] = (value, size)
    return result


def decompress(data):
    if not data:
        raise ValueError("Empty compressed part")
    marker, at, output = data[0], 1, bytearray()

    def integer():
        nonlocal at
        value = 0
        for _ in range(5):
            if at >= len(data):
                raise ValueError("Truncated LZ integer")
            byte = data[at]
            at += 1
            value = value * 128 + (byte & 127)
            if not byte & 128:
                return value
        raise ValueError("Oversized LZ integer")

    while at < len(data):
        byte = data[at]
        at += 1
        if byte != marker:
            output.append(byte)
        elif at >= len(data):
            raise ValueError("Truncated LZ marker")
        elif data[at] == 0:
            at += 1
            output.append(marker)
        else:
            length, distance = integer(), integer()
            if not distance or distance > len(output) or len(output) + length > 140288:
                raise ValueError("Invalid LZ history reference")
            for _ in range(length):
                output.append(output[-distance])
        if len(output) > 140288:
            raise ValueError("Payload exceeds IRAM image limit")
    return bytes(output)


def validate(elf, binary, expected):
    entries = symbols(elf)
    base = entries["_start"][0]
    first, first_size = entries["payload_00"]
    second, second_size = entries["payload_01"]
    if not (first_size > 0 and second_size > 0 and first + first_size <= second):
        raise ValueError("Compressed parts are reversed/overlapping: use upstream bin2c section attributes")
    if first < base or second + second_size > base + len(binary) - 6:
        raise ValueError("Compressed parts lie outside the loader binary")
    if not binary.endswith(b"ICTC49") or len(binary) > 126296 or len(binary) % 4:
        raise ValueError("Invalid payload footer, size or alignment")
    image = decompress(binary[first - base:first - base + first_size])
    image += decompress(binary[second - base:second - base + second_size])
    if image != expected:
        raise ValueError("Loader reconstructs different bytes than the linked hekate image")
    return len(image)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path)
    parser.add_argument("binary", type=Path)
    parser.add_argument("uncompressed", type=Path)
    args = parser.parse_args()
    size = validate(args.elf.read_bytes(), args.binary.read_bytes(), args.uncompressed.read_bytes())
    print(f"PASS: ordered compressed sections reconstruct all {size} hekate bytes exactly")
