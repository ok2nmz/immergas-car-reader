#!/usr/bin/env python3
"""Sledování linky termostatu CAR logickým analyzátorem. Stačí Python 3.9+ a sigrok-cli.

  python car_monitor.py test                     zkouška programu bez hardwaru
  python car_monitor.py sleduj                   živé čtení, CH1 = bod 3 (vysílač termostatu), CH2 = bod 2 (přijímač)
  python car_monitor.py rozbor zaznam_....csv    rozbor uloženého záznamu

Při sledování nejdřív změň nastavení, pak napiš poznámku a Enter, třeba:  topeni 45
Rozbor podle poznámek rozdělí záznam na úseky a porovná je. Konec: q a Enter.
Program jen čte, na linku nic neposílá.

POZOR: vypisované bajty NEODPOVÍDAJÍ PROTOCOL.md. Program vznikl před rozluštěním protokolu a hádá opačné pořadí
i polaritu bitů. Popisky RX (CH1) a TX (CH2) a očekávaný klid ve výpisu jsou proti skutečnosti prohozené. Hodí se k uložení hran do CSV, zprávy z něj čte car_prehled.py (přijímač, bod 2, musí být na CH2).
Analyzátor bez napájení může linku stáhnout a vyvolat poruchu E31, viz README.
"""
import argparse
import collections
import datetime
import os
import queue
import random
import shutil
import subprocess
import sys
import tempfile
import threading
import time

ELEMENT_MS = 6.144      # předpokládaná délka prvku
GAP_US = 40_000         # delší ticho na jednom vodiči odděluje zprávy
GLITCH_US = 1000        # kratší zákmit se ignoruje
RATE = 20_000           # vzorků za sekundu
MAX_US = 3_000_000      # delší "zpráva" se násilně uzavře
MIN_LEN = 32            # kratší zpráva (pod jeden bajt) se na bajty nepřevádí
MAX_SHOWN = 40          # nejvíc vypsaných zpráv za minutu, ukládá se vždy vše
NAMES = ("RX", "TX")
IDLE = (1, 0)           # klid: RX 5 V, TX 0 V
PATTERNS = {"opačná": {"1010": 0, "1100": 1}, "stejná": {"1000": 0, "1110": 1}}

# runs = [(aktivní 0/1, délka_us)], whole = před zprávou i po ní bylo ticho
Message = collections.namedtuple("Message", "ch t0 sym runs whole")


class Edges:
    """Z bajtů analyzátoru dělá hrany (t_us, kanál, úroveň) bez krátkých zákmitů."""

    def __init__(self, rate, glitch_us=GLITCH_US):
        self.rate, self.n = rate, 0
        self.need = max(1, int(glitch_us * rate / 1e6))
        self.level = [None, None]
        self.cand = [None, None]    # (úroveň, první vzorek)
        self.glitches = [0, 0]

    def feed(self, data):
        out = []
        for byte in data:
            for ch in (0, 1):
                v = byte >> ch & 1
                c = self.cand[ch]
                if v == self.level[ch]:
                    if c:
                        self.glitches[ch] += 1
                        self.cand[ch] = None
                    continue
                if c is None or c[0] != v:
                    c = self.cand[ch] = (v, self.n)
                if self.n - c[1] + 1 >= self.need:
                    self.level[ch], self.cand[ch] = v, None
                    out.append((int(c[1] * 1e6 / self.rate), ch, v))
            self.n += 1
        return out

    @property
    def now_us(self):
        return int(self.n * 1e6 / self.rate)


