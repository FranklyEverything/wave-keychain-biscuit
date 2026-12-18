"""Log the XIAO's USB serial output with timestamps.  python usblog.py <seconds> <outfile>"""
import sys, time, serial
dur, out = float(sys.argv[1]), sys.argv[2]
t0 = time.time(); buf = b""
with open(out, "w", encoding="utf-8") as f:
    while time.time() - t0 < dur:
        try:
            s = serial.Serial(); s.port, s.baudrate, s.timeout = "COM6", 115200, 0.2; s.open()
            while time.time() - t0 < dur:
                buf += s.read(2000)
                while b"\n" in buf:
                    line, buf = buf.split(b"\n", 1)
                    f.write("%7.1f  %s\n" % (time.time() - t0, line.decode(errors="replace").rstrip())); f.flush()
        except Exception:
            time.sleep(0.3)
