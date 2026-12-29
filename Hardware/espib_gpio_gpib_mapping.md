# GPIO ↔ IEEE-488 Zuordnung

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