class Messages:
    """Skládá hrany jednoho vodiče do zpráv. Původní domněnka: každý směr má vlastní hodiny (neodpovídá PROTOCOL.md)."""

    def __init__(self, ch, element_us=ELEMENT_MS * 1000, idle=None):
        self.ch, self.el, self.idle = ch, element_us, IDLE[ch] if idle is None else idle
        self.active, self.since, self.t0, self.runs = 0, 0, 0, []
        self.clean = False      # před zprávou bylo ticho
        self.edges = self.active_sum = self.forced = 0

    def _close(self, whole):
        runs, self.runs = self.runs, []
        # Zaokrouhluje se každý úsek zvlášť, takže se odchylka hodin nesčítá.
        sym = "".join(str(a) * max(1, round(d / self.el)) for a, d in runs)
        return Message(self.ch, self.t0, sym + "0" * (-len(sym) % 4), runs, whole and self.clean)

    def edge(self, t, level):
        a, done = int(level != self.idle), None
        if a == self.active:
            return None
        self.edges += 1
        if self.active:
            self.active_sum += t - self.since
            self.runs.append((1, t - self.since))
        elif self.runs and t - self.since < GAP_US:
            self.runs.append((0, t - self.since))
        else:
            done = self._close(True) if self.runs else None
            self.t0, self.clean = t, t - self.since >= GAP_US
        self.active, self.since = a, t
        if self.runs and t - self.t0 > MAX_US:
            done = self._close(False)
            self.forced += 1
            self.t0, self.clean = t, False
        return done

    def tick(self, now):
        """Uzavře zprávu, když už je dost dlouho ticho."""
        if self.runs and not self.active and now - self.since >= GAP_US:
            return self._close(True)
        return None

    def finish(self, end):
        """Konec záznamu. Co ještě neskončilo tichem, je neúplné."""
        done = self.tick(end)
        if done or not (self.runs or self.active):
            return done
        if self.active and end > self.since:
            self.runs.append((1, end - self.since))
        return self._close(False) if self.runs else None

    def active_us(self, now):
        return self.active_sum + (now - self.since if self.active else 0)


def decode(sym, parity):
    """Čtveřice start, data, parita, stop -> bajty, nejnižší bit první. Co nesedí, je None."""
    bits = [PATTERNS[parity].get(sym[i:i + 4]) for i in range(0, len(sym), 4)]
    data = []
    for i in range(0, len(bits), 8):
        b = bits[i:i + 8]
        data.append(None if None in b or len(b) < 8 else sum(v << k for k, v in enumerate(b)))
    return bits, data


def score(sym):
    """(parita, podíl čtveřic, které na ni sedí)"""
    best = ("opačná", 0.0)
    for p in PATTERNS:
        bits, _ = decode(sym, p)
        ok = sum(b is not None for b in bits) / len(bits) if bits else 0.0
        if ok > best[1]:
            best = (p, ok)
    return best


def fits(sym):
    """Parita, když zpráva věrohodně sedí na bajty, jinak None. Krátký zákmit sedne náhodou skoro vždy."""
    p, ok = score(sym)
    return p if len(sym) >= MIN_LEN and ok >= 0.9 else None


def hx(v):
    return "--" if v is None else f"{v:02X}"


def describe(sym):
    if len(sym) < MIN_LEN:
        return f"{len(sym)} prvků, příliš krátká na bajt"
    p, ok = score(sym)
    if not fits(sym):
        return f"{len(sym)} prvků, na bajty nesedí ({ok:.0%} čtveřic)"
    return f"{len(sym)} prvků = {' '.join(map(hx, decode(sym, p)[1]))}   (parita {p}, sedí {ok:.0%})"


def byte_diff(old, new):
    return [f"bajt {k + 1}: {hx(a)}→{hx(b)}" + (f" (desítkově {a}→{b})" if None not in (a, b) else "")
            for k, (a, b) in enumerate(zip(old, new)) if a != b]


class Changes:
    """Vrátí nejbližší nedávnou zprávu, když je nová jiná než posledních pár stejně dlouhých."""

    def __init__(self, keep=8):
        self.keep = keep
        self.seen = collections.defaultdict(lambda: collections.deque(maxlen=keep))
        self.total = [0, 0]

    def add(self, m):
        self.total[m.ch] += 1
        q = self.seen[(m.ch, len(m.sym))]
        near = None if m.sym in q else min(q, key=lambda o: sum(a != b for a, b in zip(o, m.sym)), default="")
        q.append(m.sym)
        return near


def show(m, near):
    head = f"[{m.t0 / 1e6:8.2f} s] {NAMES[m.ch]} "
    out = [f"{head}{'změna' if near else 'nová '} {describe(m.sym)}", " " * len(head) + m.sym]
    if near:
        out.append(" " * len(head) + "".join("^" if a != b else " " for a, b in zip(near, m.sym)).rstrip())
    return "\n".join(out)


# ---------- analyzátor ----------
def find_sigrok(path=None):
    cand = [path] if path else [shutil.which("sigrok-cli")] + [
        os.path.join(os.environ[v], "sigrok", "sigrok-cli", "sigrok-cli.exe")
        for v in ("ProgramFiles", "ProgramW6432", "ProgramFiles(x86)") if os.environ.get(v)]
    for c in cand:
        if c and os.path.exists(c):
            return c
    raise SystemExit('Nenašel jsem sigrok-cli. Nainstaluj ho, nebo zadej --sigrok "cesta\\sigrok-cli.exe".')


