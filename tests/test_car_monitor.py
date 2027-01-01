import os
import stat
import sys

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import car_monitor as cm

EL = 6144.0
A = ((0x35, 0x00, 0xFF, 0x12), (0x2D, 0x32, 0x81))


def run(chunks, tmp_path, name="z.csv", rate=cm.RATE):
    path = str(tmp_path / name)
    return cm.watch(chunks, rate, path, EL), path


def decoded(path):
    edges, _, end, el = cm.load(path)
    return [(m.ch, cm.decode(m.sym, cm.score(m.sym)[0])[1]) for m in cm.messages_of(edges, end, el)]


@pytest.mark.parametrize("parity", ["opposite", "same"])
@pytest.mark.parametrize("clocks", [(1.0, 1.0), (1.03, 0.97)])
@pytest.mark.parametrize("pause", [3_000, 23_300, 120_000])
def test_both_directions_decode(tmp_path, parity, clocks, pause):
    data = cm.demo_samples(cm.RATE, [A] * 3, parity=parity, clocks=clocks, pause_us=pause)
    _, path = run(data, tmp_path)
    assert decoded(path) == [(0, list(A[0])), (1, list(A[1]))] * 3


def test_chunk_size_does_not_matter(tmp_path):
    whole = b"".join(cm.demo_samples(cm.RATE, [A] * 2))
    _, p1 = run([whole], tmp_path, "a.csv")
    _, p2 = run([whole[i:i + 7] for i in range(0, len(whole), 7)], tmp_path, "b.csv")
    assert cm.load(p1)[0] == cm.load(p2)[0]
    assert decoded(p1) == decoded(p2)


def test_short_glitch_ignored_and_counted():
    ed = cm.Edges(20_000)
    ed.feed(b"\x01" * 100)
    assert ed.feed(b"\x00" * 10 + b"\x01" * 100) == []
    assert ed.glitches == [1, 0]
    assert ed.feed(b"\x00" * 30) == [(10_500, 0, 0)]


def test_other_input_pins_do_not_matter(tmp_path):
    clean = list(cm.demo_samples(cm.RATE, [A]))
    noisy = [bytes(b | 0xFC for b in c) for c in clean]
    _, p1 = run(clean, tmp_path, "a.csv")
    _, p2 = run(noisy, tmp_path, "b.csv")
    assert cm.load(p1)[0] == cm.load(p2)[0]


def test_only_changes_reported(tmp_path, capsys):
    b = (A[0], (0x37, 0x32, 0x81))
    ch, _ = run(cm.demo_samples(cm.RATE, [A] * 4 + [b] * 4), tmp_path)
    text = capsys.readouterr().out
    assert ch.total == [8, 8]
    assert (text.count("new"), text.count("change")) == (2, 1)


def test_garbage_is_not_shown_as_bytes():
    assert "does not fit bytes" in cm.describe("1111" * 8)


def test_truncated_file_and_comma_in_note(tmp_path):
    p = tmp_path / "t.csv"
    p.write_text("M,0,rate=20000\nH,0,0,1\nP,5,heating 45, water 50\nH,12", encoding="utf-8")
    edges, notes, end, el = cm.load(str(p))
    assert (edges, notes, end, el) == ([(0, 0, 1)], [(5, "heating 45, water 50")], 5, EL)


@pytest.mark.skipif(os.name == "nt", reason="fake sigrok is a Linux script")
def test_sigrok_gets_open_private_stdin(tmp_path):
    """sigrok-cli exits when anything arrives on its stdin or stdin is closed."""
    fake = tmp_path / "sigrok-cli"
    fake.write_text(f"#!{sys.executable}\nimport sys,time,select\n"
                    "while not select.select([sys.stdin],[],[],0.05)[0]:\n"
                    "    sys.stdout.buffer.write(b'\\x01'*1000); sys.stdout.flush()\n")
    fake.chmod(fake.stat().st_mode | stat.S_IXUSR)
    src = cm.from_sigrok(str(fake), 20_000)
    got = sum(len(next(src)) for _ in range(8))
    src.close()
    assert got >= 5000


def test_self_test():
    assert cm.self_test()


# ---------- edge cases ----------
B = (A[0], (0x37, 0x32, 0x81))


def note(path, t, text):
    with open(path, "a", encoding="utf-8") as f:
        f.write(f"P,{t},{text}\n")


def test_change_before_late_note_is_never_reported_as_no_change(tmp_path):
    _, path = run(cm.demo_samples(cm.RATE, [A] * 3 + [B] * 9), tmp_path)
    note(path, 11_200_000, "heating 55")
    tx = cm.analyze(path).split("=== TX")[1]
    assert "no change" not in tx
    assert "byte 1: 2D→37" in tx


