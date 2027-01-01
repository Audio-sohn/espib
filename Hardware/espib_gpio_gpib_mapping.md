# GPIO ↔ IEEE-488 Zuordnung

## ESP32-S3 (Platine)

Alle Leitungen mit 100 Ω Serienwiderstand.

| Signal | IEEE-488 Pin | GPIO   | Widerstand | Gruppe     |
|--------|-------------:|--------|------------|------------|
| DIO1   | 1            | GPIO4  | R1         | Daten      |
| DIO2   | 2            | GPIO5  | R2         | Daten      |
| DIO3   | 3            | GPIO6  | R3         | Daten      |
| DIO4   | 4            | GPIO7  | R4         | Daten      |
| DIO5   | 13           | GPIO14 | R12        | Daten      |
| DIO6   | 14           | GPIO13 | R13        | Daten      |
| DIO7   | 15           | GPIO12 | R14        | Daten      |
| DIO8   | 16           | GPIO11 | R15        | Daten      |
| DAV    | 6            | GPIO16 | R6         | Handshake  |
| NRFD   | 7            | GPIO17 | R7         | Handshake  |
| NDAC   | 8            | GPIO18 | R8         | Handshake  |
| ATN    | 11           | GPIO10 | R11        | Management |
| EOI    | 5            | GPIO15 | R5         | Management |
| SRQ    | 10           | GPIO9  | R10        | Management |
| IFC    | 9            | GPIO8  | R9         | Management |
| REN    | 17           | GPIO21 | R16        | Management |

## Klassischer ESP32 (Platinen mit 38 und 30 Pins)

Alle Leitungen mit 100 Ω Serienwiderstand, auch bei Handverdrahtung.
Noch nicht an echter Hardware getestet. Nur WROOM-Module: Auf WROVER-Modulen sind GPIO16 und GPIO17 mit dem PSRAM belegt.
Nicht nutzbar sind GPIO6–11 (Flash) und GPIO34–39 (nur Eingang). GPIO0, 2, 12 und 15 werden beim Booten abgefragt und bleiben frei.

| Signal | IEEE-488 Pin | GPIO   | Widerstand | Gruppe     |
|--------|-------------:|--------|------------|------------|
| DIO1   | 1            | GPIO4  | R1         | Daten      |
| DIO2   | 2            | GPIO16 | R2         | Daten      |
| DIO3   | 3            | GPIO17 | R3         | Daten      |
| DIO4   | 4            | GPIO5  | R4         | Daten      |
| DIO5   | 13           | GPIO13 | R12        | Daten      |
| DIO6   | 14           | GPIO14 | R13        | Daten      |
| DIO7   | 15           | GPIO27 | R14        | Daten      |
| DIO8   | 16           | GPIO26 | R15        | Daten      |
| DAV    | 6            | GPIO19 | R6         | Handshake  |
| NRFD   | 7            | GPIO21 | R7         | Handshake  |
| NDAC   | 8            | GPIO22 | R8         | Handshake  |
| ATN    | 11           | GPIO33 | R11        | Management |
| EOI    | 5            | GPIO18 | R5         | Management |
| SRQ    | 10           | GPIO32 | R10        | Management |
| IFC    | 9            | GPIO23 | R9         | Management |
| REN    | 17           | GPIO25 | R16        | Management |