def from_sigrok(exe, rate, driver="fx2lafw"):
    """Dává kusy vzorků, a když nic nepřichází, každé půl sekundy prázdný kus."""
    cmd = [exe, "-d", driver, "--config", f"samplerate={rate}", "--channels", "D0,D1", "--continuous", "-O", "binary"]
    # Vlastní vstup je nutný: sigrok-cli skončí, jakmile na jeho vstup něco přijde, tedy i poznámka z konzole.
    # Vlastní skupina: Ctrl+C na Windows by jinak dostal i sigrok-cli.
    p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, bufsize=0,
                         creationflags=getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0))
    q, err = queue.Queue(), collections.deque(maxlen=20)

    def pump():
        while True:
            data = p.stdout.read(4096)
            q.put(data)
            if not data:
                return

    def errors():
        for line in p.stderr:
            err.append(line.decode(errors="replace").strip())
    readers = [threading.Thread(target=f, daemon=True) for f in (pump, errors)]
    for r in readers:
        r.start()
    try:
        while True:
            try:
                data = q.get(timeout=0.5)
            except queue.Empty:
                yield b""
                continue
            if not data:
                readers[1].join(2)
                print("\nAnalyzátor přestal posílat data. Hlášení sigroku:\n  " + ("\n  ".join(err) or "žádné"))
                return
            yield data
    finally:
        try:
            p.stdin.write(b"q")
            p.wait(3)
        except (OSError, subprocess.TimeoutExpired):
            p.kill()


# ---------- živé sledování ----------
def status(ed, ms, ch, before, now_us):
    """Stav každého vodiče od minulého výpisu a upozornění, když to nevypadá jako linka."""
    out, state = [f"  … {now_us / 1e6:.0f} s"], []
    span = max(1, now_us - before[2])
    for c, m in enumerate(ms):
        act = m.active_us(now_us)
        n, share = m.edges - before[c][0], (act - before[c][1]) / span
        state.append((m.edges, act, m.forced))
        out.append(f"      {NAMES[c]}: zpráv celkem {ch.total[c]}, teď {ed.level[c]}, hran {n}, aktivní {share:.0%} času, zákmitů celkem {ed.glitches[c]}")
        if n <= 1 and share > 0.99:
            out.append(f"      POZOR: {NAMES[c]} je pořád {ed.level[c]}, to není klid. Zkontroluj drát a zem.")
        elif share > 0.6:
            out.append(f"      POZOR: {NAMES[c]} má klid nejspíš obrácený. Zapisuje se správně, rozbor si s tím poradí.")
        elif m.forced > before[c][2]:
            out.append(f"      POZOR: {NAMES[c]} se překlápí bez přestávky. Plovoucí vstup, nebo rušení?")
    return "\n".join(out), state + [now_us]


def watch(chunks, rate, path, element_us, notes=None):
    """notes = fronta poznámek z konzole, None při zkoušce."""
    ed, ch = Edges(rate), Changes()
    ms = [Messages(c, element_us) for c in (0, 1)]
    start = info = saved = time.monotonic()
    first, before = None, [(0, 0, 0), (0, 0, 0), 0]
    minute, shown = 0, 0
    with open(path, "x", encoding="utf-8", newline="\n") as f:
        f.write(f"M,0,rate={rate};prvek_us={element_us:g};zacatek={datetime.datetime.now().isoformat(timespec='seconds')}\n")
        for data in chunks:
            done = []
            for t, c, v in ed.feed(data):
                f.write(f"H,{t},{c},{v}\n")
                done.append(ms[c].edge(t, v))
            done += [m.tick(ed.now_us) for m in ms]
            for m in filter(None, done):
                near = ch.add(m)
                if near is None:
                    continue
                if m.t0 // 60_000_000 != minute:
                    minute, shown = m.t0 // 60_000_000, 0
                shown += 1
                if shown <= MAX_SHOWN:
                    print(show(m, near), flush=True)
                elif shown == MAX_SHOWN + 1:
                    print("  výpis omezen do konce minuty, zprávy se pořád mění. Ukládá se dál všechno.", flush=True)
            if notes is None:
                continue
            now = time.monotonic()
            if data and first is None:
                first = now
                print("Data přicházejí.", flush=True)
            while not notes.empty():
                n = notes.get()
                if n.lower() == "q":
                    f.write(f"K,{ed.now_us}\n")
                    return ch
                if n:
                    f.write(f"P,{ed.now_us},{n}\n")
                    f.flush()
                    print(f"  poznámka v {ed.now_us / 1e6:.2f} s: {n}", flush=True)
            if now - saved > 2:
                saved = now
                f.flush()
            if now - info > 30:
                info = now
                if first is None:
                    print(f"  Už {now - start:.0f} s nepřišla žádná data z analyzátoru.", flush=True)
                    continue
                text, before = status(ed, ms, ch, before, ed.now_us)
                print(text, flush=True)
                if ed.now_us / 1e6 < (now - first) * 0.95 - 2:
                    print("  POZOR: dat je méně, než má být, nebo je počítač nestíhá. Časy nemusí sedět.", flush=True)
        f.write(f"K,{ed.now_us}\n")
    return ch


