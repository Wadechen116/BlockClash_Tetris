"""Render all SFX/UI sounds -> assets/audio/{sfx,ui}/*.ogg + .wav. Deterministic (fixed seeds)."""
import os, json, zlib, numpy as np, soundfile as sf
from synth import *

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OUT = os.path.join(ROOT, "assets", "audio")
N = lambda d: int(d * SR)
def nt(m): return 440.0 * 2 ** ((m - 69) / 12)   # MIDI -> Hz

# ---------- building blocks ----------
def click(seed, dur=0.004, hp=2500, amp=1.0):
    n = N(dur); return highpass(noise(n, seed), hp) * np.linspace(1, 0, n) ** 2 * amp
def endfade(x, ms=15):  # raised-cosine tail so truncated decays never step to zero (no click)
    k = min(len(x), N(ms / 1000)); x = x.copy(); x[-k:] *= np.cos(np.linspace(0, np.pi / 2, k)) ** 2; return x
def thump(f0, f1, tau, dur, amp=1.0):
    n = N(dur); return endfade(sine(np.geomspace(f0, f1, n), n) * exp_decay(n, tau) * amp, 40)
def pluck(f, dur, seed=0, bright=4000, tau=0.15):
    n = N(dur); x = saw(f, n, 3, 0.012, seed) * 0.6 + sine(f, n) * 0.5
    return endfade(sweep_lowpass(x, bright, max(f * 1.5, 300)) * exp_decay(n, tau) * env_adsr(n, 0.002, 0, 1, 0, dur))
def bell(f, dur, idx=3.0, ratio=3.5, tau=0.3):
    n = N(dur); return endfade(fm(f, ratio, idx, n, exp_decay(n, tau * 0.5)) * exp_decay(n, tau) * env_adsr(n, 0.001, 0, 1, 0, dur))
def whoosh(dur, f0, f1, seed, amp=1.0):
    n = N(dur); x = noise(n, seed); out = np.zeros(n); e = np.linspace(0, n, 33).astype(int)
    for i in range(32):
        f = f0 * (f1 / f0) ** (i / 31); out[e[i]:e[i+1]] = bandpass(x[e[i]:e[i+1]], f * 0.6, f * 1.6)
    return out * np.sin(np.linspace(0, np.pi, n)) ** 1.5 * amp
def mix(*parts):
    parts = [to_stereo(p) for p in parts]; n = max(len(p) for p in parts); o = np.zeros((n, 2))
    for p in parts: o[:len(p)] += p
    return o
def at(x, t): return np.concatenate([np.zeros((N(t),) + to_stereo(x).shape[1:]), to_stereo(x)])
def chord(notes, dur, fn, spread=0.0, **kw):
    return mix(*[at(fn(nt(m), dur, **kw), i * spread) for i, m in enumerate(notes)])

# ---------- gameplay ----------
def s_move():  return mix(bell(nt(91), 0.05, 1.2, 2.0, 0.012) * 0.6, click(1, 0.003, 4000, 0.5))
def s_rotate():
    n = N(0.09); x = np.sin(sweep_phase(700, 1100, n)) * exp_decay(n, 0.03)
    return widen(mix(x * 0.7, fm(1400, 1.5, 1.5, n, exp_decay(n, 0.01)) * exp_decay(n, 0.02) * 0.3, click(2, 0.003, 5000, 0.4)), 0.4)
def s_softdrop(): return mix(lowpass(noise(N(0.04), 3), 1800) * exp_decay(N(0.04), 0.008) * 0.6, thump(300, 200, 0.01, 0.04, 0.4))
def s_land():  # soft, quiet first-contact tick
    return mix(sine(nt(76), N(0.06)) * exp_decay(N(0.06), 0.012) * 0.5, lowpass(click(4, 0.004, 1200), 5000) * 0.6, thump(240, 160, 0.015, 0.06, 0.5))
def s_lock(v=0):  # punchy, weighty "thud": 80-200 Hz body + click transient, ~160 ms
    r = [1.0, 0.94, 1.06][v]
    body = thump(200 * r, 78 * r, 0.045, 0.16, 1.0)
    mid = bandpass(noise(N(0.05), 10 + v), 300, 900) * exp_decay(N(0.05), 0.010) * 0.7
    knock = sine(nt(64) * r, N(0.05)) * exp_decay(N(0.05), 0.008) * 0.35
    out = mix(softclip(body * 1.4, 1.5), mid, knock, click(20 + v, 0.003, 3000, 0.9))
    return fade(out, 0, 0.03)
