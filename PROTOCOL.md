# CAR link protocol, as observed

Everything here comes from listening to **one** boiler with an outdoor sensor and **one** CAR thermostat (Honeywell CS0164F
board, ST62T40B) over two days: more than 25,000 messages, decoded by three independently written decoders
with the same result. It is not a manufacturer specification. The boiler model has not been confirmed from its rating plate.

Confidence labels:

- **Verified**: compared with the thermostat display, or followed a deliberate change of a setting. On this one installation.
- **Likely**: fits the observations, but was not tested directly.
- **Unknown**: seen, or expected, but not explained.

## Physical layer

- Two wires carry both the thermostat's supply and the data. All measurements were made at logic level **inside the
  thermostat**. The signal on the wires themselves was not measured.
- Receiver output (point 2, collector of the BC847): idles at 5 V, carries both directions. This is the reader's input.
- Transmitter (point 3, microcontroller pin): idles at 0 V, carries only the thermostat.
- One element lasts 6.12 to 6.14 ms. An 8-bit timer overflow at 4 MHz (12 × 8 × 256 / 4 MHz = 6.144 ms) would explain it.
- One bit = 4 elements. At point 2, `0011` = 0 and `0101` = 1: start, two complementary elements, stop. At point 3 the same
  bits appear as `1000` = 0 and `0100` = 1. Each bit carries its own complement; no other checksum was found.
- One message = 56 bits = 7 bytes, most significant bit first, followed by about 200 ms of idle. Period 1.567 s.
- The thermostat supplies bytes 1 to 3, the boiler bytes 4 to 7.
- *Likely:* the boiler starts every bit and the thermostat fills in its data. Concluded from timing, not measured.

## Message

Byte 3 is `011T rrdd`: T = thermostat asks for heat, rr = mode, dd = message kind. Kinds follow in the order 0, 1, 3, 2, so
a full set takes 6.3 s. Bytes are numbered from 1; `b4` means byte 4.

| Byte | Kind | Meaning | Conversion | Confidence |
|---|---|---|---|---|
| 1 | 0, 3, or 1, 2 after some restarts ([correction](#correction-byte-1-is-not-tied-to-the-message-kind)) | domestic hot water setting | 0.63 × x − 20.1 °C | **Verified** at 5 knob positions, 35 to 60 °C, error up to 1 °C |
| 1 | the other two kinds | requested heating water temperature | about 25 + 0.95 × x °C (0 to 63 = 25 to 85 °C) | **Likely.** Compared only with settled water temperature at x = 0, 46 and 47 |
| 2 | 0 | room temperature | x / 5 °C | **Likely.** Agrees with the display, no controlled test |
| 2 | 1 | room setpoint | x / 5 °C | **Verified** by changing it |
| 2 | 2, 3 | always `00` and `01` respectively | | **Unknown** |
| 3, bit T | all | heat request | 1 = heat | **Verified** by changing it |
| 3, bits rr | all | mode `10` = moon | | **Likely**, from a note made while recording |
| 3, bits rr | all | mode `01` = sun | | **Likely**, inferred from a scheduled switch; not checked on the display |
| 5 and 4 | all | outdoor temperature | (b5 × 256 + b4 − 400) / 10 °C | **Verified** to 0.1 °C, but only at two adjacent values. b5 was always `01`, the rest is extrapolated |
| 7 (bits 1, 0) and 6 | all | heating water temperature | ((b7 & 3) × 256 + b6 − 50) / 10 °C | **Verified** to 0.1 °C at 9 values between about 26 and 47 °C. Higher values are extrapolated |
| 7 (bits 3, 2) | all | boiler state: `00` idle, `10` heating, `01` hot water tank | | **Verified** by controlled changes |

The boiler state follows the request about one message later. The hot water state also occurs without a heat request.

### Hot water calibration

| Thermostat display | 35 °C | 45 °C | 50 °C | 55 °C | 60 °C |
|---|---|---|---|---|---|
| Byte 1, kinds 0 and 3 | 87 | 104 to 105 | 111 | 119 | 127 |

### Worked example (made-up values)

`28 6E 79 F4 01 58 0A`

- `79` = `0111 1001`: heat requested, mode `10`, kind 1
- `28` = 40: requested water about 63 °C (estimated scale); `6E` = 110: room setpoint 22.0 °C
- `F4`, `01`: (256 + 244 − 400) / 10 = 10.0 °C outdoors
- `58`, `0A`: state `10` = heating; (2 × 256 + 88 − 50) / 10 = 55.0 °C heating water

## Gaps

1. **Boiler fault code.** No fault reported by the boiler was recorded. Candidates are the upper bits of b5 and b7, always 0
   so far, or a different content of the bytes. It can only be recognised during a real fault.
2. **Flame, burner power, water pressure.** Not found, probably not sent here. Ignition only shows as rising water
   temperature.
3. Byte 2 of kinds 2 and 3, modes `00` and `11`, and behaviour without an outdoor sensor.
4. The tank temperature was not found in the messages, only its setting.
5. The real signal on the wires: carrier, levels, who provides the clock. Not needed for reading. It would be needed for
   transmitting, which this project does not do.
6. Everything applies to one boiler and one thermostat.

What the firmware does with this: it returns `null` for thermostat values in modes `00` and `11`, for an outdoor temperature
when the upper bits of b5 are set or the result is above 60 °C, and for the hot water setting outside about 33 to 62 °C. ESP32-C3 support only compiles;
it has never run on a chip.

## Circuit

[docs/bus-interface.svg](docs/bus-interface.svg) was traced from photographs of both sides of one board. It has **not been
verified with an ohmmeter**. The capacitor values and the exact receiver pin of the microcontroller are not known.

## Comparison with a 2004 description

An anonymous contributor to an Italian newsgroup
[described the link in 2004](https://groups.google.com/g/it.hobby.elettronica.digitale/c/zvxat-jJgZs). In our own words:

| 2004 claim | Our observation |
|---|---|
| 3 bytes to the boiler, then 4 to the thermostat, about every 1.6 s | agrees |
| elements of about 6.15 ms; each bit has a start, a check and a stop | agrees |
| the boiler starts | agrees with the timing, not measured |
| the answer includes limits and an error code | not found |
| amplitude-modulated carrier of 50 to 70 kHz on a 24 V supply | not checked |

## Correction: byte 1 is not tied to the message kind

Byte 1 alternates between the hot water setting and the requested heating water temperature. Which of them comes with which kind
depends on how the thermostat was powered up: in our recordings the hot water setting came with kinds 0 and 3 at first, and with
kinds 1 and 2 after a restart. Tell them apart by size instead. The request never exceeded 54 and the hot water setting was never
below 87; the firmware uses 75 as the limit. Byte 2 did stay with its kind.

Shortly after power-up the thermostat reports a setpoint of 5.0 °C with mode 00, and the boiler reports an outdoor value of 0.
These are start-up values, not measurements.
