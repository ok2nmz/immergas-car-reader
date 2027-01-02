# immergas-car-reader

Turns the older **CAR** remote control (*Comando Amico Remoto*) of **Immergas gas boilers** into a Wi-Fi thermostat: read the
boiler and room values, and with an ESP32-C3 also change the room temperature remotely.

**This is not an official Immergas product.** It is an independent hobby project, not made, endorsed or supported by Immergas.

An ESP8266 listens to the receiver output inside the thermostat and serves the decoded values
as a web page, JSON and CSV. It never transmits on the link. On an ESP32-C3 it can also
press the thermostat's own + and − buttons, from the web page or the API, see [ESP32-C3](#esp32-c3-lower-power-and-remote-setpoint).

Protocol description: [PROTOCOL.md](PROTOCOL.md)

> ## ⚠️ Read this first
> - **This is a gas boiler.** You open the thermostat and solder to its board. You do it entirely at your own risk.
> - **There is more than 20 V on the thermostat board.** On the wrong point it will destroy the reader, and possibly more.
> - **A wiring mistake can stop your heating.** If the link is pulled down, the thermostat reports error **E31** (lost
>   communication) and the boiler gets no commands. This happened during development, most likely because a logic analyser
>   lost its power and its input loaded the line.
> - **You must measure that the link is isolated from the mains before connecting anything.** Isolation is not known in
>   general and nothing here vouches for your boiler. A low voltage against protective earth is *not* proof: a link tied to
>   mains neutral also reads close to zero, and becomes live when the plug is reversed or neutral is broken. If you do not
>   know how to test this safely, ask a qualified technician. The series resistors are not a mains safety barrier.
> - Do not connect the reader to a computer over USB while it is wired to the thermostat.
>
> Unofficial project. Not affiliated with, endorsed by or supported by Immergas or Honeywell. Names are used only to say
> what the device was tested with.

## Tested on exactly one installation

One boiler with an outdoor sensor, and one CAR thermostat with a Honeywell **CS0164F** board and an **ST62T40B**
microcontroller. The boiler model has not been confirmed from its rating plate. Other boilers, CAR versions (such as CAR V2)
and board revisions are untested and may differ.

| | WeMos D1 (ESP8266) | ESP32-C3 SuperMini |
|---|---|---|
| State | has read a live link | has read a live link and changed the setpoint |
| Input | GPIO12 (labelled D6, D12 or MISO) | GPIO3 |

## What it reads