def s_harddrop():  # whoosh + heavier impact
    w = whoosh(0.13, 4000, 600, 30, 0.6)
    hit = mix(softclip(thump(150, 42, 0.09, 0.35, 1.3), 2.0), bandpass(noise(N(0.12), 31), 150, 2500) * exp_decay(N(0.12), 0.025) * 0.8,
              click(32, 0.004, 2000, 1.0))
    return reverb(mix(w, at(hit, 0.12)), 0.12, dur=0.5, decay=0.3, seed=33)
def s_hold():
    n = N(0.18); x = np.sin(sweep_phase(500, 1300, n)) * env_adsr(n, 0.01, 0.17, 0, 0.0)
    return reverb(widen(mix(x * 0.5, whoosh(0.15, 1500, 5000, 40, 0.4), at(bell(nt(88), 0.15, 2, 3, 0.05) * 0.3, 0.08)), 0.5), 0.2, dur=0.6, decay=0.35)
CLEAR_CH = [[62, 69], [62, 66, 69], [62, 66, 69, 74], [62, 66, 69, 74, 78, 81]]
def s_clear(k):
    notes = CLEAR_CH[k - 1]; dur = [0.35, 0.45, 0.6, 1.3][k - 1]
    arp = chord(notes, dur, pluck, spread=0.035 if k < 4 else 0.04, bright=3000 + 1500 * k, tau=0.12 + 0.05 * k)
    parts = [arp * 0.5, whoosh(0.2 + 0.05 * k, 800, 6000, 50 + k, 0.15 * k)]
    if k >= 3: parts.append(thump(120, 50, 0.08, 0.3, 0.8))
    if k == 4:
        sw = saw(nt(50), N(1.2), 7, 0.03, 9) + saw(nt(57), N(1.2), 7, 0.03, 10) + saw(nt(62), N(1.2), 7, 0.03, 11)
        parts += [widen(sweep_lowpass(sw, 800, 9000) * env_adsr(N(1.2), 0.01, 0.5, 0.4, 0.6, 0.1) * 0.25, 0.9),
                  softclip(thump(90, 35, 0.15, 0.6, 1.4), 2), at(chord([86, 90, 93], 0.6, bell, 0.03, tau=0.25) * 0.25, 0.12)]
    return reverb(widen(mix(*parts), 0.3 + 0.1 * k), 0.12 + 0.04 * k, dur=1.0 + 0.3 * k, decay=0.5 + 0.2 * k, seed=60 + k)
def s_tspin():
    n = N(0.45); vib = 900 * (1 + 0.25 * np.sin(2 * np.pi * 18 * np.arange(n) / SR) * np.linspace(1, 0, n))
    x = fm(0, 0, 0, n) ; x = np.sin(2 * np.pi * np.cumsum(vib * np.linspace(0.8, 1.5, n)) / SR) * env_adsr(n, 0.005, 0.4, 0, 0)
    return reverb(widen(mix(x * 0.4, chord([69, 73, 76, 81], 0.4, bell, 0.04, tau=0.15) * 0.35, whoosh(0.35, 600, 7000, 70, 0.3)), 0.7), 0.2, dur=0.9, decay=0.6)
COMBO = [74, 76, 79, 81, 83, 86, 88, 91]
def s_combo(i): return reverb(mix(pluck(nt(COMBO[i]), 0.22, i, 5000, 0.08) * 0.6, bell(nt(COMBO[i] + 12), 0.2, 1.5, 2, 0.06) * 0.3), 0.15, dur=0.6, decay=0.4)
def s_b2b():
    a = chord([50, 57, 62], 0.25, pluck, 0, bright=5000, tau=0.1); b = chord([52, 59, 64, 71], 0.45, pluck, 0, bright=7000, tau=0.18)
    return reverb(widen(mix(a * 0.4, thump(110, 50, 0.06, 0.2, 0.6), at(b * 0.45, 0.12), at(thump(110, 45, 0.08, 0.3, 0.7), 0.12)), 0.6), 0.18, dur=1.0, decay=0.6)
