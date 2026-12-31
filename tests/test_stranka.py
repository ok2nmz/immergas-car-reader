"""Ovládání teploty na stránce čtečky v opravdovém prohlížeči proti napodobené čtečce."""
import http.server
import json
import re
import shutil
import subprocess
import threading
from pathlib import Path
from urllib.parse import parse_qs, urlparse

import pytest

KOD = (Path(__file__).resolve().parents[1] / "firmware/car_wemos/car_wemos.ino").read_text(encoding="utf-8")
STRANKA = KOD.split('STRANKA[] PROGMEM = R"html(')[1].split(')html"')[0]
CHROME = shutil.which("google-chrome") or shutil.which("chromium") or shutil.which("chromium-browser")
pytestmark = pytest.mark.skipif(not CHROME, reason="bez Chrome")


def spust(tmp_path, kroky, heslo=True, **zmena):
    """kroky = JavaScript s funkcemi klik(id), cekej(ms), zapis(); vrátí zápisy a požadavky na nastavení."""
    s = dict(uptime_s=100, linka_ok=True, stari_ms=300, zprava="6F 01 7B F4 01 58 0A", stav_kotle="topeni", setpoint_c=19.6, mistnost_c=19.8,
             topna_voda_c=25.2, cyklu=1, chyb=0, ztrat=0, uroven=0, rizeni="klid", rizeni_duvod="", stisku=0, cil_c=None)
    s.update(zmena)
    posty, zbyva = [], [0]

    class H(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass

        def odpovez(self, kod, telo, typ="application/json"):
            self.send_response(kod)
            self.send_header("Content-Type", typ + "; charset=utf-8")
            self.end_headers()
            self.wfile.write(telo.encode())

        def do_GET(self):
            if self.path.startswith("/api/state"):
                if s["rizeni"] == "bezi":
                    zbyva[0] -= 1
                    if zbyva[0] <= 0:
                        s.update(rizeni="hotovo", setpoint_c=s["cil_c"])
                self.odpovez(200, json.dumps(s))
            elif self.path.startswith("/api/historie"):
                self.odpovez(200, "cas,uptime_s\n", "text/csv")
            else:
                self.odpovez(200, STRANKA + "<script>const L=[],klik=i=>$(i).click(),cekej=ms=>new Promise(r=>setTimeout(r,ms)),"
                             "zapis=()=>L.push([$('o').hidden,$('oc').textContent,$('op').disabled,$('ox').hidden,$('os').textContent]);"
                             "(async()=>{await cekej(1500);" + kroky + ";const p=document.createElement('pre');p.id='vysledek';p.textContent=JSON.stringify(L);document.body.append(p)})()</script>", "text/html")

        def do_POST(self):
            q = parse_qs(urlparse(self.path).query)
            posty.append((urlparse(self.path).path, {k: v[0] for k, v in q.items()}, self.headers.get("X-CAR")))
            if not heslo:
                return self.odpovez(401, "")
            if "stop" in q:
                s.update(rizeni="chyba", rizeni_duvod="zruseno")
            else:
                s.update(rizeni="bezi", cil_c=float(q["c"][0]))
                zbyva[0] = 4
            self.odpovez(202, json.dumps({k: s[k] for k in ("rizeni", "rizeni_duvod", "stisku", "cil_c")}))

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    try:
        dom = subprocess.run([CHROME, "--headless=new", "--no-sandbox", "--disable-gpu", f"--user-data-dir={tmp_path}/chrome", "--virtual-time-budget=30000",
                              "--dump-dom", f"http://127.0.0.1:{srv.server_port}/"], capture_output=True, text=True, timeout=60).stdout
    finally:
        srv.shutdown()
    m = re.search(r'<pre id="vysledek">(.*?)</pre>', dom)
    assert m, dom[-1500:]
    return json.loads(m[1]), posty


def test_klikani_posle_jeden_cil(tmp_path):
    z, p = spust(tmp_path, "zapis();klik('op');klik('op');klik('op');klik('om');zapis();await cekej(2600);zapis();await cekej(6000);zapis()")
    assert p == [("/api/setpoint", {"c": "20.0"}, "1")]
    assert z[0][:4] == [False, "19,6 °C", False, True]
    assert z[1][1] == "20,0 °C"
    assert z[2][1] == "20,0 °C" and z[2][3] is False and "19,6" in z[2][4]  # během nastavování cíl a současná hodnota
    assert z[3][1] == "20,0 °C" and z[3][3] is True


def test_zruseni(tmp_path):
    z, p = spust(tmp_path, "klik('op');await cekej(2000);klik('ox');await cekej(1500);zapis()")
    assert [x[1] for x in p] == [{"c": "19.8"}, {"stop": "1"}]
    assert z[0][1] == "19,6 °C" and z[0][4] == "Zrušeno."


def test_spatne_heslo(tmp_path):
    z, p = spust(tmp_path, "klik('op');await cekej(3000);zapis()", heslo=False)
    assert len(p) == 1 and z[0][1] == "19,6 °C" and "hesla" in z[0][4]


@pytest.mark.parametrize("zmena, tlacitko", [({"setpoint_c": 23.0}, "op"), ({"setpoint_c": 12.0}, "om"), ({"setpoint_c": 5.0}, "op")])
def test_mimo_rozsah_nic_neposle(tmp_path, zmena, tlacitko):
    z, p = spust(tmp_path, f"klik('{tlacitko}');await cekej(2500);zapis()", **zmena)
    assert p == [] and "12 až 23" in z[0][4]


@pytest.mark.parametrize("zmena", [{"linka_ok": False}, {"setpoint_c": None}])
def test_bez_dat_nejde_ovladat(tmp_path, zmena):
    z, p = spust(tmp_path, "klik('op');await cekej(2500);zapis()", **zmena)
    assert p == [] and z[0][2] is True


@pytest.mark.parametrize("vypadek", ["D.linka_ok=false", "D=null", "T0-=10000", "Date.now=(x=>()=>x()+60000)(Date.now)"])
def test_stary_klik_se_neposle(tmp_path, vypadek):
    # Výpadek dat, čtečky nebo uspaný telefon mezi klikem a odesláním.
    z, p = spust(tmp_path, f"f=async()=>{{}};klik('op');await cekej(1200);{vypadek};await cekej(600);zapis()")
    assert p == [] and (vypadek == "D=null" or "Neodesláno" in z[0][4])


def test_hlaska_zmizi(tmp_path):
    z, _ = spust(tmp_path, "klik('op');zapis();await cekej(10000);zapis()", setpoint_c=23.0)
    assert "12 až 23" in z[0][4] and "přepnutí programu" in z[1][4]


def test_deska_bez_tlacitek_ovladani_neukaze(tmp_path):
    z, _ = spust(tmp_path, "zapis()", rizeni=None)
    assert z[0][0] is True
