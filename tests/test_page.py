"""Temperature controls on the reader web page in a real browser against a mock reader."""
import http.server
import json
import re
import shutil
import subprocess
import threading
from pathlib import Path
from urllib.parse import parse_qs, urlparse

import pytest

CODE = (Path(__file__).resolve().parents[1] / "firmware/car_reader/car_reader.ino").read_text(encoding="utf-8")
PAGE = CODE.split('PAGE[] PROGMEM = R"html(')[1].split(')html"')[0]
CHROME = shutil.which("google-chrome") or shutil.which("chromium") or shutil.which("chromium-browser")
pytestmark = pytest.mark.skipif(not CHROME, reason="no Chrome")


def run_page(tmp_path, steps, auth=True, **overrides):
    """steps = JavaScript using click(id), wait(ms), record(); returns recorded snapshots and setpoint requests."""
    s = dict(uptime_s=100, link_ok=True, age_ms=300, message="6F 01 7B F4 01 58 0A", boiler_state="heating", setpoint_c=19.6, room_c=19.8,
             heating_water_c=25.2, cycles=1, errors=0, drops=0, level=0, control="idle", control_reason="", presses=0, target_c=None)
    s.update(overrides)
    posts, left = [], [0]

    class H(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass

        def reply(self, code, body, ctype="application/json"):
            self.send_response(code)
            self.send_header("Content-Type", ctype + "; charset=utf-8")
            self.end_headers()
            self.wfile.write(body.encode())

        def do_GET(self):
            if self.path.startswith("/api/state"):
                if s["control"] == "running":
                    left[0] -= 1
                    if left[0] <= 0:
                        s.update(control="done", setpoint_c=s["target_c"])
                self.reply(200, json.dumps(s))
            elif self.path.startswith("/api/history"):
                self.reply(200, "time,uptime_s\n", "text/csv")
            else:
                self.reply(200, PAGE + "<script>const L=[],click=i=>$(i).click(),wait=ms=>new Promise(r=>setTimeout(r,ms)),"
                           "record=()=>L.push([$('ctl').hidden,$('ct').textContent,$('cp').disabled,$('cx').hidden,$('cs').textContent]);"
                           "(async()=>{await wait(1500);" + steps + ";const p=document.createElement('pre');p.id='result';p.textContent=JSON.stringify(L);document.body.append(p)})()</script>", "text/html")

        def do_POST(self):
            q = parse_qs(urlparse(self.path).query)
            if self.path in ("/api/price", "/api/home-password"):
                body = self.rfile.read(int(self.headers.get("Content-Length") or 0)).decode()
                posts.append((self.path, {k: v[0] for k, v in parse_qs(body, keep_blank_values=True).items()}, self.headers.get("X-CAR")))
                return self.reply(200 if auth else 401, "Saved.", "text/plain")
            posts.append((urlparse(self.path).path, {k: v[0] for k, v in q.items()}, self.headers.get("X-CAR")))
            if not auth:
                return self.reply(401, "")
            if "hold" in q:
                s.update(hold=q["hold"] != ["0"], hold_c=float(q["c"][0]) if "c" in q else None, hold_by="page", hold_s=None, program_c=19.6)
            if q.get("hold") == ["0"]:
                pass
            elif "stop" in q:
                s.update(control="error", control_reason="cancelled")
            else:
                s.update(control="running", target_c=float(q["c"][0]))
                left[0] = 4
            self.reply(202, json.dumps({k: s[k] for k in ("control", "control_reason", "presses", "target_c", "hold", "hold_c", "hold_by", "hold_s", "program_c") if k in s}))

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    try:
        dom = subprocess.run([CHROME, "--headless=new", "--no-sandbox", "--disable-gpu", f"--user-data-dir={tmp_path}/chrome", "--virtual-time-budget=30000",
                              "--dump-dom", f"http://127.0.0.1:{srv.server_port}/"], capture_output=True, text=True, timeout=60).stdout
    finally:
        srv.shutdown()
    m = re.search(r'<pre id="result">(.*?)</pre>', dom)
    assert m, dom[-1500:]
    return json.loads(m[1]), posts


def test_clicks_send_one_target(tmp_path):
    r, p = run_page(tmp_path, "record();click('cp');click('cp');click('cp');click('cm');record();await wait(2600);record();await wait(6000);record()")
    assert p == [("/api/setpoint", {"c": "20.0"}, "1")]
    assert r[0][:4] == [False, "19.6 °C", False, True]
    assert r[1][1] == "20.0 °C"
    assert r[2][1] == "20.0 °C" and r[2][3] is False and "19.6" in r[2][4]  # during setting: target and current value
    assert r[3][1] == "20.0 °C" and r[3][3] is True


def test_cancel(tmp_path):
    r, p = run_page(tmp_path, "click('cp');await wait(2000);click('cx');await wait(1500);record()")
    assert [x[1] for x in p] == [{"c": "19.8"}, {"stop": "1"}]
    assert r[0][1] == "19.6 °C" and r[0][4] == "Cancelled."


def test_wrong_password(tmp_path):
    r, p = run_page(tmp_path, "click('cp');await wait(3000);record()", auth=False)
    assert len(p) == 1 and r[0][1] == "19.6 °C" and "password" in r[0][4]


@pytest.mark.parametrize("overrides, button", [({"setpoint_c": 23.0}, "cp"), ({"setpoint_c": 12.0}, "cm"), ({"setpoint_c": 5.0}, "cp")])
def test_out_of_range_sends_nothing(tmp_path, overrides, button):
    r, p = run_page(tmp_path, f"click('{button}');await wait(2500);record()", **overrides)
    assert p == [] and "12 to 23" in r[0][4]


@pytest.mark.parametrize("overrides", [{"link_ok": False}, {"setpoint_c": None}])
def test_no_control_without_data(tmp_path, overrides):
    r, p = run_page(tmp_path, "click('cp');await wait(2500);record()", **overrides)
    assert p == [] and r[0][2] is True


@pytest.mark.parametrize("outage", ["D.link_ok=false", "D=null", "T0-=10000", "Date.now=(x=>()=>x()+60000)(Date.now)"])
def test_stale_click_not_sent(tmp_path, outage):
    # Data drop, reader outage, or sleeping phone between click and send.
    r, p = run_page(tmp_path, f"f=async()=>{{}};click('cp');await wait(1200);{outage};await wait(600);record()")
    assert p == [] and (outage == "D=null" or "Not sent" in r[0][4])


def test_notice_disappears(tmp_path):
    r, _ = run_page(tmp_path, "click('cp');record();await wait(10000);record()", setpoint_c=23.0)
    assert "12 to 23" in r[0][4] and "schedule change" in r[1][4]


def test_hold(tmp_path):
    r, p = run_page(tmp_path, "L.push($('ch').checked);click('cp');click('cp');click('ch');await wait(7000);L.push([$('ch').checked,$('cs').textContent]);click('ch');await wait(2500);L.push([$('ch').checked,$('cs').textContent])", hold=False)
    assert p == [("/api/setpoint", {"c": "20.0", "hold": "forever"}, "1"), ("/api/setpoint", {"hold": "0"}, "1")]
    assert r[0] is False and r[1] == [True, "Holding 20.0 °C. Thermostat would want 19.6 °C."] and r[2][0] is False and "schedule change" in r[2][1]


def test_hold_by_home_automation(tmp_path):
    r, p = run_page(tmp_path, "record();click('cm');await wait(2500)", setpoint_c=25.0, hold=True, hold_c=25.0, hold_by="home", hold_s=7500, program_c=20.0)
    assert r[0][4] == "Holding 25.0 °C, set by home automation, 2 h 5 min left. Thermostat would want 20.0 °C." and p[0][1] == {"c": "23.0"}


def test_hold_with_wrong_password_stays_off(tmp_path):
    r, _ = run_page(tmp_path, "click('ch');await wait(2500);L.push([$('ch').checked,$('cs').textContent])", auth=False, hold=False)
    assert r[0][0] is False and "password" in r[0][1]


GAS = dict(gas_m3h=0.5, gas_cost_h=0.75, gas_today_m3=2.5, gas_today_cost=3.75, gas_today_since="00:00", gas_price=1.5, gas_currency="EUR")
SHOW = "L.push([$('gv').textContent,$('gd').textContent,$('sr').textContent,$('gs').hidden,$('fp').hidden])"


def test_gas(tmp_path):
    r, _ = run_page(tmp_path, SHOW, **GAS)
    assert r[0] == ["0.50 m³/h, 0.75 EUR/h", "Today 2.50 m³, 3.75 EUR since 00:00 (price 1.50 EUR/m³)", "", False, False]
    r, _ = run_page(tmp_path, SHOW, **{**GAS, "gas_m3h": None, "gas_cost_h": None})
    assert r[0][0] == "–" and r[0][1].startswith("Today 2.50")


def test_gas_without_price_shows_no_currency(tmp_path):
    r, _ = run_page(tmp_path, SHOW, **{**GAS, "gas_cost_h": None, "gas_today_cost": None, "gas_price": None, "gas_currency": None})
    assert r[0][:2] == ["0.50 m³/h", "Today 2.50 m³ since 00:00"]


def test_gas_switched_off_is_hidden(tmp_path):
    r, _ = run_page(tmp_path, SHOW, **dict.fromkeys(GAS))
    assert r[0][1] == "" and r[0][3:] == [True, True]


@pytest.mark.parametrize("auth", [True, False])
def test_gas_price(tmp_path, auth):
    r, p = run_page(tmp_path, "$('fp').m3.value='1,75';$('fp').requestSubmit();await wait(500);" + SHOW, auth=auth, **GAS)
    assert p == [("/api/price", {"m3": "1.75"}, "1")]
    assert r[0][2] == ("Saved." if auth else "Not possible without the upload password.")


@pytest.mark.parametrize("auth", [True, False])
def test_home_password(tmp_path, auth):
    r, p = run_page(tmp_path, "$('fh').new.value='secret word&1';$('fh').requestSubmit();await wait(500);L.push([$('se').hidden,$('sr').textContent])", auth=auth)
    assert p == [("/api/home-password", {"new": "secret word&1"}, "1")]
    assert r[0] == [False, "Saved." if auth else "Not possible without the upload password."]


def test_board_without_buttons_hides_controls(tmp_path):
    r, _ = run_page(tmp_path, "record()", control=None)
    assert r[0][0] is True
