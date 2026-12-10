# Nissan Leaf remote commands as sent by OVMS

Scope: wake-up, climate start/stop, charge start/stop as implemented by the
Open Vehicle Monitoring System v3 Nissan Leaf module, transcribed for a
2015 Leaf (AZE0) where an ESP32 replaces the TCU on EV-CAN.

Sources (read-only copies, `openvehicles/Open-Vehicle-Monitoring-System-3`, master):

- `vehicle_nissanleaf.cpp`, cited below as `cpp:NNNN`
- `vehicle_nissanleaf.h`, cited below as `h:NNN`

Everything here is copied from those two files. Where the source is silent the
text says so. Statements about FreeRTOS timer semantics are marked
**[FreeRTOS]** because they come from the RTOS, not from the Leaf module.

---

## 1. Constants and configuration that select behaviour

| Item | Value | Where |
|---|---|---|
| `DEFAULT_MODEL_YEAR` | `2012` | h:47 |
| `DEFAULT_PIN_EV` | `1` (EGPIO port for activation request, initial member value) | h:48, h:249 |
| `REMOTE_COMMAND_REPEAT_COUNT` | `24`, commented "number of times to send the remote command after the first time" | h:67 |
| `ACTIVATION_REQUEST_TIME` | `10`, commented "tenths of a second to hold activation request signal" | h:68 |
| Remote command timer | 100 ms period, auto-reload (`pdTRUE`) | cpp:259 |
| CC (climate) disable timer | 1000 ms, one-shot (`pdFALSE`) | cpp:260 |
| MITM stop timer | 1000 ms, one-shot | cpp:261 |

Config parameters (`config set xnl <name> <value>`) that affect commands:

| Parameter | Default in source | Effect | Where |
|---|---|---|---|
| `xnl canwrite` | `false` | Master gate. If false, `SendCommand`, `CommandWakeup` and `RemoteCommandHandler` all return without transmitting. Also forces OBD polling off. | cpp:436-437, 2152, 2816, 2887 |
| `xnl modelyear` | `2012` | `<= 2012` selects ZE0 wake, `<= 2015` selects AZE0 wake, else AZE0_2 wake. `< 2016` sends 0x56E on CAN1 (EV-CAN) with DLC 1; `>= 2016` sends on CAN2 (CAR-CAN) with DLC 4. `< 2013` enables the activation-request GPIO release in the timer. | cpp:2818-2828, 2159-2170, 2275 |
| `xnl command.wakeup` | `true` | ZE0 wake only: whether to send the 0x68C frame before raising the GPIO. | cpp:2841 |
| `xnl cfg_ev_request_port` | read with no explicit default in this file | MAX7317 EGPIO port used for the activation request (ZE0 only). | cpp:427 |
| `xnl ze1` | `false` | Selects poll list and CAN2 filter. Not used by the command path. | cpp:439, 266-273 |
| `xnl autocharge`, `suffsoc`, `suffrange`, `socdrop`, `rangedrop`, `suffrangecalc` | see cpp:424-431 | Drive automatic START/STOP_CHARGING from `HandleCharging`. | cpp:2547-2680 |

**For a 2015 AZE0 the user must set `xnl modelyear 2015`.** With the default
of 2012, OVMS would use the ZE0 wake path and the GPIO. With 2015 it uses the
AZE0 wake frames, no GPIO, and 0x56E on EV-CAN with one data byte.

---

## 2. Wake-up variants

`CommandWakeup()` (cpp:2814-2829) returns `Fail` if `canwrite` is false, then
dispatches on `xnl modelyear`:

| Model year | Function | Applies to 2015 AZE0? |
|---|---|---|
| `<= 2012` | `CommandWakeupZE0()` cpp:2839-2855 | No |
| `2013 .. 2015` | `CommandWakeupAZE0()` cpp:2857-2868 | **Yes** |
| `>= 2016` | `CommandWakeupAZE0_2()` cpp:2870-2883 | No |

### 2.1 ZE0 (model year <= 2012), cpp:2839-2855

Comment at cpp:2831-2838: on Generation 1 cars, TCU pin 11's "EV system
activation request signal" is driven to 12 V to wake up the VCU. Without a
circuit connecting the configured pin to that wire, remote climate control
only works during charging and remote charging does not work at all.

Order of operations:

1. If `xnl command.wakeup` is true (default true): send **0x68C, DLC 1, `00`** on
   CAN1 (cpp:2841-2845). Comment: "Wakes up VCM By sending a wakeup message".
2. Immediately after, `MyPeripherals->m_max7317->Output(cfg_ev_request_port, 1)`
   (cpp:2848). Logged as "ZE0 EV SYSTEM ACTIVATION REQUEST ON".
