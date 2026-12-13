#!/usr/bin/env python3
"""Switch an already built Windows executable between the GUI and console subsystems.

    python tools/set_pe_subsystem.py app.exe gui       # no console window at all
    python tools/set_pe_subsystem.py app.exe console   # console window (logs with ORBIS_LOG=1)

Only the Subsystem field of the PE optional header is rewritten, in place; make a copy first if you want to keep the original.
"""
import struct
import sys

SUBSYSTEMS = {"gui": 2, "console": 3}


def main() -> int:
    if len(sys.argv) != 3 or sys.argv[2] not in SUBSYSTEMS:
        print(__doc__)
        return 1
    path, mode = sys.argv[1], sys.argv[2]
    with open(path, "r+b") as handle:
        header = handle.read(0x40)
        if len(header) < 0x40 or header[:2] != b"MZ":
            print("not a PE file")
            return 1
        peOffset = struct.unpack_from("<I", header, 0x3C)[0]
        handle.seek(peOffset)
        if handle.read(4) != b"PE\0\0":
            print("not a PE file")
            return 1
        field = peOffset + 24 + 68  # same offset for PE32 and PE32+
        handle.seek(field)
        old = struct.unpack("<H", handle.read(2))[0]
        handle.seek(field)
        handle.write(struct.pack("<H", SUBSYSTEMS[mode]))
    print(f"{path}: subsystem {old} -> {SUBSYSTEMS[mode]} ({mode})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
