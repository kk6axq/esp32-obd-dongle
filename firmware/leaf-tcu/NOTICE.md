# Notices for firmware/leaf-tcu

This firmware is licensed GPL-3.0-or-later (`LICENSES/GPL-3.0-or-later.txt`).
It builds on two upstream projects.

## Open Vehicle Monitoring System v3 (MIT)

The frame decoding in `packages/leaf_telemetry.yaml`, the command sequences in
`packages/leaf_commands.yaml`, and the reference notes in
`docs/leaf-commands.md` and `docs/leaf-ev-can-ids.md` are ported or
transcribed from the Nissan Leaf vehicle module of OVMS v3:

<https://github.com/openvehicles/Open-Vehicle-Monitoring-System-3>
`vehicle/OVMS.V3/components/vehicle_nissanleaf/src/vehicle_nissanleaf.cpp` and `.h`

Those files carry this notice, which applies to the ported portions:

```
Project:       Open Vehicle Monitor System
Date:          30th September 2017

(C) 2011       Michael Stegen / Stegen Electronics
(C) 2011-2017  Mark Webb-Johnson
(C) 2011       Sonny Chen @ EPRO/DX
(C) 2017       Tom Parker

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

The OVMS project as a whole is MIT licensed, Copyright (c) 2011-2017 Open
Vehicles. Line references such as "OVMS L1132" or "cpp:2857" in this
directory point into the upstream file as it was on the master branch when
the port was made (October 2026); they will drift as upstream changes.

## ESPHome (GPLv3 for C++ runtime code, MIT for the rest)

`components/esp32_twai/` is an ESPHome `canbus` platform. It follows the
structure of ESPHome's stock `esp32_can` platform and links against the
ESPHome runtime, whose C++ code is GPLv3 (Copyright (c) 2019 ESPHome).
That is why this directory as a whole is GPL-3.0-or-later.

<https://github.com/esphome/esphome>

A compiled firmware image also contains ESP-IDF (Apache-2.0) and the
libraries ESPHome pulls in; their licences apply to those parts.