3. Release: inside `RemoteCommandTimer`, only when `modelyear < 2013`, when
   the ticker equals `REMOTE_COMMAND_REPEAT_COUNT - ACTIVATION_REQUEST_TIME`
   = 24 - 10 = 14, OVMS calls `Output(port, 0)` (cpp:2275-2287). The ticker
   reaches 14 on the 10th timer callback, i.e. about **1000 ms** after the
   command started **[FreeRTOS: first callback fires one period after
   `xTimerStart`]**. By then 10 command frames on 0x56E have already been sent
   while the line is held.

Polarity: the source writes logical `1` to activate and `0` to release. The
comment says the wire is "driven to 12V". How a MAX7317 output value of 1 maps
to 12 V depends on the OVMS hardware and the user's external circuit, which
this file does not describe.

The pulse is started only by `CommandWakeupZE0()`. Calling the framework
`CommandWakeup()` on its own (outside `RemoteCommandHandler`) raises the line
but nothing in this file releases it, because the release lives in the command
timer.

### 2.2 AZE0 (model year 2013-2015), cpp:2857-2868. **This is the 2015 path.**

Comment at cpp:2857-2859: "On Generation 2 Cars, a pair of canbus messages are
sent. I suspect that some combination of the ZE0 and AZE0_2 TCU wakeup frames
would work better here but I don't have a car to test, so leaving alone."
Comment at cpp:2861: "Shotgun approach to waking up the vehicle."

Sent back-to-back on CAN1 (EV-CAN), no delay between them:

| Order | ID | DLC | Data | Source comment |
|---|---|---|---|---|
| 1 | 0x679 | 1 | `00` | "Wakes up the modules by spoofing VCM startup message" (cpp:2864) |
| 2 | 0x5C0 | 8 | `00 00 00 00 00 00 00 00` | "Wakes up the VCM (by spoofing empty battery request heating)" (cpp:2865) |

No GPIO activity. Note that `CommandWakeupAZE0()` does **not** check
`canwrite` itself; it relies on `CommandWakeup()` (cpp:2816).

For reference, OVMS receives 0x679 and logs "J1772/VCM Wakeup!" (cpp:1955-1957),
and parses received 0x5C0 as LBC battery temperature and heater state
(cpp:1937-1954).

### 2.3 AZE0_2 (model year >= 2016), cpp:2870-2883

On CAN2 (CAR-CAN):

1. 0x68C, DLC 1, `00`
2. `vTaskDelay(50 ms)`
3. 0x56E, DLC 4, `46 08 00 00`

Not applicable to a 2015 car. Listed for completeness.

---

## 3. The 0x56E command frame (`SendCommand`, cpp:2150-2246)

Bus and length depend on model year (cpp:2159-2170):

- `modelyear >= 2016`: CAN2 (CAR-CAN), DLC 4, all four bytes sent.
- `modelyear < 2016`: CAN1 (EV-CAN), DLC 1, **only `data[0]` is sent**.

| Command | data[0] | data[1] | data[2] | data[3] | Lines |
|---|---|---|---|---|---|
| `ENABLE_CLIMATE_CONTROL` | `4E` | `08` | `12` | `00` | cpp:2174-2181 |
| `DISABLE_CLIMATE_CONTROL` | `56` | `00` | `01` | `00` | cpp:2182-2188 |
| `START_CHARGING` | `66` | `08` | `12` | `00` | cpp:2189-2195 |
| `AUTO_DISABLE_CLIMATE_CONTROL` | `46` | `08` | `32` | `00` | cpp:2196-2202 |
| `UNLOCK_DOORS` | `11` | `00` | `00` | `00` | cpp:2203-2209 |
| `LOCK_DOORS` | `60` | `80` | `00` | `00` | cpp:2210-2216 |
| `STOP_CHARGING` | no 0x56E frame, uses 0x1DB MITM | | | | cpp:2224-2235 |

So on a 2015 AZE0 the frames are **0x56E DLC 1** with a single byte:
`4E` climate on, `56` climate off, `66` charge start, `46` auto-disable.

