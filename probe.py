"""Talk to the CH32V203 probe firmware through the XIAO bridge.
   python probe.py COM6 "R"            one command
   python probe.py COM6                interactive
"""
import sys, time, serial

def open_port(port):
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = port, 115200, 0.2
    s.dtr = False; s.rts = False; s.write_timeout = 2      # don't reset the XIAO when the port opens
    s.open()
    return s

def cmd(s, line, timeout=120):
    s.reset_input_buffer()
    s.write((line.strip() + "\n").encode())
    out, buf, t0 = [], b"", time.time()
    while time.time() - t0 < timeout:
        buf += s.read(256)
        while b"\n" in buf:
            l, buf = buf.split(b"\n", 1)
            l = l.decode(errors="replace").strip()
            out.append(l)
            if l in ("OK", "ERR"):
                return out
    out.append("(timeout)")
    return out

if __name__ == "__main__":
    s = open_port(sys.argv[1])
    if len(sys.argv) > 2:
        for c in sys.argv[2:]:
            print("\n".join(cmd(s, c)))
    else:
        while True:
            try: c = input("> ")
            except EOFError: break
            if c: print("\n".join(cmd(s, c)))
