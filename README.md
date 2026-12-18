# Wave keychain × DIY Biscuit node

A cheap LED "wave" keychain (the kind with a little liquid sloshing around a 16×15 green LED matrix)
wired to a Seeed XIAO ESP32-C5 running the DIY Biscuit node firmware.

- On its own, the keychain shows a tilt-reactive liquid, like the firmware it shipped with.
- When the Biscuit app connects to the node over Bluetooth, the display switches to a spinning cookie logo.
- When the app disconnects, the liquid comes back.

| Liquid | Logo (early build) | Wired up |
|---|---|---|
| ![liquid](docs/liquid.jpg) | ![logo](docs/logo.jpg) | ![wired](docs/wired-up.jpg) |

This is an unofficial hobby project. It is not affiliated with or endorsed by the Biscuit project,
and it contains none of their firmware.

## Hardware

**Keychain board** (sold as a mini LED "wave" / hourglass keychain)

The exact board used here: https://s.click.aliexpress.com/e/_mMlftST (affiliate link).

| Part | Detail |
|---|---|
| MCU | WCH CH32V203C8T6 (RISC-V, LQFP-48) |
| Display | 240 green LEDs, 16 wide × 15 tall, charlieplexed across PB0–PB15 with no resistors |
| Accelerometer | SC7A20 (LIS3DH-compatible) at I2C address 0x18, SCL = PA4, SDA = PA3 |
| Power | LiPo with USB-C charging (the USB port carries no data) |

The LED at each position is one ordered (anode, cathode) pair of the 16 pins; the full map is in
[`photos/ledmap.json`](photos/ledmap.json) (`m[row][col] = [anode, cathode]`, row 0 at the top with the
USB-C port on the right). It was recovered by filming a probe firmware that lit the LEDs in groups
([`mapvideo.py`](mapvideo.py)).

**Wiring to the XIAO ESP32-C5**

| XIAO | Keychain (CH32V203) | Purpose |
|---|---|---|
| 3V3 | 3V3 pad | power |
| GND | G pad | ground |
| D6 (GPIO11, UART TX) | pin 31, PA10 (USART1 RX) | text from the XIAO to the keychain |
| D7 (GPIO12) | pin 30, PA9 (USART1 TX) | replies; only used while flashing or debugging |
| D0 (GPIO1) | pin 44, BOOT0 | selects the CH32's serial bootloader |
| D1 (GPIO0) | pin 7, NRST | resets the CH32 |

![pads](docs/wiring-pads.jpg)

The photo above is from the first attempt, when BOOT0 was tied to 3V3; it now goes to XIAO D0, and
pin 7 goes to D1 ([close-up](docs/pin7-nrst.png)). With those two wires the XIAO can put the CH32 into
its factory serial bootloader and back, so the keychain can be reflashed without a WCH-Link programmer.

## What is in here

| Path | What it is |
|---|---|
| [`ch32-fw/wave.c`](ch32-fw/wave.c) | The keychain firmware: liquid, logo, display scanning, sleep |
| [`ch32-fw/probe.c`](ch32-fw/probe.c) | Probe firmware used to find the LED pins and the accelerometer |
| [`gen_tables.py`](gen_tables.py) | Generates `ch32-fw/tables.h` (LED map and logo frames) |
| [`xiao-bridge/`](xiao-bridge) | XIAO firmware: USB-to-UART bridge that can also reset the CH32 into its bootloader |
| [`wchflash.py`](wchflash.py) | Flashes the CH32 through the bridge using WCH's serial bootloader protocol |
| [`kc.py`](kc.py), [`rxlog.py`](rxlog.py), [`probe.py`](probe.py) | Small helpers for talking to the firmware through the bridge |
| [`patch-biscuit.py`](patch-biscuit.py) | Makes a copy of your own Biscuit node firmware that reports app connect/disconnect on the UART pin |
| [`flash-xiao.ps1`](flash-xiao.ps1), [`restore-biscuit.ps1`](restore-biscuit.ps1) | Switch the XIAO between the bridge and Biscuit (Windows) |

