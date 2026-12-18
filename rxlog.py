"""Read (and optionally clear) the keychain's record of what it heard on its UART.  python rxlog.py [clear]"""
import sys, time, serial
s = serial.Serial(); s.port, s.baudrate, s.timeout = "COM6", 115200, 0.5
s.dtr = False; s.rts = False; s.write_timeout = 2
s.open(); time.sleep(0.2); s.reset_input_buffer()
if len(sys.argv) > 1: s.write(b"\x01Z"); print("cleared"); sys.exit()
s.write(b"\x01G"); d = b""; t = time.time()
while b"\nend" not in d and time.time() - t < 5: d += s.read(4000)
for line in d.decode(errors="replace").splitlines():
    k, _, v = line.partition(" ")
    if k in ("first", "last"): print("=====", k); print(bytes.fromhex(v).decode("latin1").encode("ascii", "backslashreplace").decode())
    else: print(line)
