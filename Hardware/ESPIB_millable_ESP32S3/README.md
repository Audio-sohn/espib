# ESPIB, single-layer version for milling

The same circuit as [`Hardware/ESPIB_ESP32S3`](../ESPIB_ESP32S3), laid out for a home-milled board: one copper layer and one wire link.

| | |
|---|---|
| Board | 32.7 × 58.7 mm, single-sided |
| Copper | `F.Cu`, the side the DevKit sits on |
| Tracks / clearance | 0.4 mm / 0.5 mm |
| Holes | 0.8 mm and 1.0 mm drilled, two 3.2 mm for the connector |

The printed case in `Hardware/3dmodels/case` does not fit, this board is wider.

## Milling

**Tools**

- Isolation: 0.5 mm PCB end mill with spiral teeth, or an engraving bit (V-bit) that cuts no wider than 0.5 mm at your depth
- Drills: 0.8 mm and 1.0 mm
- 3.2 mm holes and outline: end mill, for example 1.0 mm for the holes and 2.0 mm for the outline

**Files**, all in [`gbr`](gbr):

| File | Content |
|---|---|
| `ESPIB_millable_ESP32S3-F_Cu.gbr` | Copper |
| `ESPIB_millable_ESP32S3-Edge_Cuts.gbr` | Outline |
| `ESPIB_millable_ESP32S3.drl` | Holes |
| `millproject` | Settings for pcb2gcode |

The board is milled, drilled and cut from the copper side. Do not mirror it.

**G-code** depends on your machine, so there is none in the repository. Make it from the Gerber files with one of these:

- [pcb2gcode](https://github.com/pcb2gcode/pcb2gcode): run `pcb2gcode` in the `gbr` directory, it reads `millproject`.
- [FlatCAM](http://flatcam.org): open the Gerber and drill files and set up the isolation, drilling and cutout there.

`millproject` is an example from one machine. Check at least these values before you use it:

- feed rates and spindle speed
- `zwork` (0.07 mm engraving depth) and `zdrill`, `zmilldrill`, `zcut` (1.6 mm, the board thickness)
- `mill-diameters`, if you use another tool than 0.5 mm
- `zchange`: with `zchange-absolute` it is a height in **machine coordinates** (`G53`). The wrong value can drive the tool into the board.

pcb2gcode warns that it cannot fulfill all clearance requirements. With a 0.5 mm tool this is harmless here.

## Assembly

The holes are not plated, so every joint is on the copper side. The interactive BOM in [`bom`](bom) shows where the parts go. Keep this order:

1. **J1**, the GPIB connector, from the bare side. Solder its pins on the copper side.
2. **R1–R16**, 100 Ω, size 0805.
3. **LNK**, the wire link. Use insulated wire or a 0 Ω resistor: it crosses bare tracks.
4. **Two 1x22 socket strips** for the DevKit. Hold them 1 to 1.5 mm above the board, so that you can reach the pins, and solder them on the long outer side of the pads.
5. Check for shorts between neighbouring pads before you plug in the DevKit.

The nuts of the connector sit on their own copper rings, which are not connected to anything. They must not be wider than 6 mm across the corners.
