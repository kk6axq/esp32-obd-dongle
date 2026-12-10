# OBD scanner firmware

Firmware for the OBD-II dongle (Seeed XIAO ESP32-C6 plus two TCAN330 CAN
transceivers) that turns it into a general-purpose scan tool:

- **Web scanner.** The dongle opens a Wi-Fi access point. Join it with a
  phone and a page pops up that reads and clears trouble codes, shows the
  freeze frame, readiness monitors and live data. No app, no internet.
- **ELM327 adapter.** OBD apps can use the dongle as an ELM327 over
  Bluetooth LE or over TCP on the access point.

Only CAN is wired on this board, so it works with vehicles that speak
OBD-II over CAN (ISO 15765-4): all US cars from model year 2008, EU petrol
cars from about 2001 and diesels from about 2004 that already use CAN, and
practically everything newer. Older K-line and J1850 vehicles are not
reachable with this hardware.

## Status

This firmware has been compiled and its protocol code tested on a PC
against a simulated vehicle. **It has not yet been run on the hardware or
on a car.** In detail:

| | |
|---|---|
| Verified by host tests (747 checks, `host_test/`) | ISO-TP segmentation and flow control in both directions, protocol detection and the listen-before-talk rules, OBD services 01/02/03/04/07/09/0A and their decoding, DTC formatting, ELM327 command handling and reply text for typical app sequences |
| Verified by building | The complete firmware builds for the ESP32-C6 without warnings (default configuration, passkey configuration, BLE/TCP disabled) |
| Verified in a desktop browser against `tools/mock_server.py` | The web page: connect, scan, clear, freeze frame, readiness, live data, console, settings, busy state, light and dark theme at phone width |
| Not verified | Anything on real hardware: TWAI driver behaviour (listen-only mode, single-shot transmission, recovery), Wi-Fi/BLE coexistence, BLE interoperability with specific apps, captive-portal pop-up on specific phones, behaviour on a real vehicle |

