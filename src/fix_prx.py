# C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/fix_prx.py
# Python3 / fix_prx.py / PS4 Orbis PRX / #GetSmackd Apex Legends
# Finalizes a GoldHEN/Orbis plugin PRX from create-fself OELF output by clearing section headers
# for ET_SCE_DYNLIB (0xFE18).

import struct
import sys


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: fix_prx.py <in.oelf> <out.prx>")
        return 2
    src, dst = sys.argv[1], sys.argv[2]
    with open(src, "rb") as fh:
        data = bytearray(fh.read())
    if bytes(data[:4]) != b"\x7fELF":
        print(f"{src}: not an ELF")
        return 1
    etype = struct.unpack_from("<H", data, 0x10)[0]
    if etype != 0xFE18:
        print(f"{src}: unexpected e_type 0x{etype:x} (want 0xfe18)")
        return 1

    struct.pack_into("<Q", data, 0x28, 0)  # e_shoff
    struct.pack_into("<H", data, 0x3A, 0)  # e_shentsize
    struct.pack_into("<H", data, 0x3C, 0)  # e_shnum
    struct.pack_into("<H", data, 0x3E, 0)  # e_shstrndx

    with open(dst, "wb") as fh:
        fh.write(data)
    print(f"[fix_prx] {dst} ({len(data)} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
