# Hardware notes: ESP32CAN OBD-II dongle (Seeed XIAO ESP32-C6)

Read from the KiCad netlist of `hardware/pcb/ESP32CAN.kicad_sch` (exported
with `kicad-cli sch export netlist`). Config: `leaf-tcu.yaml` +
`packages/board_xiao_c6.yaml`.

## XIAO pin map (U5)

| XIAO pin | GPIO | Net | Goes to |
|---|---|---|---|
| D0 | GPIO0 | AUX_TX | U4 TCAN330 TXD (not used yet) |
| D1 | GPIO1 | AUX_RX | U4 TCAN330 RXD (not used yet) |
| D2 | GPIO2 | EV_TX | U3 TCAN330 TXD |
| D3 | GPIO21 | EV_RX | U3 TCAN330 RXD |
| D7 | GPIO17 | LED | D1 anode, 300 Ω (R5) to GND: active high |
| D4-D6, D8-D10 | 22, 23, 16, 19, 20, 18 | unconnected | |
| 3V3 | | +3V3 | fed by the AP63203 buck (U2) |
| VBUS | | unconnected | USB 5 V is not tied to the board rail |

On the XIAO module itself: user LED GPIO15 (active low), BOOT button GPIO9,
RF switch enable GPIO3 (low = on), antenna select GPIO14 (low = ceramic,
high = U.FL). The board package drives GPIO3/GPIO14 low at boot.

## OBD-II connector (J1)

| OBD pin | Net | Goes to |
|---|---|---|
| 16 | +12V (always on) | SMAJ18A TVS (D3), AP63203WU-7 buck -> 3V3 |
| 4 | GND | |
| 13 / 12 | EV_CAN_H / EV_CAN_L | U3 TCAN330 |
| 6 / 14 | CAR_CAN_H / CAR_CAN_L | R1 / R3 (0 Ω) -> U4 TCAN330 |
| 11 / 3 | AV_CAN_H / AV_CAN_L | R2 / R4 (0 Ω) -> U4 TCAN330 |

## Notes

- Both TCAN330 have S and SHDN tied to GND: always in normal mode. Listen-only,
  if wanted, is done in the TWAI controller (`listen_only: true` in `can_ev.yaml`).
- No termination resistor on either bus: correct for plugging into the car,
  but a bench test against a single USB-CAN adapter needs 120 Ω added externally.
- R1-R4 all connect to the same U4 CANH/CANL nodes. Populate only one pair
  (R1+R3 for Car-CAN, or R2+R4 for AV-CAN); with all four fitted the Car-CAN
  and AV-CAN buses are shorted together.
- The ESP32-C6 has two TWAI controllers, so the AUX bus can later run alongside
  the EV-CAN. `components/esp32_twai` currently drives controller 0 only.
- No RTC: the clock comes from Home Assistant and free-runs afterwards. After a
  reboot away from home, "Leaf Last Seen" is not stamped until HA is seen again.
- No fuse and no reverse-polarity protection on the 12 V input in the schematic.
- LED D1: 3 flashes at boot, then lit while the EV-CAN is awake.
