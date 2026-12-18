"""Send command characters to the keychain firmware through the XIAO bridge and print any reply.
   python kc.py L      spinning logo        python kc.py W      wave
   python kc.py 0..9   brightness           python kc.py X      flip tilt left/right
   python kc.py A      accelerometer        python kc.py ?      status
"""
import sys, time, serial
s = serial.Serial(); s.port, s.baudrate, s.timeout = "COM6", 115200, 0.3
s.dtr = False; s.rts = False; s.write_timeout = 2
s.open(); time.sleep(0.2); s.reset_input_buffer()
for c in sys.argv[1:]:
    s.write((b"\x01" + c.encode()) if len(c) == 1 else (c.encode() + b"\n")); time.sleep(0.4)   # 1 char = command, longer = a fake log line
    r = s.read(600).decode(errors="replace").strip()
    if r: print(r)
