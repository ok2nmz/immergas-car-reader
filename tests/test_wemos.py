"""Firmware WeMos na PC: dekodér proti umělé lince a celý sketch s náhradami Arduina."""
import pathlib
import random
import re
import shutil
import subprocess
import sys

import pytest

ZDE = pathlib.Path(__file__).parent / "wemos"
pytestmark = pytest.mark.skipif(not shutil.which("g++"), reason="chybí g++")


def preloz(tmp, zdroj, *extra):
    cil = tmp / "program"
    subprocess.run(["g++", "-std=c++17", "-g", "-fsanitize=address,undefined", "-include", "algorithm", "-DESP8266",
                    "-I", str(ZDE / "stub"), "-I", str(ZDE.parents[1] / "firmware/car_wemos"), *extra, "-o", str(cil), str(ZDE / zdroj)], check=True)
    return str(cil)


@pytest.fixture(scope="module")
def sim(tmp_path_factory):
    return preloz(tmp_path_factory.mktemp("sim"), "sim.cpp")


@pytest.fixture(scope="module")
def prehraj(tmp_path_factory):
    return preloz(tmp_path_factory.mktemp("prehraj"), "prehraj.cpp")


@pytest.mark.parametrize("pripad", ["bezna", "preteceni", "zdrzeni", "klid", "historie", "wifi", "poskozene", "rezim", "neznamy_rezim", "tepla_voda", "historie_49dni", "prechod_rezimu", "teploty", "radio", "radio2", "faze", "historie_od"])
def test_firmware(sim, pripad):
    r = subprocess.run([sim, pripad], capture_output=True, text=True, timeout=200)
    assert r.returncode == 0, r.stdout + r.stderr


def test_nastavovani_tlacitky(tmp_path):
    r = subprocess.run([preloz(tmp_path, "tlacitka.cpp")], capture_output=True, text=True, timeout=100)
    assert r.returncode == 0, r.stdout[:2000]


@pytest.mark.parametrize("pripad", ["spanek", "vykon", "slabe", "dhcp", "setpoint", "bezna", "klid", "historie", "radio", "radio2", "wifi"])
def test_spanek_celeho_cipu(tmp_path_factory, pripad):
    """Totéž s lehkým spánkem, jak ho má ESP32-C3."""
    p = tmp_path_factory.getbasetemp() / "spanek"
    if not p.exists():
        p.mkdir()
        preloz(p, "sim.cpp", "-DSIM_SPANEK")
    r = subprocess.run([str(p / "program"), pripad], capture_output=True, text=True, timeout=200)
    assert r.returncode == 0, r.stdout + r.stderr


def test_poskozeny_posledni_bit_se_neprijme(tmp_path):
    r = subprocess.run([preloz(tmp_path, "posledni.cpp")], capture_output=True, text=True, check=True).stdout
    prijate = re.findall(r"puls \d+ us: ((?:[0-9A-F]{2} ?){7})", r)
    assert prijate and all(p.split() == "6F 64 78 F4 01 58 0A".split() for p in prijate), r
    assert "ostatni bity falesne: 0" in r


def test_stranka_popisuje_json():
    kod = (ZDE.parents[1] / "firmware/car_wemos/car_wemos.ino").read_text(encoding="utf-8")
    stranka = kod.split("STRANKA[] PROGMEM")[1].split(')html"')[0]
    assert 'href="/api/state"' in stranka and 'href="/api/historie"' in stranka
    popis = " ".join(re.findall(r"<dt>(.*?)</dt>", stranka)) + stranka.split("<dl>")[1].split("</dl>")[0]
    pole = set(re.findall(r'(?:petiny|cislo)\("(\w+)"', kod)) | {"linka_ok", "stari_ms", "zprava", "klid_s", "stav_kotle", "car_zada_topeni"}
    assert [p for p in pole if p not in popis] == []


def test_heslo_se_nikde_nevypisuje():
    kod = (ZDE.parents[1] / "firmware/car_wemos/car_wemos.ino").read_text(encoding="utf-8")
    vypisy = re.findall(r"(?:Serial\.print\w*|pis|web\.send\w*|snprintf)\((?:[^;]|\n)*?;", kod)
    assert vypisy
    for v in vypisy:
        assert "nast.klic" not in v and "nast.heslo" not in v.replace("nast.heslo[0] ?", ""), v


def test_nahravani_pres_wifi_dostane_sve_hlavicky():
    # collectHeaders v ESP32 WebServer nahrazuje dřívější seznam. HTTPUpdateServer porovnává Origin s Host, jinak vrátí 401.
    slozka = ZDE.parents[1] / "firmware/car_wemos"
    c3 = (slozka / "deska.h").read_text(encoding="utf-8").split("CONFIG_IDF_TARGET_ESP32C3")[1]
    seznam, n = re.search(r"\*h\[\] = \{(.*?)\};\s*w\.collectHeaders\(h, (\d+)\);", c3).groups()
    assert re.findall(r'"([\w-]+)"', seznam) == ["X-CAR", "Origin", "Host"] and int(n) == 3
    assert (slozka / "car_wemos.ino").read_text(encoding="utf-8").count("collectHeaders") == 0