## How the firmware works

**Liquid.** A small FLIP particle fluid simulation in fixed point: 108 particles in a 16×15 box with
solid walls, 75 steps a second, driven by the accelerometer. A cell is lit when it holds a particle.
One step takes about 10 ms on the CH32V203 at 48 MHz.

**Display.** A 1 kHz timer interrupt lights the LEDs one at a time, two anode pins per tick, for a full
frame every 8 ms. Because undriven charlieplex pins float, leftover charge on them leaks through
unrelated LEDs and shows as faint stray pixels. Before each anode's turn all 16 pins are driven low
together and then raised together to mid-supply with their weak pull-ups, where no LED can conduct;
that removed the stray pixels.

**Sleep.** The display goes dark after 10 seconds without movement and wakes when moved.

**Logo.** A 12×11 cookie, 24 pre-rendered frames of it turning like a coin ([frames](docs/logo-frames.png)).

**Commands.** A `0x01` byte followed by one character on the UART: `L` logo, `W` liquid, `0`–`9`
brightness, `X` flip tilt left/right, `A` accelerometer reading, `?` status, `D` dump the picture as text.

## Getting the connect signal out of Biscuit

The Biscuit node firmware (v1.7.2 at the time) is closed, and nothing on the XIAO's pins changes when
the app connects: its connect/disconnect log lines go to a debug logger on USB only. The one thing
that does reach the UART pin is a Bluetooth-stack error line on every disconnect.

`patch-biscuit.py` works on **your own backup** of the firmware. In the Bluetooth connect and disconnect
handlers it replaces the call to that debug logger with a call to the chip's ROM `printf` and a fixed
text, then recomputes the image checksum and hash. About 50 bytes change. The keychain watches the UART
for those two texts.

Limits you should know about:

- It only fits the exact build it was written for and stops if the bytes it expects are not there.
- Any firmware update (from the app or the web flasher) replaces the application and removes the change.
- The proper fix is a small firmware feature: a GPIO that is high while an app is connected, or a
  status line on the UART pin. If that is ever added, the patch is unnecessary.

## Building and flashing

You need Python 3 with `pyserial` and `esptool`, a RISC-V GCC (the `riscv32-esp-elf` toolchain that
PlatformIO installs for the ESP32-C5 works), [ch32fun](https://github.com/cnlohr/ch32fun) cloned into
`tools/ch32fun`, and PlatformIO with ESP32-C5 Arduino support (pioarduino) for the bridge. The scripts
expect those under `tools/`; adjust the paths in `ch32-fw/build.sh` and `flash-xiao.ps1` to your setup.
The serial port is `COM6` in the scripts.

1. Back up the XIAO first if it already runs Biscuit:
   `python -m esptool --chip esp32c5 --port COM6 read-flash 0 0x800000 backups/xiao-biscuit-node.bin`
   (and update the file name in `patch-biscuit.py` and `restore-biscuit.ps1`).
2. Flash the bridge to the XIAO: `.\flash-xiao.ps1`
3. Build and flash the keychain: `cd ch32-fw; ./build.sh wave -DFW_FAST; cd ..; python wchflash.py COM6 flash ch32-fw/build/wave.bin`
4. Try it: `python kc.py ?`, `python kc.py L`, `python kc.py W`
5. Make the patched Biscuit application and put Biscuit back: `python patch-biscuit.py` then `.\restore-biscuit.ps1`

Flashing the CH32 erases the firmware the keychain shipped with, and the bootloader offers no way to
read it out first.

Two things that cost time:

- After flashing an ESP32-C5 over its native USB, a normal reset can leave it sitting in download mode.
  The scripts finish with a watchdog reset for that reason.
- GCC 8 silently ignores `__attribute__((interrupt))` on RISC-V; build the CH32 firmware with a recent GCC.