def test_buzzing_line_is_reported(tmp_path):
    half = cm.RATE // 100
    chunk = (b"\x03" * half + b"\x01" * half) * 50      # 50 Hz on TX
    ch, path = run([chunk] * 20, tmp_path)
    assert ch.total[1] >= 4
    text = cm.analyze(path).split("=== TX")[1]
    assert "reach the analyser threshold" not in text and "nonstop" in text


def test_inverted_idle_is_recognised(tmp_path):
    data = [bytes(b ^ 3 for b in c) for c in cm.demo_samples(cm.RATE, [A] * 6)]
    _, path = run(data, tmp_path)
    text = cm.analyze(path)
    assert text.count("idle is inverted") == 2
    assert "35  00  FF  12" in text and "2D  32  81" in text


def test_stuck_line_is_not_called_weak_signal(tmp_path):
    _, path = run([b"\x00" * cm.RATE * 5], tmp_path)
    assert "RX stays at 0 the whole time" in cm.analyze(path)


def test_glitch_pulse_is_not_claimed_as_data():
    assert "does not fit bytes" in cm.describe("1000") or "short" in cm.describe("1000")


def test_noise_does_not_flood_console(tmp_path, capsys):
    import random
    rnd, out = random.Random(3), bytearray()
    while len(out) < cm.RATE * 30:
        for _ in range(rnd.randrange(8, 14)):
            out += b"\x03" * rnd.randrange(100, 400) + b"\x01" * rnd.randrange(100, 400)
        out += b"\x01" * 1200
    run([bytes(out[i:i + 500]) for i in range(0, len(out), 500)], tmp_path)
    text = capsys.readouterr().out
    assert text.count("] TX ") <= cm.MAX_SHOWN
    assert "output limited" in text


def test_cut_messages_are_left_out(tmp_path):
    whole = b"".join(cm.demo_samples(cm.RATE, [A] * 3))
    start = int(0.2 * cm.RATE)                          # middle of first RX message
    stop = int((3.2 + 0.05 + 0.4) * cm.RATE)            # middle of last RX message
    _, path = run([whole[start:stop]], tmp_path)
    edges, _, end, el = cm.load(path)
    rx = [m for m in cm.messages_of(edges, end, el) if m.ch == 0]
    assert [m.whole for m in rx] == [False, True, False]
    assert "2 incomplete" in cm.analyze(path)


def test_return_to_old_value_is_shown(tmp_path, capsys):
    run(cm.demo_samples(cm.RATE, [A] * 12 + [B] * 12 + [A] * 12), tmp_path)
    assert capsys.readouterr().out.count("change") == 2


def test_alternating_messages_do_not_flood(tmp_path, capsys):
    run(cm.demo_samples(cm.RATE, [A, B] * 10), tmp_path)
    assert capsys.readouterr().out.count("change") == 1


def test_note_is_on_disk_immediately(tmp_path):
    import queue
    q, path, seen = queue.Queue(), str(tmp_path / "n.csv"), []
    q.put("heating 45")

    def chunks():
        yield b"\x01" * 100
        seen.append(open(path, encoding="utf-8").read())
    cm.watch(chunks(), cm.RATE, path, EL, q)
    assert "heating 45" in seen[0]


def test_existing_output_is_refused_and_kept(tmp_path, monkeypatch):
    p = tmp_path / "old.csv"
    p.write_text("precious", encoding="utf-8")
    monkeypatch.setattr(sys, "argv", ["x", "watch", "--sigrok", sys.executable, "--out", str(p)])
    with pytest.raises(SystemExit) as e:
        cm.main()
    assert "already exists" in str(e.value)
    assert p.read_text(encoding="utf-8") == "precious"


def live_status(data):
    ed, ms, ch = cm.Edges(cm.RATE), [cm.Messages(c) for c in (0, 1)], cm.Changes()
    for t, c, v in ed.feed(data):
        m = ms[c].edge(t, v)
        if m:
            ch.add(m)
    return cm.status(ed, ms, ch, [(0, 0, 0), (0, 0, 0), 0], ed.now_us)[0]


def test_live_status_warns_only_when_needed():
    normal = b"".join(cm.demo_samples(cm.RATE, [A] * 6))
    half = cm.RATE // 100
    assert "WARNING" not in live_status(normal)
    assert "WARNING" not in live_status(b"\x01" * cm.RATE * 5)
    assert "RX is stuck at 0" in live_status(b"\x00" * cm.RATE * 5)
    assert live_status(bytes(b ^ 3 for b in normal)).count("idle is likely inverted") == 2
    assert "TX toggles nonstop" in live_status((b"\x03" * half + b"\x01" * half) * 300)