def s_pc():
    arp = mix(*[at(bell(nt(m), 0.9, 2.5, 3.0, 0.35) * 0.3, i * 0.06) for i, m in enumerate([74, 78, 81, 86, 90, 93, 98])])
    pad = saw(nt(62), N(2.0), 7, 0.02, 1) + saw(nt(69), N(2.0), 7, 0.02, 2) + saw(nt(78), N(2.0), 7, 0.02, 3)
    pad = lowpass(pad, 3000) * env_adsr(N(2.0), 0.15, 0.6, 0.6, 1.0, 0.3) * 0.15
    return reverb(widen(mix(arp, pad, thump(100, 40, 0.15, 0.5, 0.8), whoosh(0.6, 500, 9000, 80, 0.2)), 0.9), 0.3, dur=2.2, decay=1.8)
def s_garbage_incoming():
    o = []
    for i, m in enumerate([57, 56]):
        n = N(0.14); x = square(nt(m), n, 0.3) * env_adsr(n, 0.003, 0.12, 0, 0); o.append(at(lowpass(x, 2500) * 0.4, i * 0.16))
    return mix(*o, thump(90, 60, 0.05, 0.3, 0.5))
def s_garbage_rise():
    n = N(0.45); x = saw(np.geomspace(55, 90, n), n, 3, 0.03, 5) * 0.5 + bandpass(noise(n, 90), 100, 1200) * 0.6
    x = lowpass(x, 1500) * env_adsr(n, 0.02, 0.43, 0, 0); x *= 0.75 + 0.25 * np.sign(np.sin(2 * np.pi * 22 * np.arange(n) / SR))
    return mix(softclip(x, 2) * 0.6, at(thump(120, 60, 0.05, 0.2, 0.6), 0.25))
def s_danger():  # loopable 1.0 s (two pulses at 120 BPM); built circularly so it wraps seamlessly
    n = N(1.0); out = np.zeros(n)
    for t0, a in [(0.0, 1.0), (0.22, 0.6)]:
        p = thump(70, 50, 0.07, 0.4, a) + sine(nt(57), N(0.4)) * exp_decay(N(0.4), 0.05) * 0.15 * a
        idx = (np.arange(len(p)) + N(t0)) % n; np.add.at(out, idx, p)
    out += 0.03 * sine(nt(45), n) * (0.5 + 0.5 * np.cos(2 * np.pi * np.arange(n) / n))  # integer cycles of 110 Hz in 1 s
    return to_stereo(lowpass(np.concatenate([out, out, out]), 3000)[n:2 * n])  # steady-state filter -> circular
def s_countdown(): return reverb(mix(bell(nt(81), 0.25, 1.5, 2.0, 0.08), sine(nt(69), N(0.25)) * exp_decay(N(0.25), 0.06) * 0.4), 0.12, dur=0.5, decay=0.4)
def s_go():
    return reverb(widen(mix(chord([74, 78, 81, 86], 0.6, pluck, 0, bright=8000, tau=0.25) * 0.4, bell(nt(93), 0.5, 2, 3, 0.2) * 0.3,
                              thump(130, 50, 0.08, 0.3, 0.8), whoosh(0.3, 1000, 8000, 99, 0.3)), 0.8), 0.2, dur=1.0, decay=0.8)
def s_ko():
    n = N(1.2); boom = softclip(thump(120, 28, 0.3, 1.2, 1.6), 2.5)
    crash = lowpass(noise(n, 101), 5000) * exp_decay(n, 0.25) * 0.5; down = saw(np.geomspace(nt(62), nt(38), n), n, 5, 0.03, 3) * exp_decay(n, 0.4) * 0.25
    return reverb(widen(mix(boom, crash, lowpass(down, 3000), click(102, 0.006, 1500, 1.0)), 0.7), 0.25, dur=1.8, decay=1.4)

# ---------- items ----------
ITEM = {  # base note, sweep direction, character
    "gravity_up": (72, +1), "gravity_down": (60, -1), "preview_hide": (66, 0), "garbage_shield": (76, 0),
    "instant_garbage": (52, -1), "hold_lock": (64, 0), "board_shake": (48, 0)}
def s_cast(kind):
    m, d = ITEM[kind]; n = N(0.4); f = nt(m) * (2.0 ** (d * np.linspace(-0.5, 0.5, n)))
    body = fm(0, 0, 0, n)
    body = np.sin(2 * np.pi * np.cumsum(f) / SR + 2.0 * exp_decay(n, 0.15) * np.sin(2 * np.pi * np.cumsum(f * 2.01) / SR))
    body *= env_adsr(n, 0.03, 0.37, 0, 0)
    sh = whoosh(0.35, 800 if d >= 0 else 6000, 6000 if d >= 0 else 800, zlib.crc32(kind.encode()) % 1000, 0.35)
    extra = chord([m + 12, m + 19], 0.3, bell, 0.05, tau=0.1) * 0.2
    return reverb(widen(mix(body * 0.4, sh, extra), 0.8), 0.22, dur=0.9, decay=0.7, seed=zlib.crc32(kind.encode()) % 97)
