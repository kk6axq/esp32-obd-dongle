# Nissan Leaf EV-CAN IDs decoded by OVMS

Source: `vehicle_nissanleaf.cpp` from openvehicles/Open-Vehicle-Monitoring-System-3 (master),
function `OvmsVehicleNissanLeaf::IncomingFrameCan1()` (OVMS calls EV-CAN "can1"), lines 1093-1959.
Charger state handling: `vehicle_nissanleaf_charger_status()`, lines 489-622.
Implementation: `packages/leaf_telemetry.yaml`. Target: 2015 Leaf (AZE0, 24 kWh).

Notation: `d[n]` is payload byte n, `>>`/`<<` shifts, `&` mask. Periods are only given where the
OVMS source states them; OVMS states a period only for 0x1DB (it integrates energy assuming 10 ms).

## Frame table

| ID | Period | Sender / content | Layout (as OVMS decodes it) | OVMS lines | Implemented |
|---|---|---|---|---|---|
| 0x1D4 | n/a | VCM, extra charge status | `d[6]>>7 == 0` while charging in progress means charging was interrupted | 1099-1106 | Yes |
| 0x1DA | n/a | Inverter: motor torque and rpm | torque = 11-bit signed `(d[2]&0x07)<<8 \| d[3]`, sign bit `d[2]&0x04`, /2 (OVMS calls the scale a guess). rpm = `d[4]<<8 \| d[5]`, sign flag `d[4]&0x40`, /2. Power kW = rpm * torque * 0.10472 / 1000 | 1107-1131 | Yes (rpm, estimated motor power) |
| 0x1DB | 10 ms (implied by OVMS energy integration) | LBC: pack current, pack voltage, dash SOC | I = 11-bit two's complement `d[0]<<3 \| (d[1]&0xE0)>>5`, sign bit 0x400, A = -raw/2 (discharge positive). V = 10-bit `d[2]<<2 \| (d[3]&0xC0)>>6`, V = raw/2. P kW = V*I/1000. Dash SOC % = `d[4]&0x7F` (0x7F invalid, always 0 on ZE1) | 1132-1230 | Yes. MITM stop-charge rewrite (transmits) and ZE1 CHAdeMO detection not ported |
| 0x1DC | n/a | LBC: battery power limits | discharge kW = `(d[0]<<2 \| d[1]>>6)/4`; regen kW = `((d[1]&0x3F)<<2 \| d[2]>>4)/4`; max charge kW = `((d[2]&0x0F)<<6 \| d[3]>>2)/10` | 1231-1239 | Yes |
| 0x284 | n/a | ABS: vehicle speed | km/h = `(d[4]<<8 \| d[5]) / 98` (divisor `xnl.speeddivisor`, default 98, approximates GPS speed) | 1240-1263 | Yes |
| 0x380 | n/a | ZE0 (2011-2012) charger | AC relay `d[4]&0x40`, QC relay `d[4]&0x20`, max power W = `((d[2]&1)<<8 \| d[3])*100`, AC V = `(((d[5]&7)<<8 \| (d[6]&0xFC))>>2)*0.5+70` | 1264-1303 | No: ZE0 only, AZE0 sends 0x390 |
| 0x390 | n/a | AZE0 (2013-2017) on-board charger | charge W = `((d[0]&1)<<8 \| d[1])*100`; max W = `((d[5]&1)<<8 \| d[6])*100`; AC relay `d[3]&0x20`; QC relay `d[4]&0x40`; V2X `d[0]>>4 == 9`; AC line V = `((d[3]>>3)&3)*110`; status = `(d[5]>>1)&0x3F`: 0x01 idle (or QC / V2X if QC relay), 0x02 finished, 0x04 charging (interrupted if line V = 0), 0x08/0x09 idle, 0x0C plugged in, timer wait | 1304-1395 | Yes |
| 0x50A | n/a | VCM: battery heater request granted | `d[6]&0x20` (model year 2013+) | 1396-1403 | Yes |
| 0x54A | n/a | HVAC: cabin setpoint | degC = `d[4]/2` (integer division in OVMS), only updated while heating or cooling | 1404-1413 | Yes |
| 0x54B | n/a | HVAC: fan, vents, intake, heat/cool state | fan % = `((d[4]&0x38)>>3)/7*100`; vent `d[2]`: 0x80 off, 0x88 face, 0x90 face+feet, 0x98 feet, 0xA0 windscreen+feet, 0xA8 windscreen; intake `d[3]`: 0x09 recirc, 0x12 fresh, 0x92 defrost. 2013-2015: cooling = `d[1]` in {0x78,0x79,0x76}, heating = `d[1]&1`, on = `d[0]==0x10`, HVAC on = on && fan != 0 && !really_off (0x54C), remote heat `d[1]==0x4B`, remote cool `d[1]==0x71`, fan only = `d[1]` in {0x48,0x46} && fan != 0 | 1414-1552 | Yes, 2013-2015 branch. Pre-2013 and 2016+ branches are in YAML comments |
| 0x54C | n/a | HVAC: ambient temp, climate really off | ambient degC = `d[6]/2 - 40` (0xFF invalid); really off = `d[5]` is 0x00 or 0xF8 | 1553-1567 | Yes |
| 0x54F | n/a | HVAC: cabin temperature | AZE0: degC = `5/9*(d[0]-32) + xnl.cabintempoffset` (skip `d[0]==20`; OVMS says it may read about 6 degC off). ZE1: `d[0]/2 - 40` | 1568-1593 | Yes, AZE0 formula with offset 0 |
| 0x55A | n/a | Inverter: motor and inverter temp | motor degC = `5/9*(d[1]-32)`, inverter degC = `5/9*(d[2]-32)` (OVMS: "guesses in Fahrenheit?") | 1594-1602 | Yes |
| 0x55B | n/a | LBC: precise SOC | % = `(d[0]<<2 \| d[1]>>6)/10` (0x3FF invalid; never reaches 0 or 100) | 1603-1614 | Yes |
| 0x59E | n/a | Quick-charge capacity (per Dala DBC); ZE1 dash SOC | ZE1: dash SOC % = `d[7]/2`. 24 kWh capacity decode `(d[2]<<4 \| d[3]>>4)*80 Wh` is commented out in OVMS as wrong | 1615-1665 | No: only active decode is ZE1 |
| 0x5BC | n/a | LBC: GIDs, SOH, bars, limit reason, charge times | GIDs = `d[0]<<2 \| (d[1]&0xC0)>>6` (1023 invalid), mux `(d[5]&0x10)>>4`: 0 remaining, 1 max (30 kWh+ only). kWh = GIDs*80/1000. New-car SOC = GIDs*100/281. SOH = `(d[4]>>1)&0xF7`. Bars mux `d[4]&1` (1 capacity, 0 charge); AZE0/ZE1 bars = map15to12[`d[2]>>4`], ZE0 = `d[2]&0x0F`. Limit reason `d[5]>>5`: 0 normal, 1 capacity drop, 2 malfunction, 3 high temp, 4 low temp. Charge-time mux = `(d[5]<<3 \| d[6]>>5)&0x1F`, value = `(d[6]<<8 \| d[7])&0x1FFF` minutes (0x1FFF invalid); see notes | 1666-1881 | Yes. ZE0 full-capacity decode and ZE1 charge-time mapping are in YAML comments |
| 0x5BF | n/a | ZE0 charger / J1772 pilot | `d[4]` state (0xB0 QC, 0x60 L2, 0x40 finished, 0x30 timer, 0x28 idle, 0x18/0x70 plug); J1772 limit A = `d[2]/5` | 1882-1936 | No: ZE0 only |
| 0x5C0 | n/a | LBC: battery temperature and heater | when `d[0]>>6 == 1`: degC = `d[2]/2 - 40` (integer division). If `d[4]` non-zero: heater present `d[4]&1`, heat requested `d[1]&1` | 1937-1954 | Yes |
| 0x679 | event | VCM wake-up on J1772 plug-in | presence only; OVMS logs it | 1955-1957 | Yes (log line only) |