Treat the first runs on a car as testing. The section
[Behaviour on the bus](#behaviour-on-the-bus) describes what the firmware
does to stay out of the way.

## Build and flash

A prebuilt image can be installed from the browser with the
[web installer](https://kk6axq.github.io/esp32-obd-dongle/) (Chrome or Edge,
USB-C). To build it yourself:

The project is plain ESP-IDF (v5.3), built through PlatformIO:

```
pio run                 # build
pio run -t upload       # flash over USB-C
pio device monitor      # log output (USB serial)
```

The first build downloads the toolchain and takes a few minutes.

If the upload does not find the board: hold the **BOOT** button on the
XIAO, plug in the USB cable (or tap **RESET** while holding BOOT), then
release BOOT. The board is then in its ROM bootloader and shows up as a
serial port. Press RESET after flashing.

The dongle can stay plugged into the car while connected to USB, but note
that OBD pin 16 is always live: the dongle draws current from the car
battery whenever it is plugged in. Unplug it when the car is parked for
long.

`idf.py build` should work as well with ESP-IDF 5.3 installed (the
project has the usual `CMakeLists.txt` / `main/` / `sdkconfig.defaults`
layout), but only the PlatformIO build has been tried.

## Using it

### Web scanner

1. Plug the dongle into the OBD port and switch the ignition on. The LED
   flashes briefly every two seconds.
2. On the phone, join the Wi-Fi network `OBD-Scanner-XXXX`. The phone
   should offer to "sign in" and show the scanner page. If it does not,
   open `http://192.168.4.1/` in a browser. (Some phones insist on mobile
   data when a Wi-Fi network has no internet; tell the phone to stay
   connected.)
3. **Connect to vehicle**, then **Scan**.

**Clear codes** sends OBD service 04. That erases stored and pending codes
and the freeze frame, and resets the readiness monitors; the page explains
this and asks for confirmation. Do it with the engine off and the ignition
on.

**Save report** downloads the scan as a text or JSON file. The small
browser window that phones show for captive portals often cannot download
files; open `http://192.168.4.1/` in the normal browser for that.

Code descriptions are built into the page for about 690 generic codes
(SAE-defined P0xxx, P2xxx and U0xxx). They are short paraphrases, not the
official wording. Manufacturer-specific codes (P1xxx and so on) are shown
as such and not interpreted, because the same number means different
things on different makes.

### OBD apps over Bluetooth LE

Choose a **Bluetooth LE** (sometimes "Bluetooth 4.0" or "BLE") ELM327
adapter in the app and pick the device named `OBDII`. Do not pair it in
the phone's Bluetooth settings first; apps connect directly. The ESP32-C6
has no Bluetooth Classic, so the "Bluetooth" (non-LE) adapter option of
Android apps will not find it.

The GATT layout is the one common BLE OBD adapters use: service `FFF0`,
notifications on `FFF1`, writes to `FFF2`. The Nordic UART Service is
offered in parallel for apps that want that.

### OBD apps over Wi-Fi

Join the access point and configure the app for a Wi-Fi ELM327 at
**192.168.4.1, port 35000**. (Clone adapters use 192.168.0.10; the port is
the same.)

### Sharing the bus

The web page and the two ELM327 transports share one CAN controller. An
app that is actively polling has priority: while it does, the web page
shows "bus in use" and waits. It takes over again about three seconds
after the app stops or disconnects.

### Status LED

| LED | Meaning |
|---|---|
| Short flash every 2 s | Running, nobody connected |
| On | A phone is on the Wi-Fi, or an app is connected over BLE/TCP |
| Flicker | Frames are being sent or received on the CAN bus |

## Configuration

All options are in [`main/config.h`](main/config.h). Change them there, or
override them from `platformio.ini`:

```ini
build_flags =
    '-DOBD_AP_PASSWORD="correct horse"'
    -DOBD_AP_CHANNEL=11
```

| Option | Default | |
|---|---|---|
| `OBD_AP_SSID_PREFIX` | `"OBD-Scanner"` | SSID is the prefix plus `-XXXX` from the MAC address |
| `OBD_AP_PASSWORD` | `""` | WPA2 password (8 to 63 characters); empty means an open network |
| `OBD_AP_CHANNEL` | `6` | Wi-Fi channel, 1 to 13 |
| `OBD_AP_MAX_CLIENTS` | `4` | Simultaneous Wi-Fi clients |
| `OBD_BLE_ENABLE` | `1` | Bluetooth LE ELM327 |
| `OBD_BLE_NAME` | `"OBDII"` | Advertised name |
| `OBD_BLE_PASSKEY` | `0` | Six-digit passkey; makes the BLE serial port require a paired, encrypted link. Most OBD apps cannot connect in that mode |
| `OBD_TCP_ENABLE` | `1` | ELM327 on TCP |
| `OBD_TCP_PORT` | `35000` | |
| `OBD_DEFAULT_BUS` | `0` | `0` = OBD pins 6/14, `1` = OBD pins 13/12. Can be changed on the web page; the choice is stored |
| `OBD_ANTENNA_EXTERNAL` | `0` | `1` selects the XIAO's U.FL connector instead of the ceramic antenna |
| `OBD_ELM_VOLTAGE` | `"12.0V"` | Reply to `ATRV`; see limitations |

About the open network default: with no password, anyone within Wi-Fi
range of the car can open the page while the dongle is plugged in, read
codes and clear them. The same is true of the BLE port, as it is for
every ELM327 clone. A scan tool that is plugged in for a few minutes makes
this a small exposure; if the dongle stays in the car, set a password and
consider `OBD_BLE_ENABLE=0`. With a password set, phones may not show the
captive-portal page automatically until the password has been entered once.

## HTTP API

The page uses a small JSON API, which is also usable from scripts.
`GET` requests never cause traffic on the vehicle bus; everything that
transmits is a `POST`.

Errors have the form `{"error": "<code>", "message": "<text>"}`:

| Status | `error` | Meaning |
|---|---|---|
| 400 | `bad_request` | Malformed parameters |
| 409 | `busy` | The bus is in use by an ELM327 client; `owner` is `"ble"` or `"tcp"` |
| 503 | `not_connected` | No protocol detected yet; call `/api/connect` |
| 503 | `no_response` | The vehicle did not answer |
| 503 | `bus_error` | Frames are no longer acknowledged (ignition off, unplugged) |

### `GET /api/status`

```json
{
  "firmware": "0.1.0",
  "ssid": "OBD-Scanner-3F9A",
  "bus": { "selected": "obd", "in_use_by": null },
  "clients": { "ble": false, "tcp": false, "wifi": 1 },
  "elm327": { "ble_name": "OBDII", "tcp_port": 35000 },
  "vehicle": null
}
```

`bus.selected` is `"obd"` (pins 6/14) or `"alt"` (pins 13/12).
`bus.in_use_by` is `null`, `"ble"` or `"tcp"`. Once connected, `vehicle` is:

```json
{
  "protocol": "ISO 15765-4 (CAN 11/500)",
  "protocol_id": 6,
  "vin": "1G1JC5444R7252367",
  "ecus": [
    { "id": "7E8", "name": "ECM-EngineControl", "calibration": "JMB*36761500" },
    { "id": "7E9" }
  ],
  "pids": [
    { "pid": "0C", "name": "Engine speed", "unit": "rpm", "decimals": 0 }
  ]
}
```

`protocol_id` uses the ELM327 numbering (6 to 9). `vin` is `null` if the
vehicle does not report one. `name` and `calibration` appear when the ECU
supports service 09 PIDs 0A and 04. `pids` lists the live values the
vehicle supports and the firmware can decode.

### `POST /api/connect`

Detects the protocol, then reads the supported PIDs, VIN, calibration IDs
and ECU names. Returns the same object as `/api/status`. Takes up to about
two seconds.

### `POST /api/scan`

```json
{
  "mil": true,
  "dtc_count": 4,
  "ecus": [
    { "ecu": "7E8", "mil": true, "dtc_count": 3, "ignition": "spark",
      "monitors": [ { "name": "Catalyst", "complete": true } ] }
  ],
  "stored":    [ { "code": "P0301", "ecu": "7E8" } ],
  "pending":   [],
  "permanent": null,
  "freeze_frame": {
    "dtc": "P0301", "ecu": "7E8",
    "values": [ { "pid": "0C", "name": "Engine speed", "unit": "rpm", "decimals": 0, "value": 750 } ]
  }
}
```

`stored`, `pending` and `permanent` come from services 03, 07 and 0A. A
list is `null` when no ECU answered that service (0A does not exist on
older vehicles). `freeze_frame` is `null` when none is stored. `dtc_count`
is the number the ECUs report in service 01 PID 01.

### `POST /api/live?pids=0C,0D,05`

Reads up to eight PIDs from the `pids` list of the vehicle object.

```json
{ "values": [ { "pid": "0C", "value": 1726, "ecu": "7E8" }, { "pid": "5C", "value": null } ] }
```

### `POST /api/clear?confirm=yes`

Sends service 04. Without `confirm=yes` the request is rejected.

```json
{ "ok": false, "results": [
  { "ecu": "7E8", "ok": true },
  { "ecu": "7E9", "ok": false, "nrc": "22", "reason": "conditions not correct" } ] }
```

### `POST /api/settings?bus=obd|alt`

Selects the CAN transceiver and stores the choice. Returns the status object.

### `POST /api/console`

Body: one ELM327 command line as plain text (at most 300 characters).
Returns the interpreter's reply as `text/plain`, with carriage returns and
the `>` prompt as an ELM327 would send them. Commands that run until
interrupted (`ATMA`) stop after 1.5 seconds.

### Everything else

Any other `GET` is answered with a redirect to `http://192.168.4.1/`. Together
with a DNS server that resolves every name to the dongle, this is what
makes phones show the page after joining the network.

## ELM327 emulation

The interpreter identifies as `ELM327 v1.5` and implements the CAN
protocols:

| No. | Protocol |
|---|---|
| 0 | Automatic (searches 6, 7, 8, 9 in that order) |
| 6 | ISO 15765-4 CAN, 11-bit ID, 500 kbit/s |
| 7 | ISO 15765-4 CAN, 29-bit ID, 500 kbit/s |
| 8 | ISO 15765-4 CAN, 11-bit ID, 250 kbit/s |
| 9 | ISO 15765-4 CAN, 29-bit ID, 250 kbit/s |

Protocols 1 to 5 and A to C can be selected, but requests then answer
`UNABLE TO CONNECT` (with `ATSPAx` the search falls back to the CAN
protocols).

| Command | |
|---|---|
| `ATZ`, `ATWS`, `ATD` | Reset / restore defaults |
| `ATI`, `AT@1` | Version and device description |
| `ATE0/1`, `ATL0/1`, `ATS0/1`, `ATH0/1`, `ATD0/1` | Echo, line feeds, spaces, headers, DLC display |
| `ATSPh`, `ATSPAh`, `ATTPh`, `ATTPAh` | Select protocol (not stored across power cycles) |
| `ATDP`, `ATDPN` | Describe protocol |
| `ATSH xxx`, `ATSH xxyyzz`, `ATSH wwxxyyzz` | Request header: 11-bit, 29-bit with the priority from `ATCP`, full 29-bit |
| `ATCP hh` | Priority bits of 29-bit IDs (default 18) |
| `ATCRA [id]`, `ATAR` | Receive address (`X` digits match anything); without argument or with `ATAR`, back to the default |
| `ATCF id`, `ATCM mask` | Receive filter and mask |
| `ATCAF0/1` | Automatic formatting. With `0`, the bytes typed are sent as one frame and whole frames are shown |
| `ATCFC0/1` | Automatic flow control |
| `ATFCSH id`, `ATFCSD bytes`, `ATFCSM 0/1/2` | Custom flow control frames |
| `ATST hh`, `ATAT0/1/2` | Response timeout (4 ms units) and adaptive timing |
| `ATR0/1`, `ATV0/1` | Responses on/off, variable DLC |
| `ATMA` | Monitor all frames until a character is received |
| `ATCSM0/1` | Silent monitoring (default on: `ATMA` does not acknowledge frames) |
| `ATRV` | Returns the fixed `OBD_ELM_VOLTAGE` string |
| `ATM0/1`, `ATAL`, `ATNL`, `ATLP`, `ATPC`, `ATBI`, `ATKW0/1`, `ATIB..`, `ATSS`, `ATSW..`, `ATFE`, `ATCV..`, `ATCEA` | Accepted, no effect |
| *hex digits* | OBD request. An odd trailing digit is the number of responses to wait for (`010C1`). More than 7 bytes are sent as a multi-frame message (up to 128 bytes) |
| *empty line* | Repeat the last command |

Anything else answers `?`. Messages: `SEARCHING...`, `NO DATA`,
`CAN ERROR` (request not acknowledged, or the bus runs at another bit
rate), `UNABLE TO CONNECT`, `STOPPED`, `BUFFER FULL`, and `BUS BUSY` when
another client holds the CAN bus for longer than 2.5 seconds.

Known differences from a real ELM327:

- `ATRV` does not measure anything.
- Nothing is stored in non-volatile memory; every connection starts from
  the defaults. Programmable parameters (`ATPP`) do not exist.
- Adaptive timing is a simple scheme of its own (a multiple of the slowest
  recent response), not the chip's algorithm.
- `ATCEA hh` (extended addressing), `ATMR`, `ATMT`, the J1939 commands and
  everything specific to non-CAN protocols answer `?`.
- With a physical request header (`ATSH 7E0`), flow control goes to that
  header. With the functional header it goes to the responder's ID minus 8
  (11-bit) or with source and target swapped (29-bit).

## Behaviour on the bus

- After power-up the CAN controller is off. It is started when a client
  first asks for something and stopped again after five seconds without
  use. A dongle that is just plugged in does not take part in the bus.
- Before the first transmission at a bit rate the controller listens
  without acknowledging. If it sees traffic that does not decode, the bit
  rate is wrong and nothing is sent. If it sees valid frames, the rate is
  right. If the bus is silent (normal behind a gateway), one probe is sent
  in single-shot mode, without retransmission; if it is not acknowledged
  the rate is abandoned.
- A request that is not acknowledged closes the controller, which also
  clears error-passive and bus-off states. The next request starts again
  with listening.
- The web scanner sends only functional OBD requests (ID `7DF` or
  `18DB33F1`) for services 01, 02, 03, 04, 07, 09 and 0A, plus flow
  control. The console and the ELM327 transports send what the client
  asks for.
- Every bus operation is bounded in time, and all buffers have fixed
  sizes; oversized input is rejected or truncated.
- The board has no bus termination, which is correct for plugging into a
  car. On a bench with a single other node, add 120 ohm termination.

## Architecture

```
components/obdcore/     platform-independent C, no ESP-IDF headers
  can_hal.h             the functions the code needs from a CAN controller
  canlink.c             listen-before-talk, single-shot rule, recovery
  isotp.c               ISO 15765-2 transactions (request, collect responses)
  obd.c obd_pids.c      protocol detection, OBD services, PID decoding
  dtc.c                 trouble code formatting
  elm327.c              ELM327 command interpreter, byte stream in and out
main/                   ESP-IDF application
  config.h              user configuration
  can_twai.c            can_hal on the TWAI driver
  bus.c                 who may use the CAN bus when
  ble_serial.c          NimBLE GATT serial port -> elm327
  tcp_serial.c          TCP port 35000 -> elm327
  http_server.c         page, JSON API, captive-portal redirects
  dns_server.c          captive-portal DNS
  wifi_ap.c board.c settings.c main.c
web/index.html          the scanner page, embedded into the firmware as is
host_test/              tests for obdcore on a simulated CAN bus
tools/mock_server.py    the API with a fake vehicle, for working on the page
```

Each client of the bus (web scanner, BLE, TCP, web console) has its own
protocol state and runs one blocking operation at a time under the bus
lock in `bus.c`.

### Host tests

```
cd host_test && make
```

Builds the core with the host compiler (address and undefined-behaviour
sanitizers on) against `sim_bus.c`, a simulated bus with scripted ECUs and
virtual time, and runs the tests.

### Working on the page

```
python3 tools/mock_server.py          # then open http://localhost:8080/
python3 tools/mock_server.py --help   # --clean, --no-car, --busy ble, ...
```

## Limitations

- CAN only; see the top of this page.
- Emission-related OBD-II data only. Manufacturer diagnostics (ABS,
  airbag, body modules) need manufacturer-specific protocols that the web
  scanner does not speak; apps that implement them on top of an ELM327 may
  work through the BLE/TCP port.
- Live data is limited to PIDs with a single numeric value that the
  firmware has a formula for (about 50); one request per PID, so the
  update rate drops as more values are selected.
- Only freeze frame 0 is read, and only values with a known decoder.
- No battery voltage measurement (`ATRV` returns a constant).
- The captive-portal pop-up relies on DNS and HTTP redirects. DHCP option
  114 is not sent (not available in ESP-IDF 5.3).
- No OTA update and no sleep mode. The dongle draws power as long as it
  is plugged in.
- One client per transport: one BLE connection, one TCP connection (a new
  TCP connection replaces the old one).

## License

MIT. Each source file carries an SPDX header; the license text is in the
repository root.
