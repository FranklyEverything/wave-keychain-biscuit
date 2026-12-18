"""Minimal WCH serial-ISP client (CH32V203 factory bootloader, USART1 @115200 8N1).
   python wchflash.py COM6 info
   python wchflash.py COM6 flash firmware.bin
   python wchflash.py COM6 run | boot      (reset the CH32 into user firmware / bootloader via the bridge)
"""
import sys, time, serial

class Isp:
    def __init__(self, port):
        s = serial.Serial(); s.port, s.baudrate, s.timeout = port, 115200, 0.05
        s.dtr = False; s.rts = False; s.write_timeout = 2
        s.open(); time.sleep(0.2); s.reset_input_buffer()
        self.s = s

    MAGIC = bytes([0xF5, 0xA7, 0x3C, 0x9E, 0x42, 0x4B, 0x43, 0x21])
    def mode(self, m):
        """Ask the bridge to reset the CH32: 'B' = bootloader, 'R' = run user firmware.
           Returns False if the bridge has no BOOT0/NRST control (old bridge build)."""
        self.s.reset_input_buffer()
        self.s.write(self.MAGIC + m.encode()); self.s.flush()
        t0 = time.time(); got = b""
        while time.time() - t0 < 1.0 and len(got) < 2: got += self.s.read(2)
        time.sleep(0.1); self.s.reset_input_buffer()
        return got[:2] == b"\x06" + m.encode()

    def xfer(self, cmd, payload=b"", timeout=3.0):
        body = bytes([cmd, len(payload) & 0xff, len(payload) >> 8]) + payload
        self.s.reset_input_buffer()
        self.s.write(b"\x57\xab" + body + bytes([sum(body) & 0xff]))
        buf, t0 = b"", time.time()
        while time.time() - t0 < timeout:
            buf += self.s.read(128)
            i = buf.find(b"\x55\xaa")
            if i < 0: continue
            buf = buf[i:]
            if len(buf) >= 6:
                n = buf[4] | (buf[5] << 8)
                if len(buf) >= 6 + n + 1:
                    frame = buf[2:6 + n]
                    if (sum(frame) & 0xff) != buf[6 + n]: raise IOError("bad checksum in reply")
                    if frame[0] != cmd: raise IOError("reply for wrong command %02x" % frame[0])
                    return frame[4:]          # data (first byte(s) usually status)
        raise IOError("no reply to command %02x (got %s)" % (cmd, buf.hex()))

    def identify(self):
        for attempt in range(6):          # the bootloader can take a moment to listen after a reset
            try:
                d = self.xfer(0xa1, b"\x00\x00" + b"MCU ISP & WCH.CN", timeout=0.6); break
            except IOError:
                if attempt == 5: raise
        self.chip_id, self.chip_type = d[0], d[1]
        return d

    def read_config(self):
        d = self.xfer(0xa7, b"\x1f\x00")
        self.cfg = d[2:14]; self.btver = d[14:18]; self.uid = d[18:26]
        return d

    def unlock_key(self):
        d = self.xfer(0xa3, bytes(0x1e))
        c = sum(self.uid) & 0xff
        key = [c] * 8; key[7] = (c + self.chip_id) & 0xff
        if d[0] != (sum(key) & 0xff): raise IOError("ISP key checksum mismatch (%02x)" % d[0])
        self.key = key

    def _chunks(self, cmd, data):
        for off in range(0, len(data), 56):
            chunk = bytes(b ^ self.key[i % 8] for i, b in enumerate(data[off:off + 56]))
            d = self.xfer(cmd, off.to_bytes(4, "little") + b"\x00" + chunk)
            if d[0] != 0: raise IOError("command %02x failed at offset 0x%x (status %s)" % (cmd, off, d.hex()))

    def flash(self, data):
        data = data + b"\xff" * (-len(data) % 1024)
        sectors = max(8, len(data) // 1024)
        d = self.xfer(0xa4, sectors.to_bytes(4, "little"), timeout=10)
        if d[0] != 0: raise IOError("erase failed")
        print("erased %d KB" % sectors)
        self._chunks(0xa5, data)
        d = self.xfer(0xa5, len(data).to_bytes(4, "little") + b"\x00")   # empty packet commits the last page
        if d[0] != 0: raise IOError("final program packet failed")
        print("programmed %d bytes" % len(data))
        self.unlock_key()
        self._chunks(0xa6, data)
        print("verified")

    def end(self, reset=True):
        try: self.xfer(0xa2, bytes([1 if reset else 0]), timeout=0.5)
        except IOError: pass

if __name__ == "__main__":
    isp = Isp(sys.argv[1])
    if sys.argv[2] in ("run", "boot"):
        print("bridge:", "ok" if isp.mode("R" if sys.argv[2] == "run" else "B") else "no mode control")
        sys.exit()
    isp.mode("B")
    isp.identify(); isp.read_config()
    print("chip id %02x type %02x  RDPR %02x (protected: %s)  bootloader %s  UID %s" % (
        isp.chip_id, isp.chip_type, isp.cfg[0], isp.cfg[0] != 0xa5, isp.btver.hex(), isp.uid.hex()))
    if sys.argv[2] == "flash":
        if isp.cfg[0] != 0xa5: sys.exit("chip is read-protected; unprotect first")
        isp.unlock_key()
        isp.flash(open(sys.argv[3], "rb").read())
        isp.end()
        print("done;", "started user firmware" if isp.mode("R") else "target reset (BOOT0 decides what runs)")
