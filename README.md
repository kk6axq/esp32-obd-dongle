# esp32-obd-dongle

An open-hardware OBD-II dongle built around a Seeed XIAO ESP32-C6 and two CAN
transceivers, with two firmwares to choose from:

- **[Leaf TCU](firmware/leaf-tcu/)** — remote climate control, charge start
  and battery telemetry for a Nissan Leaf, in Home Assistant over Wi-Fi.
- **[OBD scanner](firmware/obd-scanner/)** — a general diagnostic tool for
  any CAN-based OBD-II car: a Bluetooth LE ELM327-style adapter for phone
  apps, plus a built-in web page that reads and clears trouble codes with no
  app at all.

<p align="center">
  <img src="docs/images/pcb-top.png" width="48%" alt="Board render">
  <img src="docs/images/enclosure-exploded.png" width="40%" alt="Housing, exploded view">
</p>

## The hardware

A 38 x 17 mm board that mounts directly on an OBD-II plug. It takes 12 V from
the port, and reaches three of the port's CAN pin pairs through two
transceivers:

| Transceiver | OBD pins | What is there |
|---|---|---|
| U3 | 13 / 12 | Manufacturer-specific. Nissan Leaf: EV-CAN |
| U4 | 6 / 14 (default) or 11 / 3 | 6/14 is the standard diagnostic CAN on every OBD-II car |

A two-part snap-together housing prints without supports. Design files,
fabrication outputs, the bill of materials and assembly notes are in
[`hardware/`](hardware/).

## Which firmware?

| | Leaf TCU | OBD scanner |
|---|---|---|
| For | Nissan Leaf, 2013-2015 | Any car with CAN-based OBD-II (all US cars from 2008, most European cars from the mid-2000s) |
| Talks to | Home Assistant, over your home Wi-Fi | Your phone: its own Wi-Fi access point, and Bluetooth LE |
| Does | Start/stop climate, start charge, ~60 sensors, CAN recording | Read and clear codes, readiness monitors, freeze frame, live data, VIN; ELM327 emulation for apps |
| Built with | ESPHome | ESP-IDF via PlatformIO |
| Stays plugged in | Yes | While you are using it |
| Tested | On one 2015 Leaf, in daily use | Protocol code against a simulated vehicle (747 host-side checks) and a firmware build; not yet on a car. See its README |

Both flash over the XIAO's USB-C port, from the
[web installer](https://kk6axq.github.io/esp32-obd-dongle/) or from source,
and you can switch between them at any time.

### Leaf TCU in one paragraph

Nissan's own telematics for early Leafs went dark with the 2G/3G networks.
This firmware takes over the job locally: it listens on the EV-CAN, decodes
state of charge, charging and climate status and so on into Home Assistant
entities, and sends the same wake-and-command frames the original unit used
to pre-heat or pre-cool the car or to start a charge. The decoding and
command sequences come from the
[Open Vehicle Monitoring System](https://github.com/openvehicles/Open-Vehicle-Monitoring-System-3).
Details, setup and model-year notes: [`firmware/leaf-tcu/`](firmware/leaf-tcu/).

### OBD scanner in one paragraph

Plug it in, join the `OBD-Scanner-xxxx` Wi-Fi network on your phone, and a
page opens by itself (captive portal). Connect, press Scan, and you get stored, pending and
permanent trouble codes with descriptions, check-engine-light status,
readiness monitors, freeze-frame data, live sensor values, and a
clear-codes action. Alternatively, connect an OBD app over Bluetooth LE or
Wi-Fi and the dongle answers as an ELM327 adapter. Details:
[`firmware/obd-scanner/`](firmware/obd-scanner/).

## Getting started

```bash
git clone --recurse-submodules https://github.com/kk6axq/esp32-obd-dongle.git
```

1. Build a dongle: [`hardware/README.md`](hardware/README.md).
2. Flash a firmware. The quick way is the **[web installer](https://kk6axq.github.io/esp32-obd-dongle/)**:
   connect the dongle by USB-C and press a button (Chrome or Edge on a
   computer). Or build from source by following the firmware's README.
3. Plug it into the OBD-II port, usually under the dashboard on the
   driver's side.

## Good to know

This is a hobby project that connects a radio to a vehicle's internal network.
A few things follow from that, and are worth reading once:

- **It can transmit on the car's CAN bus.** The Leaf firmware sends only its
  wake and command frames, and only when asked. The OBD scanner's scan,
  live-data and clear functions send only standard diagnostic requests; its
  ELM327 interface (Bluetooth, TCP and the page's raw console), like any
  ELM327 adapter, sends whatever it is told to. Neither firmware transmits on
  its own initiative.
- **Whoever can reach the radio can use it.** For the Leaf firmware that
  means your Home Assistant and your Wi-Fi: keep the API key private. For the
  OBD scanner it means anyone within Bluetooth or Wi-Fi range while it is
  plugged in, as with most consumer OBD adapters; set an access-point
  password in its configuration if that matters to you, and unplug it when
  you are done.
- **It draws power with the car off.** The OBD port's supply pin is always
  live. A car in regular use will not notice; do not leave the dongle in a
  car that will sit for weeks.
- **Clearing codes** also resets the car's emissions readiness monitors,
  which take some driving to complete again. This matters before an
  inspection.
- **CAN only.** Older cars that use K-line or J1850 on the OBD port are not
  supported by the hardware.
- **Rev 1 hardware** has no input fuse of its own and has been built in small
  numbers. The firmware has seen one car (Leaf) or none yet (OBD scanner).
  Compatibility beyond that is expected in places and unproven everywhere.
- The radio module carries its own certifications, but the assembled dongle
  has not been through any automotive or EMC testing, and using it is at your
  own risk. Modifying a vehicle's electronics may have warranty or insurance
  implications where you live.

## Repository layout

```
hardware/
  pcb/              KiCad project, schematic PDF, fabrication outputs
  enclosure/        OpenSCAD housing and printable STLs
firmware/
  leaf-tcu/         ESPHome firmware for the Nissan Leaf
  obd-scanner/      ESP-IDF firmware: BLE ELM327 + web code scanner
flasher/            web installer page; built and published by GitHub Actions
docs/images/        renders used in the READMEs
LICENSES/           full licence texts
AGENTS.md           orientation for AI coding agents
```

## Licences

| Part | Licence |
|---|---|
| `hardware/`, documentation | [CC BY-SA 4.0](LICENSES/CC-BY-SA-4.0.txt) |
| `firmware/leaf-tcu/` | [GPL-3.0-or-later](LICENSES/GPL-3.0-or-later.txt) |
| `firmware/obd-scanner/` | [MIT](LICENSES/MIT.txt) |

The Leaf firmware is GPL because its CAN component builds on ESPHome's
GPL-licensed runtime; its vehicle logic is ported from OVMS (MIT), whose
copyright notice is reproduced in
[`firmware/leaf-tcu/NOTICE.md`](firmware/leaf-tcu/NOTICE.md). The board uses
symbols and footprints from Seeed Studio's CC BY-SA library, which sets the
hardware licence.

## Acknowledgements

- [Open Vehicle Monitoring System](https://www.openvehicles.com/) and the
  authors of its Nissan Leaf module, whose reverse-engineering work the Leaf
  firmware rests on.
- [ESPHome](https://esphome.io) and [ESP-IDF](https://github.com/espressif/esp-idf).
- Seeed Studio for the XIAO and its KiCad library.

Not affiliated with or endorsed by Nissan or any other vehicle manufacturer.
