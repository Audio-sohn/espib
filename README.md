# ESPIB

Minimal, dirt-cheap GPIB (IEEE-488) to network and USB bridge. An ESP32-S3 with its bus lines wired straight to GPIOs through series resistors, speaking VXI-11.2 so that PyVISA and other VISA clients can use it. The USB port works like a Prologix GPIB-USB adapter.

![3D model of the assembled ESPIB: ESP32-S3 DevKit on top, GPIB plug on the back](docs/espib-assembly.png)

**Goal:** automate legacy test equipment (Keithley, HP, Tek, ...) for the price of a dev board.

> **Status:** work in progress. The PCB, the pinout and VXI-11 with PyVISA over Wi-Fi are tested. Writing, reading, serial poll, clear, trigger, abort, SRQ, direct bus control and the USB terminal work on a real instrument. See the [roadmap](Software/ESPIB/components/onc_rpc/ESP32_ONC_RPC_Roadmap.md).

## Quick start

1. Get an ESP32-S3 DevKitC with 4 MB flash or more. A [classic ESP32](#classic-esp32) works with restrictions.
2. Install the firmware and set up Wi-Fi in the browser: **[ESPIB installer](https://audio-sohn.github.io/espib/)**. Needs a browser with Web Serial, for example Chrome or Edge on a computer.
3. Build the adapter (see [Hardware](#hardware)), plug in the instrument and use it with [PyVISA](#usage).

## Concept

```
[ PC ]  ── Wi-Fi / VXI-11 ──  [ ESP32-S3 ]  ── 16 GPIOs + resistors ──  [ GPIB instrument(s) ]
 PyVISA ── USB / ++ commands ─  bridge firmware                           e.g. Keithley 617
```

- The ESP32 is the **GPIB controller-in-charge**. The default use case is one bridge per instrument; several instruments on one bridge are addressed individually.
- **Just a bridge:** it implements VXI-11.2 and the Prologix commands, and nothing device-specific. No SCPI parsing, no command translation, no added terminators.
- Instruments that need special addressing sequences can be driven by the client through the interface link `gpib0`.

## Hardware

### BOM

| Qty | Part | ~Cost |
|-----|------|-------|
| 1 | ESP32-S3 DevKitC (S3-WROOM-1) | 4–7 € |
| 16 | Series resistors 100 Ω | cents |
| 1 | IEEE-488 connector (Centronics 24p) | 0–10 € |

The KiCad project is in `Hardware/ESPIB_ESP32S3`. [`Hardware/ESPIB_millable_ESP32S3`](Hardware/ESPIB_millable_ESP32S3) is a single-layer version that you can mill at home. There are also two [single-layer boards for the classic ESP32](#classic-esp32). `Hardware/ESPIP_testdummy` is a test board with bus termination and test points for a logic analyzer. The 3D model of the GPIB connector is not included, so KiCad shows the board without it. A printable case is in `Hardware/3dmodels/case`.

### Electrical approach (read this)

GPIB is a 5 V open-collector bus; the ESP32-S3 is a 3.3 V part and **not 5 V tolerant**. This design is intentionally out of spec:

- All GPIOs are configured as **open drain**: drive low or release, never drive high. Bus high level comes from the instrument's internal termination networks (3 kΩ/6.2 kΩ).
- Series resistors limit current into the ESP32 pads when the released bus sits near 5 V and protect against contention.
- Intended for **one instrument, cable < 1 m**. The firmware design supports more, but each instrument's termination raises the low level by roughly 0.15 V across the 100 Ω resistors. Estimated limit without transceivers: 2–3 instruments (calculated, not tested).
- More devices, long buses, or full IEEE-488.1 electrical compliance → use proper transceivers (SN75160/75161).

Use at your own risk. It has eaten zero ESP32s so far, but it might eat yours.

### Pin map

Fixed and tested on the PCB.

| GPIB | GPIO | | GPIB | GPIO |
|------|------|-|------|------|
| DIO1 | 4  | | DAV  | 16 |
| DIO2 | 5  | | NRFD | 17 |
| DIO3 | 6  | | NDAC | 18 |
| DIO4 | 7  | | ATN  | 10 |
| DIO5 | 14 | | EOI  | 15 |
| DIO6 | 13 | | SRQ  | 9  |
| DIO7 | 12 | | IFC  | 8  |
| DIO8 | 11 | | REN  | 21 |

All GPIB grounds → GND. Connector pins and resistors are listed in [espib_gpio_gpib_mapping.md](Hardware/espib_gpio_gpib_mapping.md); the firmware table is in `Software/ESPIB/components/gpib/private_include/gpib_hal.h`.

### Classic ESP32

> **Testers wanted.** The firmware builds and runs in the emulator, the boards pass the design checks. Neither has been tested on real hardware yet.

The firmware also runs on boards with the original ESP32 and a WROOM-32 module. They do not fit the ESP32-S3 PCB, but have their own single-layer boards:

| DevKit | Board |
|--------|-------|
| 38 pins, ESP32-DevKitC V4 and compatible | [`Hardware/ESPIB_millable_ESP32_38pin`](Hardware/ESPIB_millable_ESP32_38pin) |
| 30 pins, ESP32 DevKit V1 and compatible | [`Hardware/ESPIB_millable_ESP32_30pin`](Hardware/ESPIB_millable_ESP32_30pin) |

**Measure your DevKit first:** the two pin rows must be 25.4 mm apart, from centre to centre. There are copies with other distances.

You can also wire it by hand, with the same 100 Ω resistors. The pins are different from the ESP32-S3:

| GPIB | GPIO | | GPIB | GPIO |
|------|------|-|------|------|
| DIO1 | 4  | | DAV  | 19 |
| DIO2 | 16 | | NRFD | 21 |
| DIO3 | 17 | | NDAC | 22 |
| DIO4 | 5  | | ATN  | 33 |
| DIO5 | 13 | | EOI  | 18 |
| DIO6 | 14 | | SRQ  | 32 |
| DIO7 | 27 | | IFC  | 23 |
| DIO8 | 26 | | REN  | 25 |

WROVER modules do not work, they use GPIO 16 and 17 for their PSRAM.

Release v1.0.0 and the installer page have no firmware for this chip yet. Until the next release, [build it yourself](#build--flash) with `idf.py set-target esp32`.

Does it work, or not? Please open an [issue](https://github.com/Audio-sohn/espib/issues) with your DevKit, the instrument, and what you tried: Wi-Fi, USB terminal, writing, reading, serial poll, SRQ.

This chip has no USB port of its own. The terminal runs over UART0 and the USB chip on the board (CP210x, CH340, ...), with the same commands but these differences:

- The port is usually called `/dev/ttyUSB0`, the speed is 115200 baud.
- No flow control: data can get lost if the computer sends more than 4 KB at once to a slow instrument. Replies are not affected.
- Opening the port can restart the board, which resets the `++` settings. Programs should wait about a second after that.
- Boot messages appear in the terminal.
- 4 network clients at the same time in place of 8, because there is less RAM.

## Firmware

- **ESP-IDF** v6.1, no Arduino. Targets: **ESP32-S3** (default) and the classic **ESP32**.
- The bus handshake is fully asynchronous, so bit-banging is fine and timing-uncritical.
- Structure: one task owns the bus, one worker task per TCP connection, one for the USB terminal, separate handling of abort and SRQ. Details are in the [roadmap](Software/ESPIB/components/onc_rpc/ESP32_ONC_RPC_Roadmap.md).

### Install a release

The [installer](https://audio-sohn.github.io/espib/) always has the latest release. Without it: download the ZIP file from the [releases](https://github.com/Audio-sohn/espib/releases), unpack it, and run this in the directory of your chip, `esp32s3` or `esp32`:

```sh
esptool write-flash @flash_args
```

### Build & flash

```sh
cd Software/ESPIB
idf.py set-target esp32s3     # or esp32
idf.py flash
```

Options in `menuconfig` for tests:

- *GPIB → Use the console in place of the bus* (ESP32-S3 only): written data appears on UART0, and a line typed there is the instrument's answer.
- *GPIB → Command to drive single lines*: adds `++lines` to the terminal, needed by `tools/bench/bench.py`.
- *Terminal → Terminal on the console UART instead of USB*: for boards whose USB port is connected to a UART bridge. Always on with the classic ESP32.

### Wi-Fi setup

The installer page can do this too. By hand: open a serial terminal on the USB port, for example `tio /dev/ttyACM0`, and enter:

```
++verbose 1
++wifi scan               networks in reach
++wifi ssid My Network    everything up to the end of the line, including spaces
++wifi pass secret123     stores the network and connects; ++wifi open without a password
++wifi                    state and IP address
```

`++wifi clear` deletes the network. It survives restarts and `idf.py flash`, but not `idf.py erase-flash`. Without a network, Wi-Fi is off and only the USB terminal works. The password is stored unencrypted in the flash memory, so whoever has the board can read it out.

The log output is on UART0. To see it on USB, open the terminal and enter `++log 1`.

### Tests

`tools/bench/bench.py` checks the bus lines with a Kingst LA2016 logic analyzer and sigrok, `bench.py readback` works without it. `tools/bench/vxi11_check.py <address> --port <UART port>` checks the VXI-11 server over the network and plays the instrument on the console, if the firmware is built that way. `tools/bench/visa_query.py` sends a single command to an instrument with PyVISA, over the network or USB.

### Making a release

```sh
git tag v1.0.0
git push origin v1.0.0
```

GitHub Actions builds the firmware, creates the release and updates the installer page. Changes to the page alone go online by starting the *Pages* workflow by hand. To try the page locally (Web Serial works on `localhost`):

```sh
python3 tools/release/pack.py test firmware.zip Software/ESPIB/build     # one or more build directories
web/build.sh firmware.zip
python3 -m http.server -d web/_site
```

## Usage

### Network

Example with a Keithley 617 electrometer at address 27:

```python
import pyvisa

rm = pyvisa.ResourceManager("@py")
dmm = rm.open_resource("TCPIP0::192.168.1.50::gpib0,27::INSTR")
dmm.write_raw(b"F1R0C0X")
print(dmm.read_raw())
```

A second instrument on the same bridge is just another resource, e.g. `gpib0,5`.

### USB terminal

Any serial terminal on the USB port will do, for example `tio /dev/ttyACM0`. Lines starting with `++` are commands to the bridge, everything else goes to the selected instrument:

```
++verbose 1         echo, error messages, Ctrl-C stops
++addr 27           select the instrument
F1R0C0X
++read              read the answer, up to EOI
++spoll             serial poll
++help              all commands and settings
```

The settings apply until the next restart. By default CR LF and EOI are sent at the end of a line (`++eos`, `++eoi`).

The same port works with PyVISA-py (needs pyserial):

```python
usb = rm.open_resource("PRLGX-ASRL::/dev/ttyACM0::INTFC")
usb.timeout = 6000
usb.write_raw(b"++read_tmo_ms 5000\n")      # PyVISA-py sets 50 ms
dmm = rm.open_resource("GPIB0::27::INSTR")
dmm.write_raw(b"F1R0C0X\n")
print(dmm.read_raw())
```

What to know about PyVISA-py on USB:

- Every message must end with `\n`. PyVISA-py keeps this character, so the instrument only sees EOI. If it needs LF, send `\n\n`.
- `read_stb()` without a completed read before it also starts a read, whose data shows up in the next answer.

USB and network clients can be used at the same time and respect each other's locks. The terminal has no lock command: if both use the same instrument, set `++auto 1`, so that nobody comes between a command and its answer.

## Limitations

- Not electrically IEEE-488.1 compliant (see above), therefore not fully VXI-11.2 compliant.
- The bus is shared: a read waiting for one instrument blocks the others until data, timeout or abort. With several instruments, use SRQ and serial poll. PyVISA-py cannot receive SRQ messages.
- No pass control, no parallel poll.
- No authentication. Trusted lab network only.

## Roadmap

- [x] KiCad: adapter PCB, connector + resistors
- [x] Bus writes
- [x] GPIB engine: reads, addressing, serial poll
- [ ] Several instruments on a real bus
- [x] ONC RPC server and portmapper
- [x] VXI-11 core: links, locks, read/write, clear, trigger
- [x] Abort channel
- [x] SRQ and interrupt channel
- [x] `device_docmd`: direct bus control
- [x] USB terminal with Prologix commands
- [x] Wi-Fi setup in the USB terminal
- [ ] Classic ESP32 on a real board and bus

## License

[MIT](LICENSE). The installer page contains [ESP Web Tools](https://github.com/esphome/esp-web-tools) (Apache 2.0).

The IEEE-488 pinout table in the schematics is from [Wikipedia](https://en.wikipedia.org/wiki/IEEE-488) (CC BY-SA 4.0).
