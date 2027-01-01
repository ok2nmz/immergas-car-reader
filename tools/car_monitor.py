#!/usr/bin/env python3
"""Monitoring the CAR thermostat link with a logic analyser. Needs Python 3.9+ and sigrok-cli.

  python car_monitor.py test                          self-test without hardware
  python car_monitor.py watch                         live capture, CH1 = point 3 (thermostat transmitter), CH2 = point 2 (receiver)
  python car_monitor.py analyze recording_....csv     analyze a saved recording

While watching, change a setting first, then type a note and press Enter, e.g.:  heating 45
Analysis splits the recording into segments by notes and compares them. Quit: q and Enter.
This program only reads; it never transmits on the link.

WARNING: printed bytes DO NOT MATCH PROTOCOL.md. This program predates decoding the protocol and assumes the opposite bit order
and polarity. The RX (CH1) and TX (CH2) labels and expected idle levels in the printout are swapped relative to reality. It is useful for saving edges to CSV; messages are decoded from it by car_overview.py (receiver, point 2, must be on CH2).
An unpowered analyser can pull the link down and trigger fault E31, see README.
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

ELEMENT_MS = 6.144      # assumed element length
GAP_US = 40_000         # longer silence on one wire separates messages
GLITCH_US = 1000        # shorter glitch is ignored
RATE = 20_000           # samples per second
MAX_US = 3_000_000      # longer "message" is forcibly closed
MIN_LEN = 32            # shorter message (under one byte) is not converted to bytes
MAX_SHOWN = 40          # max printed messages per minute, everything is always saved
NAMES = ("RX", "TX")
IDLE = (1, 0)           # idle: RX 5 V, TX 0 V
PATTERNS = {"opposite": {"1010": 0, "1100": 1}, "same": {"1000": 0, "1110": 1}}

# runs = [(active 0/1, duration_us)], whole = silence before and after message
Message = collections.namedtuple("Message", "ch t0 sym runs whole")


class Edges:
    """Turns analyser bytes into edges (t_us, channel, level) without short glitches."""

    def __init__(self, rate, glitch_us=GLITCH_US):
        self.rate, self.n = rate, 0
        self.need = max(1, int(glitch_us * rate / 1e6))
        self.level = [None, None]
        self.cand = [None, None]    # (level, first sample)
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
    """Assembles edges on one wire into messages. Original guess: each direction has its own clock (does not match PROTOCOL.md)."""

    def __init__(self, ch, element_us=ELEMENT_MS * 1000, idle=None):
        self.ch, self.el, self.idle = ch, element_us, IDLE[ch] if idle is None else idle
        self.active, self.since, self.t0, self.runs = 0, 0, 0, []
        self.clean = False      # silence preceded the message
        self.edges = self.active_sum = self.forced = 0

    def _close(self, whole):
        runs, self.runs = self.runs, []
        # Each run is rounded separately so clock drift does not accumulate.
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
        """Closes the message once silence has lasted long enough."""
        if self.runs and not self.active and now - self.since >= GAP_US:
            return self._close(True)
        return None

    def finish(self, end):
        """End of recording. Anything that did not end with silence is incomplete."""
        done = self.tick(end)
        if done or not (self.runs or self.active):
            return done
        if self.active and end > self.since:
            self.runs.append((1, end - self.since))
        return self._close(False) if self.runs else None

    def active_us(self, now):
        return self.active_sum + (now - self.since if self.active else 0)


def decode(sym, parity):
    """Quads start, data, parity, stop -> bytes, least significant bit first. Non-matching is None."""
    bits = [PATTERNS[parity].get(sym[i:i + 4]) for i in range(0, len(sym), 4)]
    data = []
    for i in range(0, len(bits), 8):
        b = bits[i:i + 8]
        data.append(None if None in b or len(b) < 8 else sum(v << k for k, v in enumerate(b)))
    return bits, data


def score(sym):
    """(parity, fraction of quads matching it)"""
    best = ("opposite", 0.0)
    for p in PATTERNS:
        bits, _ = decode(sym, p)
        ok = sum(b is not None for b in bits) / len(bits) if bits else 0.0
        if ok > best[1]:
            best = (p, ok)
    return best


def fits(sym):
    """Parity if the message credibly fits bytes, else None. A short glitch fits by chance almost always."""
    p, ok = score(sym)
    return p if len(sym) >= MIN_LEN and ok >= 0.9 else None


def hx(v):
    return "--" if v is None else f"{v:02X}"


def describe(sym):
    if len(sym) < MIN_LEN:
        return f"{len(sym)} elements, too short for a byte"
    p, ok = score(sym)
    if not fits(sym):
        return f"{len(sym)} elements, does not fit bytes ({ok:.0%} quads)"
    return f"{len(sym)} elements = {' '.join(map(hx, decode(sym, p)[1]))}   (parity {p}, {ok:.0%} match)"


def byte_diff(old, new):
    return [f"byte {k + 1}: {hx(a)}→{hx(b)}" + (f" (decimal {a}→{b})" if None not in (a, b) else "")
            for k, (a, b) in enumerate(zip(old, new)) if a != b]


class Changes:
    """Returns the closest recent message when a new one differs from the last few of the same length."""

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
    out = [f"{head}{'change' if near else 'new   '} {describe(m.sym)}", " " * len(head) + m.sym]
    if near:
        out.append(" " * len(head) + "".join("^" if a != b else " " for a, b in zip(near, m.sym)).rstrip())
    return "\n".join(out)


# ---------- analyser ----------
def find_sigrok(path=None):
    cand = [path] if path else [shutil.which("sigrok-cli")] + [
        os.path.join(os.environ[v], "sigrok", "sigrok-cli", "sigrok-cli.exe")
        for v in ("ProgramFiles", "ProgramW6432", "ProgramFiles(x86)") if os.environ.get(v)]
    for c in cand:
        if c and os.path.exists(c):
            return c
    raise SystemExit('Could not find sigrok-cli. Install it, or pass --sigrok "path\\sigrok-cli.exe".')


def from_sigrok(exe, rate, driver="fx2lafw"):
    """Yields chunks of samples, and an empty chunk every half second when nothing arrives."""
    cmd = [exe, "-d", driver, "--config", f"samplerate={rate}", "--channels", "D0,D1", "--continuous", "-O", "binary"]
    # Private stdin is needed: sigrok-cli exits as soon as anything arrives on its stdin, including a console note.
    # Own process group: otherwise Ctrl+C on Windows would also hit sigrok-cli.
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
                print("\nAnalyser stopped sending data. sigrok messages:\n  " + ("\n  ".join(err) or "none"))
                return
            yield data
    finally:
        try:
            p.stdin.write(b"q")
            p.wait(3)
        except (OSError, subprocess.TimeoutExpired):
            p.kill()


# ---------- live monitoring ----------
def status(ed, ms, ch, before, now_us):
    """State of each wire since the last printout and warnings when it does not look like the link."""
    out, state = [f"  … {now_us / 1e6:.0f} s"], []
    span = max(1, now_us - before[2])
    for c, m in enumerate(ms):
        act = m.active_us(now_us)
        n, share = m.edges - before[c][0], (act - before[c][1]) / span
        state.append((m.edges, act, m.forced))
        out.append(f"      {NAMES[c]}: {ch.total[c]} messages total, now {ed.level[c]}, {n} edges, active {share:.0%} of time, {ed.glitches[c]} glitches total")
        if n <= 1 and share > 0.99:
            out.append(f"      WARNING: {NAMES[c]} is stuck at {ed.level[c]}, not idle. Check wire and ground.")
        elif share > 0.6:
            out.append(f"      WARNING: {NAMES[c]} idle is likely inverted. Recording is fine, analysis will handle it.")
        elif m.forced > before[c][2]:
            out.append(f"      WARNING: {NAMES[c]} toggles nonstop. Floating input or interference?")
    return "\n".join(out), state + [now_us]


def watch(chunks, rate, path, element_us, notes=None):
    """notes = queue of console notes, None during self-test."""
    ed, ch = Edges(rate), Changes()
    ms = [Messages(c, element_us) for c in (0, 1)]
    start = info = saved = time.monotonic()
    first, before = None, [(0, 0, 0), (0, 0, 0), 0]
    minute, shown = 0, 0
    with open(path, "x", encoding="utf-8", newline="\n") as f:
        f.write(f"M,0,rate={rate};element_us={element_us:g};start={datetime.datetime.now().isoformat(timespec='seconds')}\n")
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
                    print("  output limited until end of minute, messages keep changing. Everything is still saved.", flush=True)
            if notes is None:
                continue
            now = time.monotonic()
            if data and first is None:
                first = now
                print("Data arriving.", flush=True)
            while not notes.empty():
                n = notes.get()
                if n.lower() == "q":
                    f.write(f"K,{ed.now_us}\n")
                    return ch
                if n:
                    f.write(f"P,{ed.now_us},{n}\n")
                    f.flush()
                    print(f"  note at {ed.now_us / 1e6:.2f} s: {n}", flush=True)
            if now - saved > 2:
                saved = now
                f.flush()
            if now - info > 30:
                info = now
                if first is None:
                    print(f"  No data from analyser for {now - start:.0f} s.", flush=True)
                    continue
                text, before = status(ed, ms, ch, before, ed.now_us)
                print(text, flush=True)
                if ed.now_us / 1e6 < (now - first) * 0.95 - 2:
                    print("  WARNING: fewer samples than expected, or the computer cannot keep up. Timestamps may be off.", flush=True)
        f.write(f"K,{ed.now_us}\n")
    return ch


# ---------- analysis ----------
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
                    if "element_us=" in rest:
                        element = float(rest.split("element_us=")[1].split(";")[0])
                    continue
            except ValueError:      # truncated last line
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
    """(idle level, notice). The link is idle most of the time, which reveals an inverted signal."""
    mine = [(t, v) for t, c, v in edges if c == ch]
    if not mine:
        return IDLE[ch], "no data."
    if len(mine) == 1:
        v = mine[0][1]
        return IDLE[ch], f"{NAMES[ch]} stays at {v} the whole time. " + (
            "That is idle: nobody transmitted, or the signal does not reach the analyser threshold."
            if v == IDLE[ch] else "That is not idle: check wire and ground.")
    active = sum(b[0] - a[0] for a, b in zip(mine, mine[1:] + [(end, 0)]) if a[1] != IDLE[ch])
    if active > 0.6 * (end - mine[0][0]):
        return 1 - IDLE[ch], f"idle is inverted from expected ({1 - IDLE[ch]}). Analysis accounts for this."
    return IDLE[ch], ""


def timeline(rows, notes, limit=40):
    """Every byte change with timestamp. Independent of how late a note arrived."""
    out, prev = [], None
    for t, cur in rows:
        if prev is not None and cur != prev:
            near = min(notes, key=lambda n: abs(n[0] - t), default=None)
            when = ""
            if near:
                d = (near[0] - t) / 1e6
                when = f"   {abs(d):.1f} s {'before note' if d >= 0 else 'after note'} “{near[1]}”"
            out.append(f"  {t / 1e6:9.2f} s  {', '.join(byte_diff(prev, cur))}{when}")
        prev = cur
    if len(out) > limit:
        out[limit:] = [f"  … and {len(out) - limit} more changes"]
    return ["  Changes over time:"] + out if out else ["  No byte changed during the entire recording."]


def compare(ch, msgs, notes, end):
    """Table: row = segment by note, column = byte. Asterisk = byte also changed inside the segment."""
    whole = [m for m in msgs if m.whole]
    lens = collections.Counter(len(m.sym) for m in whole)
    out = [f"{len(whole)} messages, {len(msgs) - len(whole)} incomplete, lengths in elements: "
           + (", ".join(f"{k} ({n}×)" for k, n in lens.most_common(6)) or "none")]
    if any(sum(d for _, d in m.runs) > MAX_US * 0.9 for m in msgs):
        out.append("Link toggles nonstop in places, messages cannot be separated there. Likely floating input or interference.")
    if len(whole) > 1:
        d = sorted(b.t0 - a.t0 for a, b in zip(whole, whole[1:]))
        out.append(f"Spacing: median {d[len(d) // 2] / 1e6:.3f} s, from {d[0] / 1e6:.3f} to {d[-1] / 1e6:.3f} s")
    for a, what in ((1, "active"), (0, "idle")):
        h = collections.Counter(round(d / 500) * 0.5 for m in msgs for x, d in m.runs if x == a)
        out.append(f"Runs {what} (ms: count): " + ", ".join(f"{k:g}: {n}" for k, n in sorted(h.most_common(8))))
    cuts = [(0, "start")] + notes
    for size, _ in lens.most_common(3):
        group = [m for m in whole if len(m.sym) == size]
        par = collections.Counter(p for p in (fits(m.sym) for m in group) if p).most_common(1)
        out.append(f"\nMessages with {size} elements:")
        if par and par[0][1] < 0.9 * len(group):
            out.append(f"  WARNING: only {par[0][1]} of {len(group)} messages fit bytes.")
        if not par:
            out.append("  Does not fit bytes, showing most common element pattern.")
        prev, prev_mixed = None, False
        for i, (t, name) in enumerate(cuts):
            stop = cuts[i + 1][0] if i + 1 < len(cuts) else end + 1
            rows = [m.sym for m in group if t <= m.t0 < stop]
            if not rows:
                out.append(f"  {name[:24]:24} no messages")
                continue
            if par:
                cols = [collections.Counter(c) for c in zip(*(decode(s, par[0][0])[1] for s in rows))]
                cur = [c.most_common(1)[0][0] for c in cols]
                mixed = any(len(c) > 1 for c in cols)
                text = " ".join(hx(v) + ("*" if len(c) > 1 else " ") for v, c in zip(cur, cols))
                out.append(f"  {name[:24]:24} {len(rows):4}×  {text}")
                if prev is not None:
                    diff = byte_diff(prev, cur)
                    out.append(" " * 27 + ("change " + ", ".join(diff) if diff else
                                           "same dominant value, but changed within segment, see Changes over time"
                                           if mixed or prev_mixed else "no change"))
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
    out = [f"Recording {path}: {end / 1e6:.0f} s, {len(edges)} edges, {len(notes)} notes"]
    for ch, (_, text) in enumerate(found):
        out.append(f"\n=== {NAMES[ch]}" + (f": {text}" if text else ""))
        if sum(c == ch for _, c, _ in edges) > 1:
            out += compare(ch, [m for m in msgs if m.ch == ch], notes, end)
    out.append("\nAsterisk = value changed within the segment. Bit order and byte meanings are tentative guesses.")
    out.append("One match with a note is not proof: repeat changes several times, in random order and with varying pauses.")
    return "\n".join(out)


# ---------- self-test without hardware ----------
def encode(data, parity="opposite"):
    table = {v: k for k, v in PATTERNS[parity].items()}
    return "".join(table[b >> k & 1] for b in data for k in range(8))


def demo_samples(rate, exchanges, parity="opposite", clocks=(1.01, 0.99), pause_us=23_300, jitter_us=300, seed=1):
    """Synthetic link per the original guess, does not match PROTOCOL.md: message on RX, reply on TX after a pause."""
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
        p = os.path.join(d, "test.csv")
        ch = watch(demo_samples(RATE, [a] * 5 + [b] * 5), RATE, p, ELEMENT_MS * 1000)
        with open(p, "a", encoding="utf-8") as f:
            f.write("P,7990000,heating 55\n")
        text = analyze(p)
    print("\n" + text)
    want = ("35  00  FF  12", "2D  32  81", "37  32  81", "byte 1: 2D→37 (decimal 45→55)")
    ok = ch.total == [10, 10] and all(w in text for w in want)
    print("\nPROGRAM WORKS" if ok else "\nERROR: self-test failed")
    return ok


def main():
    for s in (sys.stdout, sys.stderr):
        if hasattr(s, "reconfigure"):
            s.reconfigure(encoding="utf-8", errors="replace")
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("test", help="self-test without hardware")
    s = sub.add_parser("watch", help="live capture")
    s.add_argument("--sigrok", help="path to sigrok-cli.exe")
    s.add_argument("--driver", default="fx2lafw", help="sigrok driver, demo = test without an analyser")
    s.add_argument("--rate", type=int, default=RATE, help="samples per second")
    s.add_argument("--out", help="recording filename")
    r = sub.add_parser("analyze", help="analyze a recording")
    r.add_argument("file")
    for x in (s, r):
        x.add_argument("--element", type=float, help=f"element length in ms, default {ELEMENT_MS}")
    a = p.parse_args()
    if a.cmd == "test":
        sys.exit(0 if self_test() else 1)
    element = a.element * 1000 if a.element else None
    if a.cmd == "analyze":
        print(analyze(a.file, element))
        return
    out = a.out or f"recording_{datetime.datetime.now():%Y%m%d_%H%M%S}.csv"
    exe = find_sigrok(a.sigrok)
    if os.path.exists(out):
        raise SystemExit(f"File {out} already exists, refusing to overwrite it. Choose another name.")
    if os.name == "nt":     # prevent a laptop on battery from sleeping during capture
        import ctypes
        ctypes.windll.kernel32.SetThreadExecutionState(0x80000001)
    print(f"Writing to {out}. Type notes and press Enter, quit: q and Enter.", flush=True)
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
    os._exit(0)     # thread waiting on console could otherwise delay or crash exit


if __name__ == "__main__":
    main()
