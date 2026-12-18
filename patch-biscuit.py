"""Make a copy of the Biscuit node application (v1.7.2, from the backup) that announces phone connect /
disconnect on the XIAO's UART pin, where the keychain listens.

In the firmware's Bluetooth connect and disconnect handlers, the call that writes a debug line to its
(USB-only, normally silent) logger is replaced by a call to the chip's ROM printf with a fixed text.
Nothing else changes. 28 and 18 bytes are rewritten; the image checksum and SHA-256 are recomputed.

    python patch-biscuit.py        ->  backups/biscuit-app0-patched.bin   (flash at 0x10000)
"""
import struct, hashlib
SRC, DST, APP = "backups/xiao-biscuit-node-2026-12-18.bin", "backups/biscuit-app0-patched.bin", 0x10000
ROM_PRINTF = 0x40000024
img = bytearray(open(SRC, "rb").read()[APP:0x400000])

# ---- parse the image, check we understand its checksum and hash before touching anything
nseg = img[1]; o = 24; segs = []; ck = 0xEF
for _ in range(nseg):
    addr, ln = struct.unpack_from("<II", img, o); segs.append((addr, ln, o + 8)); o += 8 + ln
def checksum():
    c = 0xEF
    for _, ln, fo in segs:
        for b in img[fo:fo + ln]: c ^= b
    return c
end = (o + 16) & ~15                      # checksum is the last byte of the 16-byte padded block
assert img[end - 1] == checksum(), "checksum layout not understood"
assert img[23] == 1 and hashlib.sha256(img[:end]).digest() == bytes(img[end:end + 32]), "hash layout not understood"

def off(vaddr):
    for a, ln, fo in segs:
        if a <= vaddr < a + ln: return fo + vaddr - a
    raise ValueError(hex(vaddr))
def vaddr_of(text):
    i = img.find(text); assert i >= 0
    for a, ln, fo in segs:
        if fo <= i < fo + ln: return a + i - fo
def lui(rd, hi): return struct.pack("<I", (hi & 0xfffff) << 12 | rd << 7 | 0x37)
def addi(rd, rs, lo): return struct.pack("<I", (lo & 0xfff) << 20 | rs << 15 | rd << 7 | 0x13)
def split(v):
    lo = ((v & 0xfff) ^ 0x800) - 0x800
    return ((v - lo) >> 12) & 0xfffff, lo
def call_rom(pc):                          # auipc ra, hi ; jalr ra, lo(ra)
    hi, lo = split((ROM_PRINTF - pc) & 0xffffffff)
    return struct.pack("<II", hi << 12 | 1 << 7 | 0x17, (lo & 0xfff) << 20 | 1 << 15 | 1 << 7 | 0x67)
NOP, CNOP, A0 = addi(0, 0, 0), b"\x01\x00", 10

def patch(site, expect_first, keep_at, keep, length, text):
    """site: address of the 'lui a1' that loads the debug format string; keep: the instruction after it,
    which later code depends on and stays where it is."""
    assert img[off(site):off(site) + 4] == expect_first and img[off(keep_at):off(keep_at) + 4] == keep, "not the expected firmware build"
    hi, lo = split(vaddr_of(text))
    new = lui(A0, hi) + keep + addi(A0, A0, lo) + call_rom(site + 12)
    while len(new) + 4 <= length: new += NOP
    if len(new) < length: new += CNOP
    assert len(new) == length
    img[off(site):off(site) + length] = new

patch(0x420038e2, bytes.fromhex("b7151a42"), 0x420038e6, bytes.fromhex("378c8340"), 28, b"[SingleChipNode] app connected - discovery paused\0")
patch(0x42003c9c, bytes.fromhex("b7151a42"), 0x42003ca0, bytes.fromhex("b78b8340"), 26, b"[SingleChipNode] app disconnected - discovery resumed\0")

img[end - 1] = checksum()
img[end:end + 32] = hashlib.sha256(img[:end]).digest()
open(DST, "wb").write(img[:end + 32])
print("wrote", DST, end + 32, "bytes")
