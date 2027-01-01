# ESPIB for the classic ESP32, 38 pins, single-layer version for milling

> Passes the design checks, but has not been milled or tested yet.

For the **ESP32-DevKitC V4** and compatible boards with 38 pins and a WROOM-32 module. WROVER modules do not work.

**Measure your DevKit first:** the two pin rows must be 25.4 mm apart, from centre to centre. There are copies with other distances.

| | |
|---|---|
| Board | 32.6 × 56.6 mm, single-sided |
| Copper | `F.Cu`, the side the DevKit sits on |
| Tracks / clearance | 0.4 mm / 0.55 mm |
| Holes | 0.8 mm and 1.0 mm drilled, two 3.2 mm for the connector |
| Wire links | one |

The pins are listed in [espib_gpio_gpib_mapping.md](../espib_gpio_gpib_mapping.md). Only GND pin 14 of the DevKit is connected. Pins 32 and 38 stay open, the DevKit joins them itself.

## Milling

The files are in [`gbr`](gbr): `ESPIB_millable_ESP32_38pin-F_Cu.gbr` (copper), `ESPIB_millable_ESP32_38pin-Edge_Cuts.gbr` (outline), `ESPIB_millable_ESP32_38pin.drl` (holes) and `millproject` (settings for pcb2gcode).

Tools and settings are the same as for the [ESP32-S3 version](../ESPIB_millable_ESP32S3/README.md#milling). Read there what to check in `millproject` before you use it. The board is milled, drilled and cut from the copper side. Do not mirror it.

## Assembly

The holes are not plated, so every joint is on the copper side. Keep this order:

1. **J1**, the GPIB connector, from the bare side. Pin 1 has the rectangular pad. Solder its pins on the copper side.
2. **R1–R16**, 100 Ω, size 0805.
3. **LNK1**, the wire link for GND. Use insulated wire or a 0 Ω resistor: it crosses a bare track.
4. **Two 1x19 socket strips** for the DevKit. Hold them 1 to 1.5 mm above the board, so that you can reach the pins, and solder them on the long outer side of the pads.
5. Check for shorts between neighbouring pads before you plug in the DevKit. Pin 1 of the DevKit has the square pad.

The nuts of the connector sit on their own copper rings, which are not connected to anything. They must not be wider than 6 mm across the corners.
