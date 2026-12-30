# The fast link: an FT232H breakout in synchronous FIFO mode

How the link to the PC is wired, set up, tested and timed. It is in the design beside the serial line (`FT_LINK`; `make bit FT_LINK=0` builds without) and has carried every live
frame since 2026-12-29. Every command of `sw/host/hostlink.py` takes `--link ft245`.

| | Measured on the board |
|---|---|
| PC to the SDRAM, the board idle | 12.7 MB/s in blocks (`hostlink.py memtest`), 14.7 for a frame (`hist/2026-12-30-sending-thread.md`) |
| PC to the SDRAM while the board draws | about 9 MB/s: the PC is last at the memory |
| SDRAM to PC | 6.4 MB/s |
| the bus alone (`make loop-prog`) | 14.8 MB/s to the FPGA, 9.8 each way at once |
| for comparison, the serial line at 3 Mbaud | 0.3 MB/s |

The FPGA takes a byte in one clock of four (`READ_CLOCKS`), which is what limits it: faster, this breakout loses bytes or drops off the USB. That and the clock's
wire are the story of `hist/2026-12-28-ft245-link-on-the-board.md`. The plan that this page was is in `hist/2026-12-21-plan-ft232h-link.md`,
with steps 3 and 5, which are not needed any more: the numbers of the steps here are the same.

Sources: the FT232H datasheet (DS_FT232H v2.0), FTDI's AN_130, Adafruit's guide and Eagle schematic, and this repository's
`boards/ulx3s/ulx3s_v20.lpf`, `docs/board/ulx3s-manual.md` and `docs/board/ECP5U85-pinout.csv`.

## The breakout

Adafruit product 2264. Two revisions; both work.

| | USB-C revision | micro-USB revision |
|---|---|---|
| header 1 | 3V, 5V, GND, D0 to D7 | 5V, GND, D0 to D7 |
| header 2 | C0 to C9, GND | C0 to C9 |
| switch "I2C MODE" | yes | no |
| pull-ups | 12 k from D0 and from D1 to 3.3 V, always connected | none |

Pins are 3.3 V outputs, 5 V tolerant inputs. The ULX3S header pins are 3.3 V and **not**
5 V tolerant.

### The switch

The switch "I2C MODE" joins D1 to D2 (for I2C, where one wire is both data in and out).
**Set it to OFF.** In the ON position two bits of the data bus are shorted together and
every byte with bits 1 and 2 different arrives wrong.

The two 12 k pull-ups on D0 and D1 do no harm here.

### Pins to leave alone

- **C7**: has a divider from 5 V on the breakout, which puts about 3.5 V on the pin (my
  calculation from the schematic). It is the chip's "power save" input. Do not wire it to
  the FPGA.
- **C8, C9**: the red and green LEDs. Not part of the FIFO.
- **5V and 3V**: do not connect either to the ULX3S. Each board has its own USB power;
  only the grounds are joined.

### The EEPROM

The breakout has a configuration EEPROM (93LC56B) and it is shipped blank. Blank means the
chip starts as a UART. Synchronous FIFO needs both: "245 FIFO" written into the EEPROM
once, and the mode switched on by the PC's program each time it opens the device.

## Wiring

All on header J1 of the ULX3S, on pins nothing else on the board uses (GP/GN 0 to 7; 11 to
13 are shared with the ESP32). The clock goes to GP0, which is a primary clock input of
the FPGA.

On J1, GNn is pin 5 + 2n and GPn is pin 6 + 2n for n = 0 to 6; GN7 is pin 23 and GP7 pin
24. Pins 3, 4, 21, 22, 37, 38 are ground. Pin numbers are from the board's KiCad file; I
have not checked which corner is pin 1 on the board itself, so go by the silkscreen labels
(GP0, GN0, ...) and use the numbers as a cross-check.

| breakout | signal | direction | ULX3S | J1 pin | FPGA ball |
|---|---|---|---|---|---|
| C5 | CLKOUT, 60 MHz | to FPGA | GP0 | 6 | B11 |
| D0 | data 0 | both | GP1 | 8 | A10 |
| D1 | data 1 | both | GN1 | 7 | A11 |
| D2 | data 2 | both | GP2 | 10 | A9 |
| D3 | data 3 | both | GN2 | 9 | B10 |
| D4 | data 4 | both | GP3 | 12 | B9 |
| D5 | data 5 | both | GN3 | 11 | C10 |
| D6 | data 6 | both | GP4 | 14 | A7 |
| D7 | data 7 | both | GN4 | 13 | A8 |
| C0 | RXF#: low when a byte from the PC is waiting | to FPGA | GP5 | 16 | C8 |
| C1 | TXE#: low when there is room for a byte to the PC | to FPGA | GN5 | 15 | B8 |
| C2 | RD#: FPGA takes a byte | from FPGA | GP6 | 18 | C6 |
| C3 | WR#: FPGA gives a byte | from FPGA | GN6 | 17 | C7 |
| C6 | OE#: FT232H drives the data pins | from FPGA | GP7 | 24 | A6 |
| C4 | SIWU#: held high | from FPGA | GN7 | 23 | B6 |
| GND | ground | | GND | 3 or 4 | |
| GND (second pin, USB-C revision) | ground | | GND | 21 or 22 | |