# ---------- rozbor ----------
def load(path):
    edges, notes, end, element = [], [], 0, ELEMENT_MS * 1000
    with open(path, encoding="utf-8") as f:
        for line in f:
            kind, _, rest = line.rstrip("\n").partition(",")
            try:
                if kind == "H":
                    t, c, v = map(int, rest.split(","))
                    edges.append((t, c, v))
                elif kind == "P":
                    t, _, name = rest.partition(",")
                    t = int(t)
                    notes.append((t, name))
                elif kind == "K":
                    t = int(rest)
                else:
                    if "prvek_us=" in rest:
                        element = float(rest.split("prvek_us=")[1].split(";")[0])
                    continue
            except ValueError:      # useknutý poslední řádek
                continue
            end = max(end, t)
    return edges, notes, end, element


def messages_of(edges, end, element_us, idle=IDLE):
    ms, out = [Messages(c, element_us, idle[c]) for c in (0, 1)], []
    for t, c, v in edges:
        out.append(ms[c].edge(t, v))
    out += [m.finish(end) for m in ms]
    return sorted(filter(None, out), key=lambda m: m.t0)


def idle_of(edges, end, ch):
    """(klidová úroveň, hlášení). Linka je většinu času v klidu, podle toho se pozná obrácený signál."""
    mine = [(t, v) for t, c, v in edges if c == ch]
    if not mine:
        return IDLE[ch], "žádná data."
    if len(mine) == 1:
        v = mine[0][1]
        return IDLE[ch], f"{NAMES[ch]} je celou dobu {v}. " + (
            "To je klid: nikdo nevysílal, nebo signál nedosahuje prahu analyzátoru."
            if v == IDLE[ch] else "To není klid: zkontroluj drát a zem.")
    active = sum(b[0] - a[0] for a, b in zip(mine, mine[1:] + [(end, 0)]) if a[1] != IDLE[ch])
    if active > 0.6 * (end - mine[0][0]):
        return 1 - IDLE[ch], f"klid je obrácený, než čekáme ({1 - IDLE[ch]}). Rozbor s tím počítá."
    return IDLE[ch], ""


def timeline(rows, notes, limit=40):
    """Každá změna bajtu s časem. Nezávisí na tom, jak pozdě přišla poznámka."""
    out, prev = [], None
    for t, cur in rows:
        if prev is not None and cur != prev:
            near = min(notes, key=lambda n: abs(n[0] - t), default=None)
            when = ""
            if near:
                d = (near[0] - t) / 1e6
                when = f"   {abs(d):.1f} s {'před poznámkou' if d >= 0 else 'po poznámce'} „{near[1]}“"
            out.append(f"  {t / 1e6:9.2f} s  {', '.join(byte_diff(prev, cur))}{when}")
        prev = cur
    if len(out) > limit:
        out[limit:] = [f"  … a dalších {len(out) - limit} změn"]
    return ["  Změny v čase:"] + out if out else ["  Za celý záznam se nezměnil žádný bajt."]