Byte meanings: the source gives none. The only labels are the log strings
and enum names ("Enable Climate Control", "Disable Climate Control", "Start
Charging", "Auto Disable Climate Control", "Unlock Doors", "Lock Doors").
There is no per-bit or per-byte comment, so this document does not assign
meanings to bytes 1-3. `ENABLE_CLIMATE_CONTROL` also sets the metric
`xnl.cc.rqinprogress` to true (cpp:2175). That metric is cleared when the
received HVAC status shows climate running (cpp:1543-1545).

If the CAN write fails, OVMS only logs "CAN TX Error: 0x56e" (cpp:2239-2244).
There is no retry beyond the normal repeat sequence.

---

## 4. Command state machine

### 4.1 `RemoteCommandHandler(command)`, cpp:2885-2900

1. Return `Fail` if `canwrite` is false.
2. `CommandWakeup()` (wake frames, and the GPIO on ZE0). Its return value is ignored.
3. `nl_remote_command = command`, `nl_remote_command_ticker = 24`.
4. `xTimerStart(m_remoteCommandTimer)` (100 ms auto-reload).

Comment at cpp:2892-2894: "The GEN 2 Nissan TCU module sends the command
repeatedly, so we start m_remoteCommandTimer ... to do this."

There is no in-progress check. A second call while a sequence is running
overwrites the command, resets the ticker to 24, sends wake frames again, and
restarts the timer.

### 4.2 `RemoteCommandTimer()`, every 100 ms, cpp:2251-2293

Per callback:

1. If command is LOCK and car is locked, or UNLOCK and car is unlocked: ticker = 0.
2. If ticker > 0:
   - ticker--.
   - If command is not `AUTO_DISABLE_CLIMATE_CONTROL`: `SendCommand(command)`.
   - If ticker == 1 and command is `ENABLE_CLIMATE_CONTROL`: start the 1000 ms one-shot `m_ccDisableTimer`.
   - If `modelyear < 2013` and ticker == 14: release activation request GPIO.
3. Else (ticker == 0): stop the timer.

Resulting timeline after `RemoteCommandHandler` at t = 0 **[FreeRTOS timing]**:

| t (ms) | Callback # | Ticker after decrement | Action |
|---|---|---|---|
| 0 | | 24 | Wake frames (and GPIO on for ZE0) |
| 100 | 1 | 23 | 0x56E |
| 200 .. 900 | 2-9 | 22-15 | 0x56E |
| 1000 | 10 | 14 | 0x56E, GPIO off (ZE0 only) |
| 1100 .. 2200 | 11-22 | 13-2 | 0x56E |
| 2300 | 23 | 1 | 0x56E, start 1 s CC-disable timer (climate-on only) |
| 2400 | 24 | 0 | 0x56E (last one) |
| 2500 | 25 | stays 0 | timer stopped, nothing sent |
| 3300 | | | Climate-on only: `CcDisableTimer` sends 0x56E `46` once |

So the command frame is sent **24 times at 100 ms spacing**, starting 100 ms
after the wake frames. The header comment says 24 is the count "after the
first time", but the handler does not send an immediate first frame, so the
total is 24, not 25.

### 4.3 `CcDisableTimer()`, cpp:2295-2299

Calls `SendCommand(AUTO_DISABLE_CLIMATE_CONTROL)` once. Started only from the
climate-on sequence. On a 2015 car this is **0x56E DLC 1 `46`**, about 1000 ms
after the 23rd climate-on frame. The source says nothing about what the car
does with it beyond the name "Auto Disable Climate Control".

### 4.4 Per-command totals for a 2015 AZE0

| Command | Frames on EV-CAN | Duration |
|---|---|---|
| Climate start | 0x679, 0x5C0, then 24 x 0x56E `4E` at 100 ms, then 1 x 0x56E `46` at +1000 ms after the 23rd | about 3.3 s |
| Climate stop | 0x679, 0x5C0, then 24 x 0x56E `56` at 100 ms | about 2.4 s |
| Charge start | 0x679, 0x5C0, then 24 x 0x56E `66` at 100 ms | about 2.4 s |
| Charge stop | 0x679, 0x5C0, then MITM on 0x1DB (section 5) | out of scope |

---

## 5. Charge stop: 0x1DB MITM (out of scope, documented for awareness)

`CommandStopCharge()` (cpp:2964-2969) goes through `RemoteCommandHandler(STOP_CHARGING)`,
so wake frames and the 24-tick timer still run. On each tick `SendCommand`
does not write 0x56E. Instead, if `m_MITM` is 0, it sets `m_MITM = 10` and starts
the 1000 ms `m_MITMstop` one-shot (cpp:2224-2235).

While `m_MITM > 0`, every **received** 0x1DB on CAN1 (sent by the LBC) is
copied and retransmitted by OVMS with (cpp:1132-1142):

- `byte1 = (byte1 & 0xE0) | 0x02`, commented "Charging Mode Stop Request"
- `byte6 = (byte6 + 1) % 4`, commented "Increment PRUN counter"
- `byte7 = leafcrc(7, bytes)`, CRC over bytes 0-6 using the table at cpp:279-305

`m_MITM` is decremented per injected frame (`if (1==--m_MITM)`), so at most
9 frames are injected per arming. When it reaches 1, or when the 1 s timer fires, `MITMDisableTimer()` sets it to 0 (cpp:2954-2962). The next 0x56E
tick then re-arms it, so the stop injection repeats during the 2.4 s window.
This is not a true man-in-the-middle: the original LBC frame still reaches the
bus, and OVMS adds a competing frame. Not implemented here.

---

## 6. Guards and state OVMS uses

**What OVMS actually gates on:**

- `xnl canwrite` is the only gate on user-initiated commands (cpp:2152, 2816, 2887).
- No check of awake state. Every command sends wake frames first.
- **No check of plug or charge state for manual commands.** `CommandStartCharge`,
  `CommandStopCharge` and `CommandClimateControl` (cpp:2916-2925, 2964-2976)
  call `RemoteCommandHandler` unconditionally.
- LOCK/UNLOCK stop repeating early once the lock metric matches (cpp:2254-2262).
- `CommandClimateControl(false)` clears `m_climate_restart` and
  `m_climate_restart_ticker` (cpp:2919-2923). Those members are not declared in the copy of
  `vehicle_nissanleaf.h` reviewed, see section 9.

**Automatic charge control** (`HandleCharging`, Ticker10, cpp:2547-2680) is the
only place with plug or state guards:

- Auto START_CHARGING requires `ms_v_charge_pilot` true, `charge_state != "charging"`,
  `autocharge` enabled, and SOC or range below target (cpp:2620-2630, 2664-2674).
- Auto STOP_CHARGING requires `charge_state == "charging"`, `autocharge` enabled,
  and climate neither on nor requested (`cc_on_or_requested`, cpp:2550, 2602-2607, 2647-2652).

**Plug detection on AZE0** comes from received 0x390 (cpp:1304-1330).
`ms_v_charge_pilot` is true when the AC relay bit `d[3] & 0x20` or the QC relay bit
`d[4] & 0x40` is set and not in V2X export (`d[0] >> 4 == 9`).

**Awake detection** uses CAR-CAN 0x60D start-button bits `(d[1] >> 1) & 3`
(cpp:2095-2137). Values 1, 2 and 3 set `ms_v_env_awake`. Ticker10 clears it when
the metric goes stale (cpp:2364-2367). This frame is on CAR-CAN, so an
EV-CAN-only device cannot see it.

---

## 7. Other frames OVMS transmits

- **0x1DB MITM**, only during STOP_CHARGING (section 5).
- **OBD-II/UDS polling** to BMS `0x79B` (reply `0x7BB`) and charger `0x797` (reply `0x79A`)
  (cpp:52-55, poll lists cpp:76-105). Polling runs only when `canwrite` is true
  (cpp:437, 455, 531, 568).
- **Shell OBD requests** `xnl obd can1|can2`, refused unless `canwrite` (cpp:631-640).
- **No periodic keepalive or TCU heartbeat** is transmitted anywhere in this file.
  The only `WriteStandard` calls are at cpp:1140, 2239, 2844, 2864, 2865, 2874, 2879.
- Both buses are registered in `CAN_MODE_ACTIVE` (cpp:244-245), so the
  controller ACKs frames even when `canwrite` is false.

---

## 8. Mapping to the ESPHome draft

`packages/leaf_commands.yaml` implements the 2015 AZE0 path only:

- Wake: 0x679 `00`, then 0x5C0 `00 x8`, back to back.
- Then `repeat` 24 times: `delay 100 ms`, send 0x56E DLC 1.
- Climate start adds `delay 900 ms` then 0x56E `46`. The 900 ms plus the 100 ms
  before the 24th frame gives the 1000 ms from the 23rd frame that OVMS uses.
- A ZE0-style activation-request pulse script (1000 ms) is included but not called,
  because OVMS does not use it for model years 2013 and later.
- No charge-stop button, because OVMS uses the MITM method.

Additions that are **not** in OVMS:

- The enable switch and listen-only lambda gate.
- The 30 s rate limit. OVMS has none and lets a new command replace a running one.
  30 s is about 9 times the longest OVMS sequence, so it never cuts a sequence short.

---

## 9. Open questions and caveats

- **`m_climate_restart` / `m_climate_restart_ticker`** are assigned at cpp:2921-2922
  but not declared in the reviewed `vehicle_nissanleaf.h`. The header and source may
  come from different revisions. This does not affect any frame bytes.
- **`cfg_ev_request_port`** is read with no default at cpp:427, overriding the
  member initialiser of 1. The framework's default for a missing int is not in this file.
- **GPIO polarity** at the vehicle wire depends on OVMS hardware outside this source.
- **Byte meanings** of 0x56E beyond the command names are not documented in the source.
- **The AZE0 wake** is self-described as a "shotgun approach" that the author could not
  test (cpp:2857-2861). It is the least verified part of the path.
- **Timing** assumes FreeRTOS fires the first auto-reload callback one period after
  `xTimerStart`. Timer-service-task scheduling may add jitter.
