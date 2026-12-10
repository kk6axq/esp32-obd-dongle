# Leaf TCU firmware (ESPHome)

Turns the dongle into a Wi-Fi replacement for the telematics unit of a
Nissan Leaf: it listens on the EV-CAN, publishes battery, charging and climate
state to Home Assistant, and can start or stop climate control and start a
charge.

Developed on and tested with one car: a 2015 Leaf (AZE0, 24 kWh, US market).
See [Other model years](#other-model-years) before using it on anything else.

## What you get in Home Assistant

- **Buttons:** Start Climate, Stop Climate, Start Charge.
- **Battery:** SOC (dash, LBC and GID-based), GIDs, SOH, capacity bars, pack
  voltage / current / power, battery temperature, power limits.
- **Charging:** plugged in, charging, charge state and type, charge power,
  line voltage and current, time-to-full estimates.
- **Climate:** on, heating, cooling, setpoint, fan speed, vent mode, cabin and
  ambient temperature.
- **Driving:** speed, motor rpm, estimated motor power, motor and inverter
  temperature.
- **Diagnostics:** frames per second, unique IDs, dropped frames, bus errors,
  bus state, "Leaf Car Awake", "Leaf Last Seen".

The decoding is listed frame by frame in
[`docs/leaf-ev-can-ids.md`](docs/leaf-ev-can-ids.md); the command sequences
are in [`docs/leaf-commands.md`](docs/leaf-commands.md).

## Install

**Prebuilt:** open the [web installer](https://kk6axq.github.io/esp32-obd-dongle/)
in Chrome or Edge, connect the dongle by USB-C, install "Leaf TCU" and enter
your Wi-Fi details when asked. Home Assistant then discovers the device. The
prebuilt image (`leaf-tcu.factory.yaml`) has no passwords compiled in: Home
Assistant generates the API encryption key when you add it, over-the-air
updates are not password-protected, and there is no fallback access point,
so Wi-Fi can only be changed over USB from the installer page.

**From source,** with your own keys and passwords. Needs ESPHome 2025.7 or newer (built and run with 2025.7.5).

```bash
cd firmware/leaf-tcu
python3 -m venv .venv && .venv/bin/pip install esphome==2025.7.5   # or use an existing install
cp secrets.yaml.example secrets.yaml                               # then edit it
.venv/bin/esphome run leaf-tcu.yaml                                # first flash over USB-C
```

After the first flash the dongle can be updated over Wi-Fi with the same
command. Add it to Home Assistant through the ESPHome integration, using the
API key from your `secrets.yaml`.

If the USB port does not show up, hold the XIAO's BOOT button while plugging
in the cable.

To put several dongles on one network, give each its own `name:` in the
`substitutions:` block.

## Layout

```
leaf-tcu.yaml                 main config for building yourself: Wi-Fi, API, OTA from secrets.yaml
leaf-tcu.factory.yaml         same firmware without secrets, for the web installer
packages/
  base.yaml                   boot blink, web server, logging, LED
  board_xiao_c6.yaml          ESP32-C6, LED, antenna switch, clock
  can_ev.yaml                 EV-CAN (esp32_twai), bus statistics, can_send action
  leaf_telemetry.yaml         frame decoding -> sensors
  leaf_commands.yaml          climate / charge buttons and their TX sequences
  leaf_persist.yaml           last-known state across reboots, "Leaf Last Seen"
components/esp32_twai/        canbus platform: listen-only mode, RX task, UDP stream
tools/can_udp_recorder.py     PC side: candump log, vcan bridge, frame injection
docs/                         pin map, CAN ID table, command reference
```

## How it behaves

**In the car.** The dongle is powered from OBD pin 16, which is live with the
car off, and talks on OBD pins 13/12 (EV-CAN, 500 kbit/s). The CAN controller
runs in normal mode, like the TCU it stands in for: it acknowledges frames and
transmits when a button is pressed. It transmits nothing otherwise.

**Commands.** Each button sends the wake pair (`0x679`, `0x5C0`) followed by
`0x56E` with one command byte, repeated 24 times at 100 ms, as OVMS does for
2013-2015 cars. Start Climate and Start Charge share a 30 s rate limit; Stop
Climate is exempt so a running session can always be cancelled. The car
decides between heating and cooling from its own setpoint.

**Parked.** The EV-CAN sleeps when the car is off and not charging, and the
wake pair alone does not make it report (the VCM blinks the charge lights and
goes back to sleep). Home Assistant therefore works from the last-known
state: key values are kept in flash and republished after a reboot, and
"Leaf Last Seen" says how old they are. Plugging in, charging and climate
runs wake the bus, so those arrive live.

**Away from home.** Wi-Fi only; there is no cellular link. Out of range the
dongle keeps decoding and reports the current state when it reconnects. The
reboot-on-disconnect timers are disabled so it does not restart every
15 minutes on the road.

**LED.** Three flashes at boot, then lit while the EV-CAN is awake.

## Recording the bus

`esp32_twai` batches every frame into UDP packets. On a PC:

```bash
# candump-format log plus a live summary
tools/can_udp_recorder.py --esp leaf-tcu.local --out drive1.log

# mirror onto a virtual SocketCAN interface for candump / cansniffer / SavvyCAN
sudo ip link add dev vcan0 type vcan && sudo ip link set up vcan0
tools/can_udp_recorder.py --esp leaf-tcu.local --out drive1.log --vcan vcan0

# inject one frame (refused while the controller is in listen-only mode)
tools/can_udp_recorder.py --esp leaf-tcu.local --send 56E#0000
```

The log loads into SavvyCAN, `canplayer` and python-can. For a bus you only
want to watch, set `listen_only: true` in `packages/can_ev.yaml`; the
controller then never drives the bus, not even to acknowledge.

## Limitations and things to know

- **One car tested.** Telemetry was checked against the dash on a full pack
  (395.5 V, 100 %, 231 GIDs, SOH 81 %); Start Climate was verified on the
  car. Stop Climate and Start Charge use the same mechanism with a different
  command byte and have had less exercise.
- **The original TCU was removed** from the test car. With the TCU still
  fitted the commands should behave as they do for OVMS, which leaves it in
  place, but that combination is untested here.
- **No charge stop.** OVMS stops a charge by rewriting live `0x1DB` battery
  frames on the bus. That is deliberately not ported.
- **"Plugged In" is relay state**, not a plug sensor: a car waiting on a
  charge timer can read as unplugged.
- **Not on the EV-CAN:** 12 V battery voltage, odometer, gear, door locks.
  These live on the Car-CAN, which the second transceiver can reach but this
  firmware does not use yet.
- **Standby draw.** The dongle stays powered and on Wi-Fi while the car is
  parked. A car that is driven or charged most days will not notice; one that
  sits for weeks could have its 12 V battery run down, so unplug it for long
  storage.
- **Anyone with access to your Home Assistant or the device API can start
  the climate or a charge.** Keep the API key and OTA password private, and
  do not expose the device's web server beyond your LAN. The UDP port accepts
  frame-injection packets from the local network without authentication;
  set `udp_port: 0` in `packages/can_ev.yaml` to turn it off if your network is
  shared.
- **No real-time clock.** Time comes from Home Assistant. After a reboot away
  from home, "Leaf Last Seen" is not updated until the dongle is back online.

## Other model years

The frame IDs and command path are chosen for 2013-2015 cars. From the OVMS
source:

| Model year | Wake | Command frame |
|---|---|---|
| 2011-2012 (ZE0) | `0x68C` plus a 12 V pulse on the TCU's activation line | `0x56E` on EV-CAN |
| 2013-2015 (AZE0) | `0x679` + `0x5C0` on EV-CAN | `0x56E` on EV-CAN, 1 byte |
| 2016 and later | `0x68C`-based sequence on Car-CAN | `0x56E` on **Car-CAN**, 4 bytes |

A 2011-2012 car needs the activation line, which the dongle cannot drive from
the OBD port. A 2016 or later car needs the commands sent on the Car-CAN (the
second transceiver, GPIO0/GPIO1), which means adding a second `esp32_twai`
instance; the component currently drives one controller. Telemetry differs in
places too (30 kWh packs, and the 2018+ ZE1 has its own decode paths in OVMS). `docs/leaf-commands.md` has the
details for anyone who wants to add these.

## Licence and credits

GPL-3.0-or-later. The decoding and command sequences are ported from the
[Open Vehicle Monitoring System](https://github.com/openvehicles/Open-Vehicle-Monitoring-System-3)
(MIT), and the CAN component builds on [ESPHome](https://esphome.io)
(GPLv3). See [`NOTICE.md`](NOTICE.md).
