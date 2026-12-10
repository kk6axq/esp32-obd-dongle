# Hardware

A 38 x 17.2 mm two-layer board that sits directly on a male OBD-II connector
and carries a Seeed XIAO ESP32-C6 on pin headers, plus a two-part printed
housing.

```
pcb/          KiCad 10 project (ESP32CAN, Rev 1)
  ESP32CAN.pdf            schematic
  production/             gerbers, BOM and placement as sent to the fab
  bom/ibom.html           interactive BOM for hand assembly
  Footprints.pretty/      project footprints
  libs/                   project symbols; Seeed's library as a git submodule
enclosure/    OpenSCAD housing, generated from the board file
  out/                    ready-to-print STLs and preview renders
```

## Circuit

| Block | Parts | Notes |
|---|---|---|
| Power | SMAJ18A TVS (D3), AP63203 buck (U2), 4.7 µH (L1) | OBD pin 16 (battery, always live) to 3.3 V, fed into the XIAO's 3V3 pin |
| EV-CAN transceiver | TCAN330 (U3) | OBD pins 13 (H) / 12 (L). XIAO D2 / GPIO2 = TXD, D3 / GPIO21 = RXD |
| Second transceiver | TCAN330 (U4) | OBD pins 6 (H) / 14 (L) through R1 + R3, or pins 11 / 3 through R2 + R4. XIAO D0 / GPIO0 = TXD, D1 / GPIO1 = RXD |
| LED | D1, 300 Ω (R5) | XIAO D7 / GPIO17, active high |
| MCU | Seeed XIAO ESP32-C6 (U5) | BLE 5, Wi-Fi 6, USB-C for flashing and logs |

Pins 6/14 are the standard diagnostic CAN on every OBD-II car. Pins 13/12
and 11/3 are manufacturer-specific; on a Nissan Leaf they are the EV-CAN and
the AV-CAN.

The full pin table is in
[`firmware/leaf-tcu/docs/pinout.md`](../firmware/leaf-tcu/docs/pinout.md).

### Design notes

- **R1-R4 select the bus for U4.** Fit R1 + R3 (pins 6/14) *or* R2 + R4
  (pins 11/3), never all four: both pairs land on the same transceiver, so
  fitting all of them shorts two vehicle buses together. The production files
  fit R1 + R3 and mark R2 + R4 do-not-place.
- **No termination.** Correct in a car, where the bus is already terminated.
  On the bench against a single USB-CAN adapter, add 120 Ω across H and L.
- **Transceivers are always active** (S and SHDN tied low). Listen-only
  operation is done in the ESP32's CAN controller, in firmware.
- **No fuse and no reverse-polarity protection** on the 12 V input. The car's
  OBD fuse (typically 10-15 A) is the only one in the path, and the TVS is the
  only input protection. An OBD port is keyed, so reversal is not a practical
  concern in a car, but take care with a bench supply.
- **USB and 12 V.** USB VBUS is not connected to the board; with only USB
  plugged in, the XIAO's own regulator powers the 3.3 V rail (transceivers
  included), which is convenient for flashing on the bench. With both
  connected, the buck and the XIAO's regulator feed the same rail. Flash on
  the bench where you can.
- **Always powered.** Pin 16 is live with the car off, so the firmware
  decides the standby draw. Neither firmware sleeps at present.
- **CAN only.** No K-line or J1850 interface, so pre-CAN vehicles (roughly
  pre-2008 in the US, earlier 2000s in Europe) are out of reach.

## Ordering and assembly

`pcb/production/` holds what the
[Fabrication Toolkit](https://github.com/bennymeg/Fabrication-Toolkit) plugin
exported for JLCPCB: `ESP32CAN.zip` (gerbers and drill), `bom.csv`,
`positions.csv`. 1.6 mm, two layers, nothing exotic.

The BOM lists LCSC part numbers for the passives, TVS, inductor and buck
converter. These rows have none and need sourcing yourself:

| Ref | Part | Note |
|---|---|---|
| U3, U4 | TI TCAN330 (SOIC-8) | 3.3 V CAN transceiver. TCAN330G or TCAN332 also fit this footprint and pinout; check the datasheet for the mode pins |
| J1 | OBD-II male connector, press-fit PCB mount | The board outline *is* the connector footprint; compare your part against `Footprints.pretty/OBD-II.kicad_mod` before ordering boards |
| U5 | Seeed XIAO ESP32-C6 | On 7-pin headers |
| D1, R5 | 0603 LED, 300 Ω 0402 | Any colour |
| R1, R3 | 0 Ω 0402 | See the note on R1-R4 above |

Assembly order that works: SMD parts first, then the OBD connector, then the
XIAO on its headers. The housing expects the underside of the XIAO to sit
6.75 mm above the carrier board (`xiao_gap` in `enclosure/housing.scad`);
measure yours and adjust if your headers differ.

Before the first plug-in, power the board from a current-limited bench supply
at 12 V on pins 16 (+) and 4 (-) and check for 3.3 V on the XIAO's 3V3 pin.

## Enclosure

Two parts, no fasteners: a sleeve closed at the USB end that slides over the
board and grips the slot running round the OBD connector, and an end cap that
snaps in with two barbed arms. Both print without supports (`out/print.png`
shows the orientation). To release the cap, press the barbs in through the
side windows.

```bash
cd hardware/enclosure
./build.sh        # regenerates pcb_params.scad from the board, exports STLs, runs clash checks, renders previews
```

`build.sh` needs OpenSCAD and KiCad's Python module (`pcbnew`). The connector
slot dimensions and the XIAO stand-off height were measured on real parts and
are parameters at the top of `housing.scad`; an OBD connector from a
different supplier will probably need them adjusted.

## Licence and third-party material

The board design and enclosure are licensed CC BY-SA 4.0
(`LICENSES/CC-BY-SA-4.0.txt`).

- The XIAO symbol and footprint derive from Seeed Studio's
  [OPL KiCad Library](https://github.com/Seeed-Studio/OPL_Kicad_Library)
  (CC BY-SA 4.0), which is included as a submodule under `pcb/libs/`. Clone
  with `--recurse-submodules` to get it. KiCad embeds the symbols and
  footprints a design uses, so the project opens and plots without it.
- The 3D models of the XIAO and the OBD connector are not in the repository
  because their redistribution terms are not established. The board opens
  fine without them; only the 3D view is affected. If you have STEP files for
  them, drop them into `pcb/Footprints.pretty/`.
