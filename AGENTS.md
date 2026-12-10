# Notes for coding agents

Open-hardware OBD-II dongle (Seeed XIAO ESP32-C6, two CAN transceivers) with
two alternative firmwares. Human-facing documentation is in the README files;
this file covers what is easy to get wrong.

## Layout

| Path | What | Licence |
|---|---|---|
| `hardware/pcb/` | KiCad 10 project. Board name in the files is `ESP32CAN` | CC-BY-SA-4.0 |
| `hardware/enclosure/` | OpenSCAD housing, parameters generated from the board | CC-BY-SA-4.0 |
| `firmware/leaf-tcu/` | ESPHome config + `esp32_twai` component: Nissan Leaf gateway | GPL-3.0-or-later |
| `firmware/obd-scanner/` | ESP-IDF project: BLE/TCP ELM327 emulator + web code scanner | MIT |
| `flasher/`, `.github/workflows/` | Web installer page; CI builds both firmwares and deploys it to Pages | MIT |

## Build and check

```bash
# Leaf firmware (needs a secrets.yaml; copy secrets.yaml.example)
cd firmware/leaf-tcu && esphome config leaf-tcu.yaml && esphome compile leaf-tcu.yaml

# OBD scanner: host tests first, then the firmware build
cd firmware/obd-scanner && make -C host_test && pio run

# Enclosure: regenerate parameters, export STLs, run clash checks
cd hardware/enclosure && ./build.sh
```

There is no hardware in the loop. A change that compiles and passes the host
tests is "builds and passes host tests", not "works"; say which it is.

## Rules

- **Never flash a device or transmit on a CAN bus unprompted.** No
  `esphome run`, `esphome upload` or `pio run -t upload` unless the user asks
  for it in that message. A dongle on the USB port may be sitting in a car.
- **No secrets in the tree.** Wi-Fi credentials, API keys and OTA passwords
  go in `secrets.yaml` (git-ignored) and are referenced with `!secret`.
  `leaf-tcu.factory.yaml` is the secrets-free variant CI builds for the web
  installer; anything added to `leaf-tcu.yaml` outside `packages/` needs the
  same change there. It has no fallback access point on purpose.
- **Keep the licences apart.** `firmware/obd-scanner/` is MIT: do not copy
  code into it from ESPHome, from `firmware/leaf-tcu/`, or from GPL ELM327
  emulators. Code ported from OVMS into `firmware/leaf-tcu/` keeps its source
  reference comment (`OVMS L1234` / `cpp:1234`) and is covered by
  `firmware/leaf-tcu/NOTICE.md`; extend that file when porting from anywhere
  new.
- **Vehicle-facing defaults stay conservative.** Nothing is transmitted until
  a user action asks for it. The Leaf firmware's 30 s command rate limit, and
  the OBD scanner's listen-before-transmit bit-rate detection, are deliberate.
  The OVMS charge-stop method (rewriting live `0x1DB` frames) is deliberately
  not implemented.
- **Pin assignments come from the schematic**, not from memory. The table is
  in `firmware/leaf-tcu/docs/pinout.md`. GPIO3 and GPIO14 drive the XIAO's
  antenna switch and must be set at boot.
- **KiCad files are edited in KiCad** (or through its Python API), not by
  hand. After a board change, re-run `hardware/enclosure/build.sh`;
  `pcb_params.scad` is generated and must not be edited.
- **Documentation tone:** plain and specific. State limitations where they
  apply, once, without warning banners. Do not claim vehicle or app
  compatibility that has not been tested; the READMEs have "status" sections
  that separate tested from untested.