GN0 (pin 5), beside the clock, stays empty.

Rules for the wires:

- **CLKOUT's wire on its own way**, a few centimetres from the data wires, with a ground wire twisted round it. Beside them it picks up
  their edges, and the FPGA counts clocks that were none (up to 73 bytes too many a MB).
- Short: 10 cm or less. At 60 MHz the margins are a few
  nanoseconds (see "Timing"). The same length matters less.
- Several ground wires, to J1 pins 3, 4, 21 and 22, all from the breakout's ground pins or pin.
- Better still, not done: 100 nF and 10 uF between the breakout's 3V and GND.
- Wire with both boards unplugged. Then plug in the ULX3S first, the breakout second.
- Until the FPGA holds a design that knows these pins, they are inputs with weak pull-ups
  (the constraint file's default), which is safe: RD#, WR# and OE# are then high, which
  is "idle".

## Software to install

pyftdi is in the project's environment (`pyproject.toml`), so `make bootstrap` installs it. Access without root needs a rule, in
`/etc/udev/rules.d/81-ft232h.rules`:

```text
SUBSYSTEM=="usb", ATTR{idVendor}=="0403", ATTR{idProduct}=="6014", MODE="0660", GROUP="plugdev"
```

then `sudo udevadm control --reload && sudo udevadm trigger`, and plug the breakout in
again.

**The serial port's name.** With a blank EEPROM the breakout shows up as a serial port
too. If it is plugged in before the ULX3S, it becomes `/dev/ttyUSB0` and the ULX3S
`/dev/ttyUSB1`, and `hostlink.py` talks to the wrong one. Either keep the plug order
(ULX3S first) or pass `--port /dev/serial/by-id/...` for the ULX3S. `openFPGALoader -b
ulx3s` finds the board by its own chip (0403:6015) and is not affected.

## Step 1: the breakout alone

Nothing wired. Switch OFF.

```sh
lsusb | grep 0403:6014            # the FT232H is there
```

## Step 2: write the EEPROM (once; done 2026-12-21, data pins changed 2026-12-28)

This changes the breakout until the EEPROM is erased: it no longer starts as a UART.
Whether Adafruit's Blinka/MPSSE use still works afterwards I have not checked.

```sh
python sw/host/ft232h_eeprom.py            # shows the image and its meaning, writes nothing
python sw/host/ft232h_eeprom.py --write    # writes it and reads it back
```

What happened here on a blank breakout:

- Read before: 256 bytes of `ff`. pyftdi's own tool, `ftconf.py`, stops there with
  "Invalid CRC or EEPROM content", with or without `-M 93c56`, so it cannot be used for the
  first write. The script makes the whole image itself: zeros, pyftdi's defaults (vendor
  0403, product 6014, 150 mA), port A's type "FIFO", driver "D2XX", 8 mA drive without slow
  slew or Schmitt inputs (the data pins at 4 mA with slow slew since 2026-12-28: byte 0x0c is 04), the EEPROM's type 0x56, and bit 7 of the USB attributes byte
  (pyftdi leaves those two at zero).
- First 16 bytes written: `01 00 03 04 14 60 00 09 80 4b 08 00 01 01 a0 12`.
- The script ends with a traceback, "Entity not found": that is the USB reset it asks for
  at the end, after the read-back. Harmless.
- After it the device is `Adafruit FT232H-FIFO`, serial `PVR00001`, URL
  `ftdi://ftdi:232h:PVR00001/1`, and `ftconf.py ftdi://ftdi:232h/1 -v` shows
  `channel_a_type: 1`. No unplugging was needed.
- Linux still makes a serial port for it (`/dev/ttyUSB1` here, the ULX3S kept
  `/dev/ttyUSB0`); pyftdi takes the device from the kernel's driver when it opens it.