def compare(ch, msgs, notes, end):
    """Tabulka: řádek = úsek podle poznámky, sloupec = bajt. Hvězdička = bajt se měnil i uvnitř úseku."""
    whole = [m for m in msgs if m.whole]
    lens = collections.Counter(len(m.sym) for m in whole)
    out = [f"{len(whole)} zpráv, neúplných {len(msgs) - len(whole)}, délky v prvcích: "
           + (", ".join(f"{k} ({n}×)" for k, n in lens.most_common(6)) or "žádné")]
    if any(sum(d for _, d in m.runs) > MAX_US * 0.9 for m in msgs):
        out.append("Linka se místy překlápí bez přestávky, zprávy tam nejde oddělit. Nejspíš plovoucí vstup nebo rušení.")
    if len(whole) > 1:
        d = sorted(b.t0 - a.t0 for a, b in zip(whole, whole[1:]))
        out.append(f"Rozestup: medián {d[len(d) // 2] / 1e6:.3f} s, od {d[0] / 1e6:.3f} do {d[-1] / 1e6:.3f} s")
    for a, what in ((1, "aktivní"), (0, "klidové")):
        h = collections.Counter(round(d / 500) * 0.5 for m in msgs for x, d in m.runs if x == a)
        out.append(f"Úseky {what} (ms: počet): " + ", ".join(f"{k:g}: {n}" for k, n in sorted(h.most_common(8))))
    cuts = [(0, "začátek")] + notes
    for size, _ in lens.most_common(3):
        group = [m for m in whole if len(m.sym) == size]
        par = collections.Counter(p for p in (fits(m.sym) for m in group) if p).most_common(1)
        out.append(f"\nZprávy s {size} prvky:")
        if par and par[0][1] < 0.9 * len(group):
            out.append(f"  POZOR: na bajty sedí jen {par[0][1]} z {len(group)} zpráv.")
        if not par:
            out.append("  Na bajty nesedí, ukazuji nejčastější podobu prvků.")
        prev, prev_mixed = None, False
        for i, (t, name) in enumerate(cuts):
            stop = cuts[i + 1][0] if i + 1 < len(cuts) else end + 1
            rows = [m.sym for m in group if t <= m.t0 < stop]
            if not rows:
                out.append(f"  {name[:24]:24} bez zpráv")
                continue
            if par:
                cols = [collections.Counter(c) for c in zip(*(decode(s, par[0][0])[1] for s in rows))]
                cur = [c.most_common(1)[0][0] for c in cols]
                mixed = any(len(c) > 1 for c in cols)
                text = " ".join(hx(v) + ("*" if len(c) > 1 else " ") for v, c in zip(cur, cols))
                out.append(f"  {name[:24]:24} {len(rows):4}×  {text}")
                if prev is not None:
                    diff = byte_diff(prev, cur)
                    out.append(" " * 27 + ("změna " + ", ".join(diff) if diff else
                                           "převažuje totéž, ale uvnitř úseku se měnilo, viz Změny v čase"
                                           if mixed or prev_mixed else "beze změny"))
                prev, prev_mixed = cur, mixed
            else:
                cur, n = collections.Counter(rows).most_common(1)[0]
                out.append(f"  {name[:24]:24} {len(rows):4}×  {cur} ({n}×)")
                if prev:
                    out.append(" " * 33 + "".join("^" if a != b else " " for a, b in zip(prev, cur)).rstrip())
                prev = cur
        if par:
            out += timeline([(m.t0, decode(m.sym, par[0][0])[1]) for m in group], notes)
    return out


def analyze(path, element_us=None):
    edges, notes, end, saved = load(path)
    found = [idle_of(edges, end, c) for c in (0, 1)]
    msgs = messages_of(edges, end, element_us or saved, [i for i, _ in found])
    out = [f"Záznam {path}: {end / 1e6:.0f} s, hran {len(edges)}, poznámek {len(notes)}"]
    for ch, (_, text) in enumerate(found):
        out.append(f"\n=== {NAMES[ch]}" + (f": {text}" if text else ""))
        if sum(c == ch for _, c, _ in edges) > 1:
            out += compare(ch, [m for m in msgs if m.ch == ch], notes, end)
    out.append("\nHvězdička = hodnota se uvnitř úseku měnila. Pořadí bitů a smysl bajtů jsou zatím domněnka.")
    out.append("Jedna shoda s poznámkou není důkaz: opakuj změny víckrát, v náhodném pořadí a s různými pauzami.")
    return "\n".join(out)


# ---------- zkouška bez hardwaru ----------
def encode(data, parity="opačná"):
    table = {v: k for k, v in PATTERNS[parity].items()}
    return "".join(table[b >> k & 1] for b in data for k in range(8))


