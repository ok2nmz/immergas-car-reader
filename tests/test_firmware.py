"""Firmware on PC: decoder against a synthetic link and the full sketch with Arduino stubs."""
import pathlib
import random
import re
import shutil
import subprocess
import sys

import pytest

HERE = pathlib.Path(__file__).parent / "firmware"
pytestmark = pytest.mark.skipif(not shutil.which("g++"), reason="missing g++")


def compile_bin(tmp, src, *extra):
    out = tmp / "program"
    subprocess.run(["g++", "-std=c++17", "-g", "-fsanitize=address,undefined", "-include", "algorithm", "-DESP8266",
                    "-I", str(HERE / "stub"), "-I", str(HERE.parents[1] / "firmware/car_reader"), *extra, "-o", str(out), str(HERE / src)], check=True)
    return str(out)


@pytest.fixture(scope="module")
def sim(tmp_path_factory):
    return compile_bin(tmp_path_factory.mktemp("sim"), "sim.cpp")


@pytest.fixture(scope="module")
def replay(tmp_path_factory):
    return compile_bin(tmp_path_factory.mktemp("replay"), "replay.cpp")


@pytest.mark.parametrize("case", ["normal", "overflow", "delay", "idle", "history", "wifi", "corrupt", "mode", "unknown_mode", "hot_water", "history_49days", "mode_switch", "temperatures", "radio", "radio2", "phase", "history_since", "gas_off"])
def test_firmware(sim, case):
    r = subprocess.run([sim, case], capture_output=True, text=True, timeout=200)
    assert r.returncode == 0, r.stdout + r.stderr


def test_button_control(tmp_path):
    r = subprocess.run([compile_bin(tmp_path, "buttons.cpp")], capture_output=True, text=True, timeout=100)
    assert r.returncode == 0, r.stdout[:2000]


def test_hold_temperature(tmp_path):
    r = subprocess.run([compile_bin(tmp_path, "hold.cpp", "-O2", "-fno-sanitize=all")], capture_output=True, text=True, timeout=300)
    assert r.returncode == 0, r.stdout[:2000]


def test_gas_estimate(tmp_path):
    r = subprocess.run([compile_bin(tmp_path, "gas.cpp")], capture_output=True, text=True, timeout=100)
    assert r.returncode == 0, r.stdout


def test_gas_in_firmware(tmp_path):
    """Made-up coefficients, not from a real house."""
    flags = ("-DGAS_PER_DEGREE=0.02f", "-DGAS_PER_WARMING=0.015f", "-DGAS_TANK=2.0f", "-DGAS_MAX=3.0f", '-DGAS_CURRENCY="EUR"')
    r = subprocess.run([compile_bin(tmp_path, "sim.cpp", *flags), "gas"], capture_output=True, text=True, timeout=200)
    assert r.returncode == 0, r.stdout + r.stderr


