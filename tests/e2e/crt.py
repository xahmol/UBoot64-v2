"""A small 8 KB cartridge (.crt) for the E2E test: prints a text.

CRT format as in VICE's manual (section "The CRT cartridge image format"):
64-byte header, then one CHIP packet.
"""

import struct


def text_cartridge(text, cart_type=0):
    """A normal 8 KB cartridge that starts, prints text (upper case ASCII
    is PETSCII too) and then waits for ever."""
    code = bytes([
        0x78, 0xD8, 0xA2, 0xFF, 0x9A,  # sei, cld, ldx #$ff, txs
        0x8E, 0x16, 0xD0,              # stx $d016
        0x20, 0xA3, 0xFD,              # jsr $fda3 (CIAs)
        0x20, 0x50, 0xFD,              # jsr $fd50 (RAM)
        0x20, 0x15, 0xFD,              # jsr $fd15 (vectors)
        0x20, 0x5B, 0xFF,              # jsr $ff5b (screen)
        0x58, 0xA2, 0x00,              # cli, ldx #0
        0xBD, 0x40, 0x80,              # loop: lda $8040,x
        0xF0, 0xFE,                    # beq * (the end)
        0x20, 0xD2, 0xFF,              # jsr $ffd2
        0xE8, 0xD0, 0xF5,              # inx, bne loop
    ])
    rom = bytearray(b"\xff" * 0x2000)
    rom[0:9] = struct.pack("<HH", 0x8009, 0x8009) + b"\xc3\xc2\xcd80"
    rom[9:9 + len(code)] = code
    rom[0x40:0x41 + len(text)] = text + b"\0"
    header = b"C64 CARTRIDGE   " + struct.pack(">IHHBB6x32s", 0x40, 0x0100, cart_type, 0, 1, b"E2E TEST")
    chip = b"CHIP" + struct.pack(">IHHHH", 0x10 + len(rom), 0, 0, 0x8000, len(rom))
    return header + chip + bytes(rom)
