#!/usr/bin/env python3
"""Build a raw SL-C3100 NAND image from the extracted Sharp 1.02 card updater."""

import argparse
import os
from pathlib import Path
import struct
import sys
import tempfile
import zlib


PAGE_DATA = 2048
PAGE_SPARE = 64
PAGES_PER_BLOCK = 64
BLOCK_BYTES = PAGE_DATA * PAGES_PER_BLOCK
TOTAL_BLOCKS = 1024
LOGICAL_BYTES = 0x680000
BOOT_BYTES = 0x700000
HOME_OFFSET = 0x2700000
KERNEL_OFFSET = 0xE0000
KERNEL_CAPACITY = 0x13C000
ROOT_CAPACITY = HOME_OFFSET - BOOT_BYTES
VERSION = b"1.02"
ERASED_STEP = b"\xff" * 256
# The Sharp driver scatters two ECC triples across each 16-byte spare quarter.
ECC_OFFSETS = (5, 1, 2, 3, 6, 7)
ERASED_RAW_BLOCK = b"\xff" * ((PAGE_DATA + PAGE_SPARE) * PAGES_PER_BLOCK)
ROW_PARITY = tuple(sum(1 << (2 * bit + ((position >> bit) & 1))
                       for bit in range(8)) for position in range(256))
BYTE_PARITY = tuple(byte.bit_count() & 1 for byte in range(256))
COLUMN_PARITY = tuple(sum(((columns & mask).bit_count() & 1) << bit
                          for bit, mask in enumerate((0x55, 0xAA, 0x33, 0xCC, 0x0F, 0xF0)))
                      for columns in range(256))


def read_bounded(path, maximum):
    with path.open("rb") as source:
        data = source.read(maximum + 1)
    if len(data) > maximum:
        raise ValueError(f"{path.name} is bigger than its NAND area")
    return data


def checksum(data):
    return sum(data) & 0xffff


def valid_version_record(record, payload):
    return (record[:14] == b"SHARP!" + VERSION + b"\0" * 4 and
            int.from_bytes(record[14:16], "little") == checksum(payload))


def validate_kernel(kernel):
    if len(kernel) != KERNEL_CAPACITY or not valid_version_record(kernel[-16:], kernel[:-16]):
        raise ValueError("invalid zImage.bin version, size or checksum")
    magic, start, end = struct.unpack_from("<III", kernel, 0x24)
    length = end - start
    if magic != 0x016F2818 or not 48 < length <= len(kernel) - 16:
        raise ValueError("invalid ARM zImage header")
    gzip_offset = kernel.find(b"\x1f\x8b\x08", 48, length)
    if gzip_offset < 0:
        raise ValueError("missing compressed SL-C3100 kernel")
    decoder = zlib.decompressobj(16 + zlib.MAX_WBITS)
    decoded = decoder.decompress(kernel[gzip_offset:length], 8 * 1024 * 1024)
    if not decoder.eof or b"SHARP Borzoi\0" not in decoded:
        raise ValueError("zImage.bin does not contain a complete SL-C3100 kernel")


def validate_root(initrd):
    root = initrd[16:]
    if (not 12 <= len(root) <= ROOT_CAPACITY or len(root) % PAGE_DATA or
            not valid_version_record(initrd[:16], root)):
        raise ValueError("invalid initrd.bin version, size or checksum")
    magic, _, length, crc = struct.unpack_from("<HHII", root)
    if magic != 0x1985 or not 12 <= length <= len(root) or crc != jffs2_crc(root[:8]):
        raise ValueError("initrd.bin does not start with a JFFS2 node")
    return root


def jffs2_crc(data):
    return zlib.crc32(data, 0xffffffff) ^ 0xffffffff


def validate_master(master, kernel_record, root_record):
    if (len(master) != 0x4000 or master[:16] != b"SHARP MASTER VER" or
            master[0x16:0x1a] != VERSION or
            struct.unpack_from("<H", master, 0xffe)[0] != checksum(master[:0xffe]) or
            master[0x80:0x90] != kernel_record or master[0x90:0xa0] != root_record):
        raise ValueError("mversion.bin does not match the 1.02 kernel and root")


