# Fluke 45 bring-up

First test of the ESPIB board against a real instrument: a Fluke 45 multimeter
with the IEEE-488 option (-05K).

## Firmware

Build and flash as described in the [top-level README](../../README.md). The
default options are right for this test. A module with 4 MB flash or more is
needed.

## 1. Before soldering

- [x] Meter has the option: on line power, `2ND`, `RATE`, scroll. "IEEE" is
      only offered if the card is installed.
- [x] DevKit pin rows are 25.4 mm apart, as in the footprint. Some DevKits are
      narrower.
- [x] DevKit module has at least 4 MB flash.

## 2. Assembly

1. [x] R1–R16, all the same value, 0805, front side. The schematic says 100 Ω;
       220 Ω also works with a single instrument and is used on the tested board.
2. [x] GPIB connector J1, **before the DevKit**: it sits on the back, but its
       solder joints are on the front, underneath the DevKit. Match the moulded
       pin 1 to pad 1 (square). The **wide** side of the shell faces DevKit
       pins 1–22. Do not go by KiCad's 3D view: its connector model is turned
       by 180°.
3. [x] DevKit U1, preferably in sockets. Component side up, USB end towards the
       blank end of the board.

![Front and back of the board with pin labels](assembly.png)

## 3. Checks with everything unplugged

- [ ] The resistor value (100 or 220 Ω) from each GPIO to its connector pin, following
      [espib_gpio_gpib_mapping.md](../../Hardware/espib_gpio_gpib_mapping.md).
- [ ] No shorts between neighbouring connector pins.
- [ ] No shorts from signal pins to GND (connector pins 18–23).

## 4. Meter setup

- [x] Enable the interface: `2ND`, `RATE`, scroll to "IEEE", `AUTO`. This
      disables RS-232.
- [x] Set address 5: `2ND`, `ADDR`, scroll, `AUTO`. Do not use 0, it
      is the bridge's own address.
- [ ] Meter on, ESP32 **not** connected: measure signal pins against pins
      18–23. Expect about 3.4 V. Stop if any line is above 3.6 V.

## 5. Test

Needs `pyvisa` and `pyvisa-py`, for USB also `pyserial`. Set up Wi-Fi first for the
network, see the top-level README.

```sh
tools/fluke45/fluke45.py <IP address>      # over the network
tools/fluke45/fluke45.py /dev/ttyACM0      # over USB, the port with the terminal
tools/bench/visa_query.py <bridge> 5 "VAL1?"   # any single command
```

It reads `*IDN?`, switches through VDC, VAC and OHMS and reads each one back, takes
25 readings, and checks that a query to an unused address fails.

- [x] Passes over USB
- [x] Passes over the network
- [x] Reading matches the display

Results on 2026-12-27 with `main` at `5cf3cd7`, meter `FLUKE, 45, 0, 1.7 D1.0`:

| | USB | Wi-Fi |
|---|---|---|
| VDC, VAC, OHMS | read back correctly | read back correctly |
| 25 readings, slowest | no errors, 730 ms | no errors, 514 ms |
| Query to unused address 6 | error, as expected | error, as expected |

If the meter does not answer, check that it is on, set to "IEEE" and at the right
address. The board has no pull-ups, so without a powered meter all lines are low.

## 6. Earlier results, 2026-12-23

With the former bench firmware (commit `0fdb9fd`), writes only:

- With the meter on and idle, all 16 lines were high.
- The display followed OHMS, VAC and VDC sent to address 5, and ignored a command
  sent to address 6.
- The meter held off single bytes for up to about 80 ms, so the 10 ms handshake
  timeout of that firmware failed now and then.
- An aborted write can leave part of a command in the meter's input buffer. Send a
  device clear before retrying.

## References

- [Fluke 45 Users Manual](https://assets.fluke.com/manuals/45______umeng0400.pdf), chapter 5
- [Fluke 45 Service Manual](https://www.rftesolutions.com/pdf/meters/multimeters/45--Service_Manual.pdf), section 8 (IEEE-488 option)