@pytest.mark.parametrize("on,off", [(8, 15), (15, 20), (30, 30), (120, 30)])
def test_gas_calibration_from_readme(tmp_path, on, off):
    """Made-up gas use -> coefficients by the steps in README -> the firmware must arrive at the same daily total."""
    rng, water, room, log, left, heating = random.Random(1), 35.0, 21.0, [], 0, False
    for minute in range(72 * 60):
        if left <= 0:
            heating = not heating
            left, goal = (on if heating else off) * rng.uniform(0.7, 1.3), rng.uniform(45, 55)
        water += (goal - water) * 2.5 / on if heating else (28 - water) * 1.2 / off
        log.append((water, heating))
        left -= 1
    # What the meter would show for a boiler that follows the README formula exactly.
    hours = [[0.0, 0.0, 0.0] for _ in range(72)]
    for i, (w, h) in enumerate(log):
        if h and i >= 10:
            a, b = (w - room) / 60, (w - log[i - 10][0]) / 10
            row = hours[i // 60]
            row[0] += a
            row[1] += b
            row[2] += max(0, 0.02 * a + 0.015 * b)
    aa, ab, bb, ag, bg = (sum(r[i] * r[j] for r in hours) for i, j in ((0, 0), (0, 1), (1, 1), (0, 2), (1, 2)))
    det = aa * bb - ab * ab
    k1, k2 = (ag * bb - bg * ab) / det, (bg * aa - ag * ab) / det
    src = tmp_path / "calibrated.cpp"
    src.write_text('#include <cstdio>\n#include "car_gas.h"\nint main() { Gas g; double t; float w, r; int s; '
                   'while (scanf("%lf %f %f %d", &t, &w, &r, &s) == 4) g.message((uint32_t)t, w, r, s, 0, 0); printf("%f", g.today.m3); }')
    exe = tmp_path / "calibrated"
    subprocess.run(["g++", "-std=c++17", "-O2", f"-DGAS_PER_DEGREE={k1:.6f}f", f"-DGAS_PER_WARMING={k2:.6f}f", "-DGAS_TANK=2.0f", "-DGAS_MAX=50.0f",
                    "-I", str(HERE.parents[1] / "firmware/car_reader"), str(src), "-o", str(exe)], check=True)
    lines = "\n".join(f"{1000 + i * 60000 + s * 1500} {w:.4f} {room} {2 if h else 0}" for i, (w, h) in enumerate(log) for s in range(40))
    got = float(subprocess.run([str(exe)], input=lines, capture_output=True, text=True, check=True).stdout)
    assert got == pytest.approx(sum(r[2] for r in hours), rel=0.05)


def test_gas_estimate_ships_switched_off():
    code = (HERE.parents[1] / "firmware/car_reader/gas_config.h").read_text(encoding="utf-8")
    assert dict(re.findall(r"#define (GAS_\w+) (\S+)", code)) == {"GAS_PER_DEGREE": "0.0f", "GAS_PER_WARMING": "0.0f", "GAS_TANK": "0.0f", "GAS_MAX": "0.0f",
                                                                   "GAS_PRICE": "0.0f", "GAS_CURRENCY": '""'}


@pytest.mark.parametrize("case", ["sleep", "power", "weak", "dhcp", "setpoint", "hold", "normal", "idle", "history", "radio", "radio2", "wifi"])
def test_chip_sleep(tmp_path_factory, case):
    """Same with light sleep as on ESP32-C3."""
    p = tmp_path_factory.getbasetemp() / "sleep"
    if not p.exists():
        p.mkdir()
        compile_bin(p, "sim.cpp", "-DSIM_SLEEP")
    r = subprocess.run([str(p / "program"), case], capture_output=True, text=True, timeout=200)
    assert r.returncode == 0, r.stdout + r.stderr


def test_corrupted_last_bit_rejected(tmp_path):
    r = subprocess.run([compile_bin(tmp_path, "last.cpp")], capture_output=True, text=True, check=True).stdout
    accepted = re.findall(r"pulse \d+ us: ((?:[0-9A-F]{2} ?){7})", r)
    assert accepted and all(p.split() == "6F 64 78 F4 01 58 0A".split() for p in accepted), r
    assert "other bits false: 0" in r


def test_page_documents_json():
    code = (HERE.parents[1] / "firmware/car_reader/car_reader.ino").read_text(encoding="utf-8")
    page = code.split("PAGE[] PROGMEM")[1].split(')html"')[0]
    assert 'href="/api/state"' in page and 'href="/api/history"' in page
    doc = " ".join(re.findall(r"<dt>(.*?)</dt>", page)) + page.split("<dl>")[1].split("</dl>")[0]
    fields = set(re.findall(r'(?:fifths|number)\("(\w+)"', code)) | {"link_ok", "age_ms", "message", "idle_s", "boiler_state", "car_heat_request"}
    fields |= set(re.findall(r'\\"((?:gas|hold|program)\w*)\\":', code))
    assert [p for p in fields if p not in doc] == []


def test_password_never_printed():
    code = (HERE.parents[1] / "firmware/car_reader/car_reader.ino").read_text(encoding="utf-8")
    prints = re.findall(r"(?:Serial\.print\w*|emit|web\.send\w*|snprintf)\((?:[^;]|\n)*?;", code)
    assert prints
    for v in prints:
        assert "cfg.key" not in v and "homePassword" not in v and "cfg.password" not in v.replace("cfg.password[0] ?", ""), v


def test_ota_receives_its_headers():
    # collectHeaders in ESP32 WebServer replaces the previous list. HTTPUpdateServer compares Origin with Host, otherwise returns 401.
    folder = HERE.parents[1] / "firmware/car_reader"
    c3 = (folder / "board.h").read_text(encoding="utf-8").split("CONFIG_IDF_TARGET_ESP32C3")[1]
    items, n = re.search(r"\*h\[\] = \{(.*?)\};\s*w\.collectHeaders\(h, (\d+)\);", c3).groups()
    assert re.findall(r'"([\w-]+)"', items) == ["X-CAR", "Origin", "Host"] and int(n) == 3
    assert (folder / "car_reader.ino").read_text(encoding="utf-8").count("collectHeaders") == 0


def test_input_never_output():
    folder = HERE.parents[1] / "firmware/car_reader"
    code = "".join((folder / x).read_text(encoding="utf-8") for x in ("car_reader.ino", "board.h", "car_decoder.h", "car_buttons.h", "car_hold.h", "car_gas.h"))
    code = re.sub(r"//.*", "", code)
    # The only outputs are the transistors across the + and − buttons, in one place. The link input must never be an output.
    i = code.index("static inline void initButtons() {\n")
    j = code.index("\n}\n", code.index("static inline void setButton(int dir)"))
    code, btns = code[:i] + code[j:], code[i:j]
    assert re.findall(r"pinMode\(([^)]*)\)", btns) == ["p, OUTPUT"] and "for (uint8_t p : {BTN_PLUS, BTN_MINUS})" in btns and "INPUT_PIN" not in btns
    assert re.findall(r"digitalWrite\((\w+)", btns) == ["p", "BTN_PLUS", "BTN_MINUS"]
    assert "BTN_PLUS = 0, BTN_MINUS = 1;" in code
    assert re.findall(r"pinMode\(([^)]*)\)", code) == ["INPUT_PIN, INPUT"]
    assert not re.search(r"digitalWrite|analogWrite|GPOS|GPES|GPIO_OUT|GPIO_ENABLE|gpio_set(?!_intr_type)|gpio_pull|gpio_config|gpio_reset|ledc|INPUT_PULL|tone\(", code)
    assert re.findall(r"INPUT_PIN = (\d+);", code) == ["12", "3"]


def synthetic_log(cycles, glitches=False):
    """Synthetic log in car_monitor.py format: channel 1 = receiver (point 2), channel 0 = thermostat transmitter (point 3)."""
    rnd, elem, edges, msgs = random.Random(7), 6135, [], []
    for c in range(cycles):
        kind = (0, 1, 3, 2)[c % 4]
        water = 400 + abs(c % 400 - 200)
        b = [111 if kind in (0, 3) else 40, (100, 110, 0, 1)[kind], 0x78 | kind, 0xF4, 1, water & 255, 2 << 2 | water >> 8]
        msgs.append(b)
        for i in range(56):
            v, t = b[i // 8] >> (7 - i % 8) & 1, 1_000_000 + c * 1_567_000 + i * 4 * elem
            # 0 = 0011, 1 = 0101; thermostat only sends the first three bytes as 1000 and 0100
            for ch, elems in ((1, (0, v, 1 - v, 1)),) + (((0, (1 - v, v, 0, 0)),) if i < 24 else ()):
                for k, u in enumerate(elems):
                    edges.append((t + k * elem, ch, u))
    out, level = ["M,0,synthetic log", "H,0,0,0", "H,0,1,1"], [0, 1]
    for t, ch, u in sorted(edges):
        if u != level[ch]:
            level[ch] = u
            t += rnd.randint(-300, 300)
            out.append(f"H,{t},{ch},{u}")
            if glitches and ch == 1 and rnd.random() < 0.02:
                out += [f"H,{t + 2500},1,{1 - u}", f"H,{t + 2900},1,{u}"]
    return out, msgs


@pytest.mark.parametrize("glitches", [False, True])
@pytest.mark.parametrize("offset", ["0", "3994967296"])  # second offset: micros() wraps after 300 s
def test_synthetic_log(replay, glitches, offset):
    log, msgs = synthetic_log(400, glitches)
    log = [r for r in log if int(r.split(",")[1]) == 0 or int(r.split(",")[1]) > 1_400_000]  # start mid-message
    edges = "".join(f"{x[1]} {x[3]}\n" for x in (r.split(",") for r in log) if x[0] == "H" and x[2] == "1")
    r = subprocess.run([replay, offset], input=edges, capture_output=True, text=True, check=True)
    assert [[int(x, 16) for x in line.split()] for line in r.stdout.splitlines()] == msgs[1:]
    cycles, errors, glitch_count = map(int, r.stderr.split())
    assert cycles == 399 and errors <= 1 and (glitch_count > 0) == glitches


def test_python_decoder_reads_same(tmp_path):
    log, msgs = synthetic_log(40)
    path = tmp_path / "log.csv"
    path.write_text("\n".join(log + ["P,20000000,test"]) + "\n", encoding="utf-8")
    tools = HERE.parents[1] / "tools"
    sys.path.insert(0, str(tools))
    import car_cycles
    cycles, notes = car_cycles.cycles(str(path))
    assert [b for _, b in cycles] == msgs
    assert notes == [(20.0, "test")]
    r = subprocess.run([sys.executable, str(tools / "car_overview.py"), str(path)], capture_output=True, text=True, check=True, encoding="utf-8")
    assert "40 cycles, 40 complete" in r.stdout and "test" in r.stdout