def boot_area(kernel, master):
    boot = bytearray(b"\xff" * LOGICAL_BYTES)
    table = b"".join(struct.pack("<II4sI", start, end, tag, 0) for start, end, tag in (
        (0, BOOT_BYTES, b"BOOT"),
        (BOOT_BYTES, HOME_OFFSET, b"FSRO"),
        (HOME_OFFSET, TOTAL_BLOCKS * BLOCK_BYTES, b"FSRW"),
    ))
    for address in (0x60000, 0x64000):
        boot[address:address + len(table)] = table
    params = bytearray(0x80)
    params[:16] = b"SHARP SL-series "
    struct.pack_into("<II", params, 0x10, 2, 0x80000)
    params[0x30:0x39] = b"SL-C3100\0"
    boot[0x68000:0x68000 + len(params)] = params
    boot[0x70000:0x70000 + len(master)] = master
    boot[KERNEL_OFFSET:KERNEL_OFFSET + len(kernel)] = kernel
    return boot


def ecc(data):
    if data == ERASED_STEP:
        return b"\xff\xff\xff"
    lines = columns = 0
    for value, row in zip(data, ROW_PARITY):
        columns ^= value
        if BYTE_PARITY[value]:
            lines ^= row
    return bytes(((lines >> 8) ^ 255, (lines & 255) ^ 255, (COLUMN_PARITY[columns] << 2) ^ 255))


def write_block(stream, data, logical=None):
    raw = bytearray(len(ERASED_RAW_BLOCK))
    for page in range(PAGES_PER_BLOCK):
        data_offset = page * PAGE_DATA
        main = data[data_offset:data_offset + PAGE_DATA]
        raw_offset = page * (PAGE_DATA + PAGE_SPARE)
        raw[raw_offset:raw_offset + PAGE_DATA] = main
        spare = bytearray(b"\xff" * PAGE_SPARE)
        for quarter in range(4):
            row = quarter * 512
            codes = ecc(main[row:row + 256]) + ecc(main[row + 256:row + 512])
            for offset, value in zip(ECC_OFFSETS, codes):
                spare[quarter * 16 + offset] = value
        if page == 0 and logical is not None:
            tag = 0x1000 | (logical << 1)
            spare[8:14] = struct.pack("<H", tag | (tag.bit_count() & 1)) * 3
        raw[raw_offset + PAGE_DATA:raw_offset + PAGE_DATA + PAGE_SPARE] = spare
    stream.write(raw)


def write_image(stream, boot, root):
    logical_blocks = LOGICAL_BYTES // BLOCK_BYTES
    boot_blocks = BOOT_BYTES // BLOCK_BYTES
    for logical in range(logical_blocks):
        start = logical * BLOCK_BYTES
        write_block(stream, boot[start:start + BLOCK_BYTES], logical)
    for _ in range(boot_blocks - logical_blocks):
        stream.write(ERASED_RAW_BLOCK)
    for start in range(0, len(root), BLOCK_BYTES):
        write_block(stream, root[start:start + BLOCK_BYTES].ljust(BLOCK_BYTES, b"\xff"))
    root_blocks = (len(root) + BLOCK_BYTES - 1) // BLOCK_BYTES
    for _ in range(TOTAL_BLOCKS - boot_blocks - root_blocks):
        stream.write(ERASED_RAW_BLOCK)


def create_image(updater, output):
    kernel = read_bounded(updater / "zImage.bin", KERNEL_CAPACITY)
    initrd = read_bounded(updater / "initrd.bin", ROOT_CAPACITY + 16)
    master = read_bounded(updater / "mversion.bin", 0x4000)
    validate_kernel(kernel)
    root = validate_root(initrd)
    validate_master(master, kernel[-16:], initrd[:16])
    boot = boot_area(kernel, master)

    with tempfile.TemporaryDirectory(prefix=".frond-zaurus-nand-", dir=output.parent) as scratch:
        image = Path(scratch) / "nand.bin"
        fd = os.open(image, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, "wb") as stream:
            write_image(stream, boot, root)
            stream.flush()
            os.fsync(stream.fileno())
        os.link(image, output)


def main():
    parser = argparse.ArgumentParser(
        description=__doc__,
        epilog="Extract the updater as an archive first. Use its matching hdimage1.tgz for the "
               "Microdrive and start the new NAND with a factory boot to initialise /home.",
    )
    parser.add_argument("--updater-dir", type=Path, required=True,
                        help="directory containing zImage.bin, initrd.bin and mversion.bin")
    parser.add_argument("--output", type=Path, required=True, help="new raw NAND image with spare bytes")
    args = parser.parse_args()
    try:
        create_image(args.updater_dir, args.output)
    except (OSError, ValueError, zlib.error) as error:
        print(f"Could not create Zaurus NAND image: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