The package also has a catch-all handler (`can_id: 0`, `can_id_mask: 0`). It records the time of the
last frame, which drives the "Leaf Car Awake" sensor. That logic is not from OVMS.

## Charge-time multiplexer in 0x5BC

OVMS works out the battery type the first time a valid value arrives. Mux 21 means type 2 and mux 9
means type 1. Values are dropped until the type is known.

| Mux | Type 1 (early ZE0) | Type 2, non-ZE1 (late ZE0, AZE0) |
|---|---|---|
| 0 | quick charge (no unit in OVMS) | quick charge |
| 5 | | 100 %, 6.6 kW |
| 8 | | 100 %, 200 V |
| 9 | 100 %, 200 V | |
| 10 | 80 %, 200 V | |
| 11 | | 100 %, 100 V |
| 17 | 100 %, 100 V | |
| 18 | 80 %, 100 V | 80 %, 6.6 kW |
| 21 | | 80 %, 200 V |
| 24 | | 80 %, 100 V |

The OVMS source says that type-2 24 and 30 kWh cars built from mid-2015 (US, Japan) or 2016 (UK)
always send 0x1FFF for the 80 % values, because Nissan removed long-life mode. On such a car mux 21
never carries a valid value, so the auto-detect may never pick type 2. The package keeps the OVMS
behaviour. If no charge-time sensors ever appear, set the `leaf_g_battery_type` global's initial
value to 2.

## Wish-list signals not available from EV-CAN broadcast frames

- **12 V battery voltage.** OVMS reads it from the OVMS module's own ADC, not from CAN. OVMS gets
  the 12 V current only through UDS polling of 0x797/0x79A. Left out.
- **Odometer.** OVMS decodes it from Car-CAN 0x5C5 (`IncomingFrameCan2`), not EV-CAN. Left out.
- **Car on / ready, gear, door locks, range, TPMS.** All come from Car-CAN frames in
  `IncomingFrameCan2`. Left out.
- **Charge port door.** OVMS only ever sets it to true on EV-CAN, inside the charger-status helper.
  The comments point to Car-CAN 0x35D for the real signal. Left out to avoid a sensor that never
  clears.
- **Charged kWh, trip energy.** OVMS integrates 0x1DB power in software. This is derived state,
  not a frame decode, so it is left out. Home Assistant can integrate "Leaf Pack Power" instead.
- **V2X current, power and limit.** OVMS derives them from pack voltage and current. Only the V2X
  active flag is exposed; the pack sensors already carry the values.
- **Cell voltages, pack Ah, precise SOH, hx.** These come only from UDS polling of the LBC
  (0x79B/0x7BB), which is out of scope.
- **Plugged-in state.** OVMS has no true plug-detect on AZE0 EV-CAN. "Leaf Plugged In" is the OVMS
  charge-pilot flag, which follows the AC or CHAdeMO relay. It can read false while plugged in
  and waiting on a timer. OVMS then reports "stopped", not "timerwait", because "timerwait"
  needs the pilot flag. The raw status in "Leaf AC Charger Status Code" is 12 (0x0C) in that
  case and is the more reliable plug-and-timer indicator.