Not tried: `ftdi_eeprom` with `cha_type=FIFO`, and FT_PROG on Windows (Scan and Parse, the
FT232H's "Hardware" entry, "245 FIFO", Program).

To undo: `ftconf.py ftdi://ftdi:232h/1 -E -u` (erases everything; not tried).

## Step 4: loopback through the FPGA

For a new breakout or new wires. It loads a design of its own into the FPGA's SRAM.

```sh
make loop-prog                              # the test design into the FPGA (SRAM only)
python sw/host/ft245_test.py --only clock   # does the FPGA see 60 MHz?
python sw/host/ft245_test.py                # everything, 100 MB in the main run
python sw/host/ft245_test.py --mb 1000      # the pass mark: a gigabyte
```

The test design (`boards/ulx3s/top_ft245_loop.sv`, `rtl/host/ft245_loop.sv`) sends every
byte back. Over the existing UART the program reads what it counted: the FT232H clock's
frequency, bytes taken, bytes given, and a CRC-32 of the bytes that arrived. LED 0 blinks
about once a second while the clock runs, the others count megabytes.

The program runs, in this order, and stops at the first that fails: the clock; 1 to 5,000
bytes at a time; the main run, every byte compared; the PC reading slowly (TXE# waits);
the PC writing slowly (RXF# waits); PC to FPGA only, which is the rate a frame would
get; and eight patterns that change most data lines at once, over and over. If the FT232H hangs, the program says so and resets it over the USB. When bytes are wrong it says where, which bits, and by the CRC whether they were
wrong on the way there or on the way back.

Pass: no wrong byte in 1 GB, and a rate above 6 MB/s. If bytes are wrong:

- on the way there, too many or too few: CLKOUT's wire (see "Wiring"). To see how much margin it has, build once with
  `HYSTERESIS=OFF` on `ft_clk` in the `.lpf`: a good wire has no errors even then;
- on the way there, the right number but wrong: the inputs. Try another delay, `make -B loop-prog FT_DELAY=64` (0 to
  127; 0 to 96 are right and 127 is not, so the delay cell is in the path);
- the FT232H hangs: read more slowly, `make -B loop-prog FT_READ_CLOCKS=8`;
- on the way back: the outputs. Shorter wires, then the PLL (see "Timing");
- the clock test off 60 MHz: ringing on the clock's wire. Shorter, and the second ground.

The settings on the PC are AN_130's and are in `sw/host/ft232h.py`. pyftdi, Python over libusb, moves about 43 MB/s to the FT232H when the FPGA takes every byte at once:
it is not what limits the link.

## How the bus works

From the datasheet, section 4.4. Everything changes on the rising edge of CLKOUT.

Reading (PC to FPGA):

1. The FT232H drives RXF# low: a byte is waiting.
2. The FPGA drives OE# low. The FT232H now drives the data pins; the first byte is there.
3. At least one clock later the FPGA drives RD# low. Each clock with RD# low and RXF# low
   is one byte taken; the next byte follows on the next clock.
4. RXF# goes high when there is no more. Data after that is not valid.
5. RD# high, then OE# high, and one clock before the FPGA drives the data pins itself.

Writing (FPGA to PC):

1. TXE# low: there is room.
2. The FPGA puts a byte on the data pins and drives WR# low. Each clock with WR# low and
   TXE# low is one byte given.
3. TXE# high: stop. The byte on the pins at that clock was not taken and must be given
   again.

What the gateware does with that: `rtl/host/ft245_bus.sv`. Reads can go at a byte a clock; on this breakout they go at a byte in **four**,
15 MB/s (`READ_CLOCKS`). At a byte a clock the FT232H drops off the USB when most of its data outputs change at once while it sends to the PC.
Writes go at a byte in **two** clocks, 30 MB/s: with registers at the pins the FPGA learns
that a byte was refused only when the next one is on the pins already, and if TXE# is low
again by then the second overtakes the first. The direction that needs the speed is the
other one.

One direction at a time. The FT232H's buffers are small (AN_130: two of 512 bytes a
direction in this mode), so the FPGA's side decides the rate.

## Timing

Datasheet table 4.1, against a clock period of 16.67 ns:

| | | min | max |
|---|---|---|---|
| CLKOUT to RXF#, TXE#, read data | t4, t5, t11 | 0 | 9 ns |
| OE# to read data | t6 | 0 | 9 ns |
| RD#, WR#, OE#, write data: set-up before CLKOUT | t7, t9, t12, t14 | 7.5 ns | |
| the same: hold after CLKOUT | t8, t10, t13, t15 | 0 | |

What that leaves the FPGA (my arithmetic, not measured):

- Out of the FPGA: 16.67 - 7.5 = 9.17 ns from CLKOUT to the FT232H having our signal. The
  ECP5 needs at most 6.8 ns of it from its clock pin to its output pin (family datasheet,
  table 3.22, speed grade 6, register in the pin cell, no PLL). The clock's wire here and
  the signal's wire there add: about 0.6 ns each for 10 cm (estimate). **1.2 ns are
  left**, and two things come out of them that the datasheet gives no number for: our
  outputs are 4 mA with slow edges at 3.3 V where its figure is for a fast 12 mA at 2.5 V, and it is for no load. (Planned as
  8 mA and fast; on the board that lost bytes and this does not. So this margin is measured, not calculated.)
  It fits, without much to spare. That is the worst case of both chips at once.
- Into the FPGA, set-up: 16.67 - 9 - 1.46 = 6.2 ns to spare with Lattice's own delay; ours may be
  longer, by less than 3.2 ns. Wire length mostly cancels.
- Into the FPGA, **hold**: this had been missed. The FT232H promises only that its outputs
  do not change before CLKOUT (0 ns). The ECP5 wants them held for 3.3 ns after it, since
  its clock takes that long to reach the registers. Without a delay in the data's way the
  FPGA could read the next byte. The pin cells have one, planned at its most and now at 32 steps, which the board chose (0 to 96 work; the bench's
  `ft_wires.sv` still has the planned delay, so it says nothing about the hold at 32; 127 steps of
  about 25 ps). With Lattice's own setting the datasheet gives a hold of 0, and that
  setting cannot be more than 127.
- Launching on the **falling** edge, an earlier version of this page's way out, does not
  work: the FT232H allows its inputs to change only from 0 to 9.17 ns after CLKOUT, and
  half a period plus 6.8 ns is outside that. In simulation the model stops it. If the
  outputs do not fit, the way out is a PLL (clock to output 4.1 ns instead of 6.8).

What place and route settles, and what it does not. nextpnr does not time a pin against
the chip outside. But with the registers in the pin cells there is nothing left for it to
decide, so the datasheet's times hold for every seed and for every design with the link in
it. `make loop` therefore reads the finished configuration (`scripts/ft245_pins.py`) and
fails unless all 13 pins have their registers in the pin cells, the outputs their drive
and slew rate, and the inputs their delay. Found on the way: nextpnr accepts the
datasheet's `SCLK_ZEROHOLD` mode for the delay and sets it to 0; the number has to be
given. The one register that cannot go into a pin cell is the data pins' output enable (up
to 4.9 ns to the pins in four seeds); it has a spare clock on both sides.

## The gateware

| file | what |
|---|---|
| `rtl/common/fifo_async.sv` | a FIFO between two clocks (Gray-coded pointers), 2,048 bytes in one block RAM. Proved for all time, for any two clocks: `formal/fifo_async.sby` |
| `rtl/host/ft245_bus.sv` | the pins' state machine on the FT232H's clock, with the registers for the pin cells. Proved against an FT232H that does anything: `formal/ft245_bus.sby` |
| `rtl/host/ft245_sync.sv` | the two together: bytes in and out on the system clock, with valid and ready |
| `rtl/host/host_ft245.sv` | that and a `host_bridge`: the same byte commands as over the serial line. When the bridge is busy the FIFO fills, RD# stays high, and the PC's write waits, so nothing is lost |
| `rtl/host/host_arbiter.sv` | two links, one register bus |
| `rtl/host/sys_regs.sv` | `LINKS`, `FT_TAKEN`, `FT_GIVEN`: whether the link is there, bytes in and out |
| `boards/ulx3s/ft245_pads.sv`, `ft245.lpf` | three-state pins and input delays; the pins by name |
| `rtl/host/ft245_loop.sv`, `boards/ulx3s/top_ft245_loop.sv` | step 4's test design; `make loop`, `make loop-prog` |
| `sim/models/ft232h_model.sv`, `ft_wires.sv` | the FT232H's bus for the benches, with its rules and set-up times checked; the delays between it and the registers |

## Not verified

- Which corner of J1 is pin 1 on the board (go by the silkscreen names).
- The breakout's pull-ups, switch wiring and the divider on C7 are read from Adafruit's
  schematic, not from their text.
- The margins under "Timing" are from datasheets and arithmetic. That the link works is measured.
- The FT232H's set-up time of 7.5 ns is the datasheet's (table 4.1) as read for this page.
  FTDI's older documents on the FT2232H have other figures, up to 8 ns, which would leave
  0.7 ns.
- Why the FT232H hangs when it reads out fast while sending, and why bytes are lost when it is read in one clock of two or three. Its supply is
  the suspect; nothing was measured with an oscilloscope.
- How much margin one clock in four has: one in three already fails with `00 ff`.