def demo_samples(rate, exchanges, parity="opačná", clocks=(1.01, 0.99), pause_us=23_300, jitter_us=300, seed=1):
    """Vymyšlená linka podle původní domněnky, neodpovídá PROTOCOL.md: zpráva na RX, po pauze odpověď na TX."""
    rnd = random.Random(seed)
    for to_remote, to_boiler in exchanges:
        out = bytearray([1]) * int(1.6 * rate)
        t = 50_000.0
        for data, clock, mask in ((to_remote, clocks[0], 1), (to_boiler, clocks[1], 2)):
            el = ELEMENT_MS * 1000 * clock
            sym = encode(data, parity)
            cuts = [t + i * el + rnd.uniform(-jitter_us, jitter_us) for i in range(len(sym) + 1)]
            for s, a, b in zip(sym, cuts, cuts[1:]):
                if s == "1":
                    for n in range(int(a * rate / 1e6), int(b * rate / 1e6)):
                        out[n] ^= mask
            t = cuts[-1] + pause_us
        yield bytes(out)


def self_test():
    a, b = ((0x35, 0x00, 0xFF, 0x12), (0x2D, 0x32, 0x81)), ((0x35, 0x00, 0xFF, 0x12), (0x37, 0x32, 0x81))
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "zkouska.csv")
        ch = watch(demo_samples(RATE, [a] * 5 + [b] * 5), RATE, p, ELEMENT_MS * 1000)
        with open(p, "a", encoding="utf-8") as f:
            f.write("P,7990000,topeni 55\n")
        text = analyze(p)
    print("\n" + text)
    want = ("35  00  FF  12", "2D  32  81", "37  32  81", "bajt 1: 2D→37 (desítkově 45→55)")
    ok = ch.total == [10, 10] and all(w in text for w in want)
    print("\nPROGRAM FUNGUJE" if ok else "\nCHYBA: zkouška nevyšla")
    return ok


def main():
    for s in (sys.stdout, sys.stderr):
        if hasattr(s, "reconfigure"):
            s.reconfigure(encoding="utf-8", errors="replace")
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("test", help="zkouška bez hardwaru")
    s = sub.add_parser("sleduj", help="živé čtení")
    s.add_argument("--sigrok", help="cesta k sigrok-cli.exe")
    s.add_argument("--driver", default="fx2lafw", help="ovladač sigroku, demo = zkouška bez analyzátoru")
    s.add_argument("--rate", type=int, default=RATE, help="vzorků za sekundu")
    s.add_argument("--out", help="jméno záznamu")
    r = sub.add_parser("rozbor", help="rozbor záznamu")
    r.add_argument("soubor")
    for x in (s, r):
        x.add_argument("--prvek", type=float, help=f"délka prvku v ms, jinak {ELEMENT_MS}")
    a = p.parse_args()
    if a.cmd == "test":
        sys.exit(0 if self_test() else 1)
    element = a.prvek * 1000 if a.prvek else None
    if a.cmd == "rozbor":
        print(analyze(a.soubor, element))
        return
    out = a.out or f"zaznam_{datetime.datetime.now():%Y%m%d_%H%M%S}.csv"
    exe = find_sigrok(a.sigrok)
    if os.path.exists(out):
        raise SystemExit(f"Soubor {out} už existuje, nepřepíšu ho. Zvol jiné jméno.")
    if os.name == "nt":     # ať notebook na baterii během záznamu neusne
        import ctypes
        ctypes.windll.kernel32.SetThreadExecutionState(0x80000001)
    print(f"Zapisuji do {out}. Piš poznámky a Enter, konec: q a Enter.", flush=True)
    notes = queue.Queue()

    def reader():
        for line in sys.stdin:
            notes.put(line.strip())
            if line.strip().lower() == "q":
                return
    threading.Thread(target=reader, daemon=True).start()
    src = from_sigrok(exe, a.rate, a.driver)
    try:
        watch(src, a.rate, out, element or ELEMENT_MS * 1000, notes)
    except KeyboardInterrupt:
        pass
    finally:
        src.close()
    print("\n" + analyze(out, element), flush=True)
    os._exit(0)     # vlákno čekající na konzoli by jinak mohlo zdržet nebo shodit konec


if __name__ == "__main__":
    main()