def s_hit(kind):
    m, d = ITEM[kind]
    if kind == "board_shake":
        n = N(0.6); x = lowpass(noise(n, 7), 250) * 3 * exp_decay(n, 0.2) * (0.7 + 0.3 * np.sin(2 * np.pi * 14 * np.arange(n) / SR))
        return mix(softclip(x, 2) * 0.7, thump(70, 35, 0.15, 0.6, 1.0))
    if kind == "preview_hide":
        n = N(0.5); return reverb(widen(lowpass(noise(n, 8), 1500) * env_adsr(n, 0.05, 0.45, 0, 0) * 0.7 + whoosh(0.5, 3000, 300, 9, 0.4), 1.0), 0.35, dur=1.0, decay=0.8)
    if kind == "garbage_shield":
        return reverb(widen(mix(chord([m, m + 7, m + 12], 0.6, bell, 0.0, idx=4, ratio=1.414, tau=0.3) * 0.35, thump(200, 120, 0.04, 0.15, 0.4)), 0.8), 0.25, dur=1.0, decay=0.9)
    if kind == "hold_lock":
        return reverb(mix(s_lock(1) * 0.8, at(bell(nt(m + 24), 0.3, 5, 1.41, 0.12) * 0.4, 0.01), click(77, 0.006, 3000, 0.7)), 0.12, dur=0.5, decay=0.3)
    n = N(0.35); sweep = sine(np.geomspace(nt(m + 12), nt(m - 12 * (1 if d < 0 else -1)), n), n) * exp_decay(n, 0.1)
    grit = softclip(saw(nt(m - 12), n, 3, 0.04, 5) * 2, 3) * exp_decay(n, 0.07) * 0.25 if kind == "instant_garbage" else 0 * sweep
    return reverb(widen(mix(sweep * 0.5, lowpass(grit, 3000), thump(110, 45, 0.08, 0.3, 0.8), click(78, 0.004, 2000, 0.6)), 0.6), 0.15, dur=0.7, decay=0.5)
def s_shield_absorb():
    return reverb(widen(mix(bell(nt(88), 0.5, 4, 1.414, 0.2) * 0.4, bell(nt(95), 0.4, 3, 2.76, 0.15) * 0.25, thump(160, 80, 0.04, 0.2, 0.6),
                            whoosh(0.25, 6000, 1500, 111, 0.3)), 0.8), 0.25, dur=0.9, decay=0.7)

# ---------- UI ----------
def u_click(): return mix(bell(nt(84), 0.05, 1.0, 2.0, 0.01) * 0.6, click(201, 0.002, 3000, 0.5))
def u_hover(): return lowpass(sine(nt(93), N(0.04)) * exp_decay(N(0.04), 0.008), 6000) * 0.4
def u_confirm(): return reverb(mix(pluck(nt(76), 0.12, 1, 6000, 0.05) * 0.5, at(pluck(nt(83), 0.25, 2, 7000, 0.08) * 0.5, 0.07)), 0.12, dur=0.5, decay=0.35)
def u_back(): return reverb(mix(pluck(nt(79), 0.12, 3, 4000, 0.05) * 0.5, at(pluck(nt(72), 0.2, 4, 3000, 0.07) * 0.5, 0.06)), 0.1, dur=0.4, decay=0.3)
def u_error(): return mix(lowpass(square(nt(50), N(0.1), 0.4), 1800) * exp_decay(N(0.1), 0.05) * 0.4, at(lowpass(square(nt(49), N(0.16), 0.4), 1800) * exp_decay(N(0.16), 0.07) * 0.4, 0.11))
def u_purchase():
    return reverb(widen(mix(bell(nt(88), 0.15, 2, 3.0, 0.05) * 0.4, at(bell(nt(95), 0.5, 2, 3.0, 0.2) * 0.4, 0.07),
                            at(chord([100, 103, 107], 0.3, bell, 0.03, tau=0.08) * 0.12, 0.12)), 0.6), 0.2, dur=0.8, decay=0.6)