- heating water temperature and outdoor temperature (0.1 °C)
- room temperature and room setpoint (0.2 °C steps)
- domestic hot water *setting* (about 1 °C)
- whether the thermostat asks for heat, and its mode (the names of both modes are likely, not confirmed on the display)
- boiler state: idle, heating, hot water tank
- optionally an estimate of the gas used, after you [fit it to your own gas meter](#gas-estimate) (off by default)
- the raw 7-byte messages, about the last 30 minutes

It does **not** read boiler fault codes (no boiler fault was recorded, so any encoding is unknown), flame, burner power, water pressure or the
tank temperature. How sure each value is: [PROTOCOL.md](PROTOCOL.md).

## Photos

| | |
|---|---|
| ![CAR thermostat on the wall](docs/thermostat.jpg) The CAR thermostat | ![Thermostat board with the ST62T40B microcontroller](docs/board-chip.jpg) The board inside |
| ![Coloured wires soldered to the board](docs/board-wires.jpg) Test wires used for decoding; the reader needs only two | ![WeMos D1 board](docs/reader-wemos.jpg) The reader, a WeMos D1 |
| ![Reader and power bank above the open thermostat](docs/reader-installed.jpg) First night, on a power bank | ![Web page with temperatures](docs/web-values.png) The web page (made-up values) |

![Web page with the seven message bytes shown bit by bit](docs/web-message.png)

The newer build with an ESP32-C3, glued to the back of the thermostat board, and its page with the setpoint buttons
(values made up):

| | |
|---|---|
| ![ESP32-C3 and a small prototype board on the back of the thermostat board](docs/esp32-c3-installed.jpg) | ![Web page with minus and plus buttons for the room setpoint](docs/web-setpoint.png) |

## Wiring

    point 2, receiver output ── 10 kΩ ───┬── input (GPIO12 / GPIO3)
                                         └── 470 kΩ ── GND
    point 1, board ground ────────────────── GND

![Lower part of the thermostat board with points 1 to 8](docs/board-points.jpg)

Drawings: [board with numbered points](docs/board-points.svg) · [bus interface circuit](docs/bus-interface.svg). Both were
traced from photographs and **not verified with an ohmmeter**. Check every point yourself.

- Connect points 1 and 2 only. Points 5 and 7 carry more than 20 V.
- Point 2 (collector of the BC847) idles at 5 V and carries both directions. Neither chip accepts 5 V directly, so both
  resistors are required.
- Point 3 idles at 0 V and carries only the thermostat. On it the reader reports no valid data.
- **10 kΩ is the value that has been running on the live link** (overnight: 1 damaged message in about 22,700).
  A trial of about five minutes with the reader unpowered raised no thermostat error.
- Know its limits: by calculation, 10 kΩ can put more than the specified 3.3 V on the input (the current stays far below
  1 mA), and an unpowered reader may pull the line to about 2 V and risk E31. **220 kΩ** should avoid both (about 3.3 V on
  the input, above 4.5 V left on the line), but it is only calculated, not yet tried on the live link. Reports are welcome.
- After every wiring change, cut the reader's power for several minutes and watch the thermostat for `CON` or `E31`.
- Keep the reader and its supply away from the thermostat's temperature sensor. Their heat can distort the room reading.
- Power the reader from its own 5 V USB supply or a power bank, not from the thermostat board.

## Power over the spare pair

A power bank only lasts for days. If the cable to the boiler has two spare wires, they can carry power for the reader.
**Our ESP32-C3 now runs this way** (since 31 December 2026, so without long-term experience): a separate 24 V DC DIN-rail supply next to
the boiler, a slow fuse (160 mA planned), a step-down module set to about 5.2 V, about 15 m of spare pair, and a 470–1000 µF capacitor
planned at the reader. Power taken from inside the boiler remains untested. What the Immergas manuals show:

| Place in the boiler (Victrix Zeus 20-27 and Zeus 27) | What it is | Use it? |
|---|---|---|
| connector X5, pins 26 and 27 | 24 V secondary of the separate mains transformer (TT), so **AC** | the only documented 24 V source, but an internal connector that also feeds the control board |
| connector X5, pins 18 and 24 | fan supply (−VB, +VB), voltage not stated | no |
| terminals 42 and 43 | the thermostat link itself | no, any load disturbs it |
| terminals 21 and 22 | output for an optional zone controller, signal type not stated | no, unknown |
| terminals 36 and 37 | drawn without any description | no, unknown |
| terminals A and B | 230 V mains auxiliary output | not on thin signal wires |

So there is 24 V inside, but **no terminal documented as a 24 V supply output**. The wiring diagram of the newer Victrix Zeus 25/32
shows none either. **These numbers apply to the two models above only.** On the 25/32, X5 has a different purpose and the CAR V2
connects elsewhere. Whether the tested boiler has this board has not been confirmed.

> **Before you try either variant**
> - The manuals require *two separate lines* when the CAR is used, following the electrical installation rules. They do not say
>   what the lines must be separated from. Ask a technician whether the spare pair in the same cable may carry power.
> - Disconnect the boiler from the mains before working in it or on the thermostat. The board also carries 230 V, and pin 25 next to
>   pin 26 is protective earth.
> - Current in the neighbouring pair may disturb the link, AC more than DC. After wiring, watch the thermostat for `CON` or `E31`.

**Safer variant:** a certified 12 or 24 V DC plug-in adapter next to the boiler, feeding the spare pair through a fuse, and a small
step-down converter to 5 V at the thermostat. The adapter must be double insulated (class II, SELV) with an output **not** connected
to earth, because the reader shares its ground with the link. The boiler's own supply is not touched. A faulty reader can still pull
the link down and stop the heating, and the isolation check from the top of this page still applies.

**Variant from the transformer:** X5 pins 26/27 → slow 250 mA fuse *at the boiler* → spare pair → bridge rectifier → capacitor
(100 V type) → **isolated** converter, 18 to 75 V in, 5 V out → reader.

- The converter must be isolated. The reader already shares its ground with the link. A second path through your own rectifier
  could short the transformer through the boiler's rectifier.
- 24 V AC gives about 34 V DC after the rectifier, and more without load. Common 28 V step-down modules would fail.
- Measure first: AC or DC, voltage with and without load, and the connection to protective earth.
- The manuals do not say how much power the transformer can spare. A short or overload may stop the heating.
- Work inside a gas boiler belongs to a qualified technician and may void the warranty.

## Build and flash

Needs [arduino-cli](https://arduino.github.io/arduino-cli/) with the ESP8266 or ESP32 core. Builds were checked with ESP8266
core 3.1.2 and ESP32 core 4.0.0.

    arduino-cli compile -b esp8266:esp8266:d1_mini firmware/car_reader
    arduino-cli upload  -b esp8266:esp8266:d1_mini -p <port> firmware/car_reader

ESP32-C3: use the board
`esp32:esp32:esp32c3:CDCOnBoot=cdc,PartitionScheme=min_spiffs,FlashSize=4M,FlashMode=dio`.

If an ESP8266 does not enter flashing mode by itself, hold GPIO0 at GND while plugging it in. Check which label GPIO0 has on
your board, it differs between WeMos versions. Disconnect the thermostat wires before connecting USB to a computer.

### First start

1. Join the Wi-Fi network `CAR-setup` with the password `carbus25` and open <http://192.168.4.1>.
2. Enter your 2.4 GHz network, and optionally a password (at least 8 characters) for updates over Wi-Fi.
3. The reader restarts. Open <http://car-reader.local> or the address printed on the serial port (115200 baud).

**`carbus25` is a public default. Change it before you build:** it is set in both `WiFi.softAP(...)` calls in
[car_reader.ino](firmware/car_reader/car_reader.ino) (and printed in one serial message). The setup network comes back whenever
the reader has no Wi-Fi for 5 minutes. Anyone in range who knows the password could then reconfigure the reader.

If you set an update password, new versions can be uploaded at `/update`, user `car`. Sending `clear` over the serial port
erases the stored Wi-Fi settings and the home automation password.

Reading needs no password, changing anything does. Everything uses plain HTTP. Keep the reader on a trusted network and do not expose it to
the internet. It contacts `pool.ntp.org` for the time; the time zone is fixed to Central Europe in the source.

## ESP32-C3: lower power and remote setpoint

**State: running on one live installation since 31 December 2026.** Reading worked without a decoding error in the first 700
messages. A 1 °C change is sent in about 7 s and confirmed on the link within about another 13 s. Not verified yet: its
power draw and long-term operation. **Whole-chip sleep does not work yet**, see below.

**Why we moved from the ESP8266:** the reader sits right behind the room sensor, so its own heat falsifies the temperature. The
always-on ESP8266 raised the reading by almost 4 °C, about 2 °C with its radio switched off most of the time (estimated). While Wi-Fi is
off, the ESP32-C3 should be able to put the *whole chip* to sleep and still catch every edge of the link, which the ESP8266 cannot. The
goal is a reader the thermostat does not feel. What is left has not been measured yet. Two things help:

- `GET /api/state?sleep=55` lets the reader switch Wi-Fi off for 55 s after the answer (10 to 120 s). `sleep_s` says for how long
  it really will, 0 means it stays awake. The link is still decoded. Fetch missed rows with `/api/history?since=<uptime_s>`.
- Letting the whole ESP32-C3 light-sleep between edges is **switched off for now**: on the real board it restarted the chip after about six
  seconds (594 short sleeps), without a crash record. We do not know why yet; ideas are welcome. Until then only Wi-Fi goes off and
  `sleep_pct` stays 0. For experiments, `GET /api/crash?sleep=1` (user `car`, update password, header `X-CAR: 1`) enables it until the next restart
  and `/api/crash` shows where the program was before the last restart.

Any remaining offset can be removed with the thermostat's own sensor correction (parameter `Son`).

### Pressing + and −

![Schematic: ESP32-C3, input divider and two button circuits](docs/esp32-c3-wiring.svg)

![Gold test dots for + and − on the thermostat board](docs/button-points.jpg)

![Close-up of the ESP32-C3 and the prototype board with the parts](docs/esp32-c3-closeup.jpg)

All wires leave on one side of the board: `5V`, `G`, `3` (link input), `1` (−) and `0` (+). GPIO0 and GPIO1 stay quiet at reset.
**Do not use GPIO6** (its pull-up presses the button at every reset) or GPIO2 (it selects the boot mode).

**Input.** 33 kΩ in series and 220 kΩ to ground, as built. By calculation the pin sees slightly more than 3.3 V, with only microamps
flowing, and the link kept working with the reader unpowered. 100 kΩ would load the link less, but has not been tried.

**Buttons.** Each one gets a 2N7002 in parallel, so the real buttons keep working. The pin does not drive the gate directly but
**through a 1 µF ceramic capacitor (X7R), with 470 kΩ from the gate to ground**. This RC high-pass (a differentiator) passes only the edge:

- When the pin goes high, the gate jumps to about 3.3 V and the transistor presses the button. The gate then decays with a time constant of
  about 0.5 s (0.52 and 0.55 s measured) and releases the button by itself.
- If the program hangs with the pin high, or the pin fails high, the thermostat sees **one short press instead of a button held down
  forever**. The protection is in hardware and does not depend on the firmware. Do not leave the capacitor out.
- The price is speed: the capacitor has to discharge between presses.

Press timing measured on the thermostat, 10 presses at a time:

| Press / pause | Registered |
|---|---|
| 200 / 500 ms | 50 of 50, **used** |
| 200 / 450 ms | 20 of 20 |
| 200 / 400 ms, 150 / 450 ms | 10 of 10 each |
| 200 / 300 ms, 150 / 350 ms | about 6 of 10 |
| 100 / 400 ms | most missed |

    curl -u car:<update password> -H "X-CAR: 1" -X POST "http://<address>/api/setpoint?c=20.4"
    curl -u car:<update password> -H "X-CAR: 1" -X POST "http://<address>/api/setpoint?stop=1"

The web page has − and + buttons too. They change the target in 0.2 °C steps, send it once after a short pause, and the browser asks
for the user `car` and the update password.

One press changes 0.1 °C, while the link reports 0.2 °C steps every 6.3 s. The reader works out how many presses it needs, sends up to 10
in a row, then checks the setpoint the thermostat itself reports and corrects the rest, so a missed press does not matter. It accepts 12 to 23 °C and stops with an error if the value does not move, moves the wrong way, or takes too long.
Watch `control` (`idle`, `running`, `done`, `error`), `control_reason`, `target_c` and `presses` in `/api/state`.
In automatic mode the thermostat keeps the value until its next program switch, unless you [hold it](#holding-a-temperature).
Without an update password it is disabled.

Check before closing: with the reader unpowered both dots are at about 5 V. Pressing the real − takes the “−” dot to 0 V and the
“+” dot to about 1.8 V. If it is the other way round, swap the two wires.

### Holding a temperature

On its own, the thermostat drops a changed setpoint at the next switch between moon and sun. With a hold the reader notices the switch on the
link and clicks the wanted value back. The web page has a checkbox for it, the API uses the same address as above:

| Request (`POST /api/setpoint?…`) | What it does |
|---|---|
| `c=20.4&hold=360` | **hold**: keeps 20.4 °C for at most 360 minutes (1 to 1440), then returns to the program |
| `c=20.4&hold=forever` | holds without a time limit, only for the user `car` |
| `c=24.5&hold=120` | **boost**: above 23 up to 25 °C, only with `hold` and at most 240 minutes |
| `hold=360` | **extend**: a new time limit counted from now, temperature unchanged; 409 if nothing is held |
| `hold=0` | **release**: ends the hold and returns the temperature the thermostat program wants |
| `c=21` during a hold | changes the held temperature, the time limit keeps running |
| `…&only-if=19` | does the rest only while exactly 19 °C is being held, otherwise 409 and nothing happens |
| `stop=1` | stops pressing and ends the hold without returning to the program, except after a boost |

    curl -u car:<update password> -H "X-CAR: 1" -X POST "http://<address>/api/setpoint?c=20.4&hold=360"
    curl -u car:<update password> -H "X-CAR: 1" -X POST "http://<address>/api/setpoint?hold=0"

Accepted requests answer 202 with the control fields as JSON, refused ones 400 (bad value) or 409 (not possible now) with the reason as text.

Rules:

- **A manual change wins.** When someone presses + or − on the thermostat and the value lasts about 15 s, it becomes the held one. Exceptions: a
  change made while the reader is pressing, or during a link outage longer than a minute, is overwritten. If a manual value is outside the
  range the reader may hold, the hold ends.
- **A boost lasts at most 4 hours in total**, extensions included, **and then needs a 2 hour pause**. It is meant for times when the room sensor is misled, for
  example by air conditioning, and the boiler should run anyway.
- **Return to the program.** When a hold expires or is released, the reader clicks back the temperature the program wants, even if the program
  switched meanwhile, but never more than 23 °C. After a boost it keeps trying until the link confirms at most 23 °C, also after a restart.
- A hold survives a restart. After a power loss one with a time limit ends and returns to the program, one without a limit continues.
- If the thermostat does not respond, the reader gives up after three attempts, for a hold and for one-time settings alike, and refuses commands for 30 minutes. If the value moves the wrong way twice in
  a row (swapped wires), it does not press for a day.

For unattended use, prefer a time limit and extend it regularly. If your home automation dies, the thermostat then returns to its own program.

**Boost has not been tried on a real thermostat.** The hold logic has been tested mainly against a simulated one. Watch the first
boost in person and check that the temperature really comes back down.

| Field in `/api/state` | Meaning |
|---|---|
| `hold`, `hold_c` | whether a temperature is held, and which |
| `hold_by` | who set it: `home` (home automation), `manual` (on the thermostat), `page` (user `car`) |
| `hold_s` | seconds left, `null` = no limit |
| `program_c` | what the thermostat program would want, `null` = not known yet |
| `hold_end` | why the last hold ended: `expired`, `command`, `cancelled`, `restart`, `cannot set`, `manual out of range`, `no program` |

### Separate account for home automation

The update password can replace the whole firmware, so do not give it to your home automation. Set a second password on the web page under
*Gas price and home automation password*, or with `POST /api/home-password` (user `car`, header `X-CAR: 1`, password in the body as `new=…`, 8 to 32
characters, empty removes it). It belongs to the user `home`, which **may only use `/api/setpoint`** and cannot hold for longer than 24 hours at a time.

### Wi-Fi inside the wall

Between the thermostat board and the wall the signal is much weaker (−53 dBm on the desk, about −74 dBm in place). The reader picks the
strongest access point, retries every 15 s after a drop, and opens its `CAR-setup` network after 5 minutes without Wi-Fi. `/update` works
there too, at <http://192.168.4.1/update>. **Test an update over Wi-Fi before you close the thermostat.** `/api/state` reports `start` (reset reason), `wifi_drops`
(drops), `wifi_longest_s` (longest reconnect) and `wifi_reason` (last disconnect reason).

## Web, JSON and CSV

- `/` page with values, graphs and the last message bit by bit
- `/api/state` current values as JSON; polling every 2 to 10 s is enough
- `/api/history` the last messages as CSV (up to 1200, about 30 minutes, lost on restart)

Example with made-up values:

```json
{"time":"2030-01-01 12:00:00","uptime_s":31,"link_ok":true,"age_ms":430,"message":"6F 01 7B F4 01 58 0A",
 "boiler_state":"heating","idle_s":null,"car_heat_request":true,"mode":"moon","mode_raw":2,"setpoint_c":22.0,
 "room_c":20.0,"heating_water_raw":600,"heating_water_c":55.0,"outdoor_c":10.0,"heating_water_est_c":55,"request_raw":40,
 "dhw_raw":111,"dhw_setpoint_c":50,"state_raw":2,"b4":244,"b5":1,"b7":10,"cycles":19,"errors":0,"glitches":0,"drops":0,
 "level":0,"rssi":-60,"memory":30000}
```

`null` means unknown or older than 20 s, never zero. When `link_ok` is false, do not trust the other values.

| Field | Meaning |
|---|---|
| `time`, `uptime_s` | local time (empty without NTP), seconds since start |
| `link_ok` | a valid message arrived within 5 s |
| `age_ms`, `message` | age and bytes of the last valid message |
| `boiler_state`, `state_raw` | `idle`, `heating`, `likely tank` (hot water tank), `unknown` |
| `idle_s` | seconds the boiler has been idle without a break |
| `car_heat_request` | thermostat asks for heat |
| `mode`, `mode_raw` | thermostat mode: `moon` (2), `sun` (1); both names likely, not confirmed |
| `setpoint_c`, `room_c` | room setpoint and measured room temperature |
| `heating_water_c`, `heating_water_raw`, `heating_water_est_c` | heating water: °C, raw number, rounded °C (older name) |
| `outdoor_c` | outdoor temperature |
| `dhw_setpoint_c`, `dhw_raw` | hot water setting (not the tank temperature): °C, raw number |
| `request_raw` | requested heating water temperature, raw; the scale is only estimated |
| `b4`, `b5`, `b7` | raw boiler bytes |
| `cycles`, `errors`, `glitches`, `drops` | messages, errors, glitches, buffer overruns |
| `level`, `rssi`, `memory` | input level, Wi-Fi signal, free memory |

## Gas estimate

The link shows neither the flame nor the gas flow, but the heating water temperature follows the burner closely enough for an estimate. It is
**off by default**: all `gas_*` fields are `null` and the page hides them, because the coefficients are different in every house. They are all
in one file, [gas_config.h](firmware/car_reader/gas_config.h):

| Setting | Meaning |
|---|---|
| `GAS_PER_DEGREE` | m³/h per °C between heating water and room; 0 switches the estimate off |
| `GAS_PER_WARMING` | m³/h per °C/h by which the heating water warmed over the last 10 minutes |
| `GAS_TANK` | m³/h while heating the hot water tank |
| `GAS_MAX` | the most the boiler can burn, m³/h; required once the estimate is on |
| `GAS_PRICE`, `GAS_CURRENCY` | price per m³ and its label, such as `"EUR"`. With price 0 no cost or currency is shown |

    heating:   m³/h = GAS_PER_DEGREE × (water − room) + GAS_PER_WARMING × warming     (limited to 0 … GAS_MAX)
    hot tank:  m³/h = GAS_TANK

**Getting the numbers from your gas meter:**

1. For two or three cold days write down the gas meter every full hour, with as many decimals as it shows. A photo with a time stamp is enough, and
   hours may be missing. Include a few hours with hot water heating. Leave out hours when a gas cooker or another appliance was running.
2. At the same time save `/api/state` once a minute: `time`, `boiler_state`, `heating_water_c` and `room_c`.
3. For every hour between two meter readings add up
   - `A`: for each minute with `heating`, (water − room) / 60, in °C·h
   - `B`: for each minute with `heating`, (water now − water 10 minutes ago) / 10, in °C. The 10 minutes also count when the boiler was
     idle during them, because the firmware computes `warming` the same way. Do not use the change over a single minute: with a boiler
     that switches on and off often, the estimate would come out far too low
   - `T`: minutes with `likely tank` / 60, in hours
   - `G`: gas burned according to the meter, in m³
4. Find the coefficients for which `G ≈ GAS_PER_DEGREE·A + GAS_PER_WARMING·B + GAS_TANK·T` fits all hours best (least squares):

       import numpy as np
       # one row per hour: A, B, T, G
       d = np.loadtxt("hours.csv", delimiter=",")
       print(np.linalg.lstsq(d[:, :3], d[:, 3], rcond=None)[0])

   Without any hour of hot water heating, leave out the `T` column and set `GAS_TANK` from the boiler's data sheet.
5. Take `GAS_MAX` from the highest gas consumption in the data sheet. Fill everything in, flash, and compare a day you did not use for the fit.

Two or three dozen hours are a reasonable minimum. Single hours can still be well off, daily totals less so. Repeat the fit after changes to the heating system.

On ESP32-C3 the price can also be changed on the web page or with `POST /api/price` (user `car`, header `X-CAR: 1`, `m3=1.50`); the saved
value then wins over the one in the code. On ESP8266 only the code counts.

| Field in `/api/state` | Meaning |
|---|---|
| `gas_m3h`, `gas_cost_h` | estimate for right now, per hour |
| `gas_today_m3`, `gas_today_cost` | today's total; starts over at midnight and after a power loss |
| `gas_today_since` | since when today's total counts, local time |
| `gas_price`, `gas_currency` | the price used |

## Tests

The tests run on a PC, without hardware. They need Python 3.10 or newer, pytest and g++ (without g++ the firmware tests are
skipped).

    pip install pytest
    pytest

They run the real sketch against small Arduino stand-ins and a synthetic link. All messages and recordings in them are
made up. They check that the code implements [PROTOCOL.md](PROTOCOL.md), not that the protocol is right for your boiler.

## Tools for recordings

`tools/` holds the scripts used while working out the protocol.

- `car_monitor.py` records edges from a logic analyser through [sigrok-cli](https://sigrok.org/wiki/Sigrok-cli) into CSV.
  **Its printed bytes do not match PROTOCOL.md**: it predates the decoding and assumes the opposite bit order and polarity.
- `car_overview.py` and `car_cycles.py` decode such a CSV correctly. The receiver (point 2) must be on analyser channel CH2.

A logic analyser loads the line, and an unpowered one can pull it down. Use a high series resistance, never leave it
connected unattended, and do not connect it together with the reader.

## References

- [Usenet thread from 2004](https://groups.google.com/g/it.hobby.elettronica.digitale/c/zvxat-jJgZs) (Italian), the only
  earlier public description we found; compared in PROTOCOL.md
- Wiring diagrams: Immergas *Victrix Zeus 20-27*, Czech manual, section 3.1, p. 45; *Victrix Zeus 27*, Italian manual 1.017965,
  section 3.1, p. 21; *Victrix Zeus 25/32*, ST.003654/009, p. 82-83
- [ST62T40B datasheet](https://www.farnell.com/datasheets/69961.pdf)

## License

[MIT](LICENSE). No warranty of any kind.