def test_vstup_nikdy_neni_vystup():
    slozka = ZDE.parents[1] / "firmware/car_wemos"
    kod = "".join((slozka / x).read_text(encoding="utf-8") for x in ("car_wemos.ino", "deska.h", "car_dekoder.h"))
    kod = re.sub(r"//.*", "", kod)
    # Jediné výstupy jsou tranzistory u tlačítek + a −, a to na jednom místě. Vstup z linky výstupem být nesmí.
    i = kod.index("static inline void pripravTlacitka() {\n")
    j = kod.index("\n}\n", kod.index("static inline void tlacitko(int smer)"))
    kod, tlac = kod[:i] + kod[j:], kod[i:j]
    assert re.findall(r"pinMode\(([^)]*)\)", tlac) == ["p, OUTPUT"] and "for (uint8_t p : {TLAC_PLUS, TLAC_MINUS})" in tlac and "VSTUP" not in tlac
    assert re.findall(r"digitalWrite\((\w+)", tlac) == ["p", "TLAC_PLUS", "TLAC_MINUS"]
    assert "TLAC_PLUS = 0, TLAC_MINUS = 1;" in kod
    assert re.findall(r"pinMode\(([^)]*)\)", kod) == ["VSTUP, INPUT"]
    assert not re.search(r"digitalWrite|analogWrite|GPOS|GPES|GPIO_OUT|GPIO_ENABLE|gpio_set(?!_intr_type)|gpio_pull|gpio_config|gpio_reset|ledc|INPUT_PULL|tone\(", kod)
    assert re.findall(r"VSTUP = (\d+);", kod) == ["12", "3"]


def umely_zaznam(cyklu, zakmity=False):
    """Vymyšlený záznam ve formátu car_monitor.py: kanál 1 = přijímač (bod 2), kanál 0 = vysílač termostatu (bod 3)."""
    rnd, prvek, hrany, zpravy = random.Random(7), 6135, [], []
    for c in range(cyklu):
        druh = (0, 1, 3, 2)[c % 4]
        voda = 400 + abs(c % 400 - 200)
        b = [111 if druh in (0, 3) else 40, (100, 110, 0, 1)[druh], 0x78 | druh, 0xF4, 1, voda & 255, 2 << 2 | voda >> 8]
        zpravy.append(b)
        for i in range(56):
            v, t = b[i // 8] >> (7 - i % 8) & 1, 1_000_000 + c * 1_567_000 + i * 4 * prvek
            # 0 = 0011, 1 = 0101; termostat vysílá jen první tři bajty jako 1000 a 0100
            for kanal, prvky in ((1, (0, v, 1 - v, 1)),) + (((0, (1 - v, v, 0, 0)),) if i < 24 else ()):
                for k, u in enumerate(prvky):
                    hrany.append((t + k * prvek, kanal, u))
    out, uroven = ["M,0,umely zaznam", "H,0,0,0", "H,0,1,1"], [0, 1]
    for t, kanal, u in sorted(hrany):
        if u != uroven[kanal]:
            uroven[kanal] = u
            t += rnd.randint(-300, 300)
            out.append(f"H,{t},{kanal},{u}")
            if zakmity and kanal == 1 and rnd.random() < 0.02:
                out += [f"H,{t + 2500},1,{1 - u}", f"H,{t + 2900},1,{u}"]
    return out, zpravy


@pytest.mark.parametrize("zakmity", [False, True])
@pytest.mark.parametrize("posun", ["0", "3994967296"])  # druhý posun: micros() přeteče po 300 s
def test_umely_zaznam(prehraj, zakmity, posun):
    zaznam, zpravy = umely_zaznam(400, zakmity)
    zaznam = [r for r in zaznam if int(r.split(",")[1]) == 0 or int(r.split(",")[1]) > 1_400_000]  # začátek uprostřed zprávy
    hrany = "".join(f"{x[1]} {x[3]}\n" for x in (r.split(",") for r in zaznam) if x[0] == "H" and x[2] == "1")
    r = subprocess.run([prehraj, posun], input=hrany, capture_output=True, text=True, check=True)
    assert [[int(x, 16) for x in radek.split()] for radek in r.stdout.splitlines()] == zpravy[1:]
    cyklu, chyb, zakmitu = map(int, r.stderr.split())
    assert cyklu == 399 and chyb <= 1 and (zakmitu > 0) == zakmity


def test_python_dekoder_cte_totez(tmp_path):
    zaznam, zpravy = umely_zaznam(40)
    soubor = tmp_path / "zaznam.csv"
    soubor.write_text("\n".join(zaznam + ["P,20000000,zkouška"]) + "\n", encoding="utf-8")
    nastroje = ZDE.parents[1] / "tools"
    sys.path.insert(0, str(nastroje))
    import car_cykly
    cykly, poznamky = car_cykly.cycles(str(soubor))
    assert [b for _, b in cykly] == zpravy
    assert poznamky == [(20.0, "zkouška")]
    r = subprocess.run([sys.executable, str(nastroje / "car_prehled.py"), str(soubor)], capture_output=True, text=True, check=True, encoding="utf-8")
    assert "40 cyklů, celých 40" in r.stdout and "zkouška" in r.stdout