def u_equip():
    return reverb(widen(mix(click(210, 0.005, 1500, 0.8), thump(260, 140, 0.03, 0.1, 0.6), at(chord([79, 86], 0.35, bell, 0.04, idx=3, ratio=1.41, tau=0.12) * 0.3, 0.02),
                            whoosh(0.2, 2000, 7000, 211, 0.2)), 0.6), 0.15, dur=0.6, decay=0.4)

# ---------- registry: id -> (fn, bus, target momentary-max LUFS, loop) ----------
REG = {
 "sfx.move": (s_move, "sfx", -24), "sfx.rotate": (s_rotate, "sfx", -22), "sfx.softdrop": (s_softdrop, "sfx", -26),
 "sfx.land": (s_land, "sfx", -24), "sfx.harddrop": (s_harddrop, "sfx", -14), "sfx.hold": (s_hold, "sfx", -20),
 "sfx.clear1": (lambda: s_clear(1), "sfx", -17), "sfx.clear2": (lambda: s_clear(2), "sfx", -16), "sfx.clear3": (lambda: s_clear(3), "sfx", -15),
 "sfx.clear4": (lambda: s_clear(4), "sfx", -13), "sfx.tspin": (s_tspin, "sfx", -15), "sfx.b2b": (s_b2b, "sfx", -15), "sfx.pc": (s_pc, "sfx", -13),
 "sfx.garbage_incoming": (s_garbage_incoming, "sfx", -17), "sfx.garbage_rise": (s_garbage_rise, "sfx", -18),
 "sfx.danger": (s_danger, "sfx", -22), "sfx.countdown": (s_countdown, "sfx", -17), "sfx.go": (s_go, "sfx", -14), "sfx.ko": (s_ko, "sfx", -13),
 "sfx.shield_absorb": (s_shield_absorb, "sfx", -16),
 "ui.click": (u_click, "ui", -24), "ui.hover": (u_hover, "ui", -30), "ui.confirm": (u_confirm, "ui", -21), "ui.back": (u_back, "ui", -22),
 "ui.error": (u_error, "ui", -21), "ui.purchase": (u_purchase, "ui", -18), "ui.equip": (u_equip, "ui", -19),
}
for v in range(3): REG[f"sfx.lock_v{v + 1}"] = ((lambda v=v: s_lock(v)), "sfx", -18.5)
for i in range(8): REG[f"sfx.combo{i + 1}"] = ((lambda i=i: s_combo(i)), "sfx", -18 + i * 0.3)
for k in ITEM:
    REG[f"sfx.item.{k}.cast"] = ((lambda k=k: s_cast(k)), "sfx", -18)
    REG[f"sfx.item.{k}.hit"] = ((lambda k=k: s_hit(k)), "sfx", -16)
LOOPS = {"sfx.danger"}

def momentary_max(x):
    st = to_stereo(x); blk = N(0.4)
    if len(st) < blk: st = np.pad(st, ((0, blk - len(st)), (0, 0)))
    y = k_weight(st); hop = N(0.05)
    return max(-0.691 + 10 * np.log10((y[i:i + blk] ** 2).mean(0).sum() + 1e-20) for i in range(0, len(y) - blk + 1, hop))

def render(sid):
    fn, bus, target = REG[sid][:3]
    x = to_stereo(fn())
    if sid not in LOOPS: x = trim_tail(x, -60)
    x = fade(x, 0.0005 if sid not in LOOPS else 0, 0)
    x = x * 10 ** ((target - momentary_max(x)) / 20)
    x = limit_tp(x, -1.5) if sid not in LOOPS else x * min(1, 10 ** ((-1.5 - true_peak_db(x)) / 20))
    return x, bus

def main():
    meta = {}
    for sid in REG:
        x, bus = render(sid)
        name = sid.split(".", 1)[1].replace(".", "_"); sub = "ui" if bus == "ui" else "sfx"
        base = os.path.join(OUT, sub, name)
        write_atomic(base, x)
        meta[sid] = dict(file=f"{sub}/{name}.ogg", fallbackWav=f"{sub}/{name}.wav", bus=bus, loop=sid in LOOPS,
                         dur=round(len(x) / SR, 3), tp=round(true_peak_db(x), 2), mmax=round(momentary_max(x), 1))
        print(f"{sid:32s} {len(x)/SR:6.3f}s TP {meta[sid]['tp']:6.2f} dBTP  Mmax {meta[sid]['mmax']:6.1f} LUFS")
    json.dump(meta, open(os.path.join(os.path.dirname(__file__), "sfx_meta.json"), "w"), indent=1)

if __name__ == "__main__": main()
