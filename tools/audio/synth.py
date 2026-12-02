"""Small synthesis + mastering toolkit (numpy/scipy). All randomness uses explicit seeds."""
import numpy as np
from scipy import signal

SR = 48000

def t_axis(dur): return np.arange(int(dur * SR)) / SR

def env_adsr(n, a=0.002, d=0.05, s=0.0, r=0.05, sus_time=0.0):
    a_n, d_n, s_n, r_n = (int(x * SR) for x in (a, d, sus_time, r))
    e = np.concatenate([np.linspace(0, 1, max(a_n, 1), endpoint=False),
                        1 - (1 - s) * (1 - np.exp(-5 * np.arange(d_n) / max(d_n, 1))),
                        np.full(s_n, s if d_n else 1.0),
                        (s if (d_n or s_n) else 1.0) * np.exp(-6 * np.arange(r_n) / max(r_n, 1))])
    e = np.pad(e, (0, max(0, n - len(e))))[:n]
    return e

def exp_decay(n, tau): return np.exp(-np.arange(n) / (tau * SR))

def sweep_phase(f0, f1, n, curve="exp"):
    k = np.linspace(0, 1, n)
    f = f0 * (f1 / f0) ** k if curve == "exp" else f0 + (f1 - f0) * k
    return 2 * np.pi * np.cumsum(f) / SR

def sine(f, n, phase=0.0):
    if np.isscalar(f): return np.sin(2 * np.pi * f * np.arange(n) / SR + phase)
    return np.sin(2 * np.pi * np.cumsum(f) / SR + phase)

def saw(f, n, voices=1, detune=0.0, seed=0):
    rng = np.random.default_rng(seed); out = np.zeros(n)
    for v in range(voices):
        dt = 1 + detune * ((v - (voices - 1) / 2) / max(1, voices - 1))
        ff = (f if np.isscalar(f) else np.asarray(f)) * dt
        ph = (np.cumsum(np.broadcast_to(ff, (n,))) / SR + rng.random()) % 1.0
        out += 2 * ph - 1
    out /= voices
    return lowpass(out, 16000)

def square(f, n, duty=0.5):
    ph = (np.cumsum(np.broadcast_to(f, (n,))) / SR) % 1.0
    return lowpass(np.where(ph < duty, 1.0, -1.0), 14000)

def fm(fc, ratio, index, n, index_env=None):
    tt = np.arange(n) / SR
    ie = index if index_env is None else index * index_env
    return np.sin(2 * np.pi * fc * tt + ie * np.sin(2 * np.pi * fc * ratio * tt))

def noise(n, seed): return np.random.default_rng(seed).standard_normal(n)

def _sos(kind, f, order=2, q=None):
    nyq = SR / 2
    if kind == "bp":
        lo, hi = f
        return signal.butter(order, [max(lo, 10) / nyq, min(hi, nyq * 0.99) / nyq], "band", output="sos")
    return signal.butter(order, min(f, nyq * 0.99) / nyq, kind, output="sos")

def lowpass(x, f, order=2): return signal.sosfilt(_sos("low", f, order), x)
def highpass(x, f, order=2): return signal.sosfilt(_sos("high", f, order), x)
def bandpass(x, lo, hi, order=2): return signal.sosfilt(_sos("bp", (lo, hi), order), x)

def sweep_lowpass(x, f0, f1, blocks=64):
    """Time-varying one-pole-ish lowpass by block-wise SOS with state carry."""
    n = len(x); out = np.zeros(n); edges = np.linspace(0, n, blocks + 1).astype(int); zi = None
    for i in range(blocks):
        f = f0 * (f1 / f0) ** (i / max(1, blocks - 1))
        sos = _sos("low", f, 2)
        if zi is None: zi = np.zeros((sos.shape[0], 2))
        out[edges[i]:edges[i + 1]], zi = signal.sosfilt(sos, x[edges[i]:edges[i + 1]], zi=zi)
    return out

def softclip(x, drive=1.0): return np.tanh(x * drive) / np.tanh(drive)

def make_ir(dur=1.2, decay=0.45, seed=1, bright=6000, predelay=0.008):
    """Synthetic stereo reverb impulse response: exponentially decaying, filtered, decorrelated noise."""
    n = int(dur * SR); pd = int(predelay * SR)
    ir = np.zeros((n + pd, 2))
    for ch in range(2):
        nz = noise(n, seed + ch) * np.exp(-np.arange(n) / (decay / 6.9 * SR))
        nz = lowpass(nz, bright, 1)
        ir[pd:, ch] = nz
    ir /= np.sqrt((ir ** 2).sum(axis=0, keepdims=True))
    return ir

def reverb(x, wet=0.2, **kw):
    """Convolution reverb. x mono or stereo -> stereo."""
    st = to_stereo(x); ir = make_ir(**kw)
    w = np.stack([signal.fftconvolve(st[:, c], ir[:, c]) for c in range(2)], 1)
    out = np.zeros_like(w); out[:len(st)] = st
    return out * (1 - wet) + w * wet

def to_stereo(x): return np.stack([x, x], 1) if x.ndim == 1 else x

def widen(x, amount=0.3, delay_ms=9):
    """Haas-free M/S width: side derived from a short-delayed, highpassed copy."""
    st = to_stereo(x); m = st.mean(1); d = int(delay_ms * SR / 1000)
    side = highpass(np.concatenate([np.zeros(d), m[:-d]]) - m, 300) * amount * 0.5
    return np.stack([st[:, 0] + side, st[:, 1] - side], 1)

def pan(x, p):
    th = (p + 1) * np.pi / 4
    return np.stack([x * np.cos(th), x * np.sin(th)], 1) * np.sqrt(2)

def fade(x, fin=0.001, fout=0.01):
    x = x.copy(); n = len(x); a = int(fin * SR); b = int(fout * SR)
    if a: x[:a] *= np.linspace(0, 1, a)[:, None] if x.ndim == 2 else np.linspace(0, 1, a)
    if b: x[n - b:] *= (np.cos(np.linspace(0, np.pi, b)) * 0.5 + 0.5)[:, None] if x.ndim == 2 else (np.cos(np.linspace(0, np.pi, b)) * .5 + .5)
    return x

def trim_tail(x, thresh_db=-60, min_len=0.03):
    st = to_stereo(x); a = np.abs(st).max(1); lim = 10 ** (thresh_db / 20) * a.max()
    idx = np.nonzero(a > lim)[0]
    end = max(int(min_len * SR), idx[-1] + int(0.005 * SR) if len(idx) else len(a))
    return fade(st[:end], 0, min(0.02, end / SR / 4))

# ---------- measurement ----------
def k_weight(x):
    """ITU-R BS.1770-4 K-weighting (pre-filter shelf + RLB highpass) at 48 kHz."""
    b1 = [1.53512485958697, -2.69169618940638, 1.19839281085285]; a1 = [1, -1.69065929318241, 0.73248077421585]
    b2 = [1.0, -2.0, 1.0]; a2 = [1, -1.99004745483398, 0.99007225036621]
    return signal.lfilter(b2, a2, signal.lfilter(b1, a1, x, axis=0), axis=0)

def lufs(x):
    """Integrated loudness, BS.1770-4 gating (400 ms blocks, 75% overlap, -70 abs / -10 rel)."""
    st = to_stereo(x); y = k_weight(st); blk = int(0.4 * SR); hop = int(0.1 * SR)
    if len(y) < blk: y = np.pad(y, ((0, blk - len(y)), (0, 0)))
    ms = np.array([(y[i:i + blk] ** 2).mean(0).sum() for i in range(0, len(y) - blk + 1, hop)])
    L = -0.691 + 10 * np.log10(ms + 1e-20)
    g = ms[L > -70]
    if not len(g): return -99.0
    rel = -0.691 + 10 * np.log10(g.mean()) - 10
    g2 = ms[(L > -70) & (L > rel)]
    return -0.691 + 10 * np.log10(g2.mean())

def true_peak_db(x):
    """True peak (dBTP) by 4x oversampling (BS.1770 Annex 2 style)."""
    st = to_stereo(x); up = signal.resample_poly(st, 4, 1, axis=0)
    return 20 * np.log10(np.abs(up).max() + 1e-12)

def limit_tp(x, ceiling_db=-1.0, iters=6):
    """Static gain + soft limiter so that true peak <= ceiling."""
    y = to_stereo(x).copy(); c = 10 ** (ceiling_db / 20)
    for _ in range(iters):
        tp = 10 ** (true_peak_db(y) / 20)
        if tp <= c: break
        y *= (c / tp) * 0.995
    return y

def lookahead_limiter(x, ceiling_db=-1.2, release=0.08, look=0.005):
    st = to_stereo(x); c = 10 ** (ceiling_db / 20); la = int(look * SR)
    a = np.abs(st).max(1); need = np.minimum(1.0, c / np.maximum(a, 1e-9))
    need = np.concatenate([need[la:], np.ones(la)])
    need = -signal.lfilter([1], [1], -need)  # placeholder (identity)
    # running min over lookahead window then smooth release
    from scipy.ndimage import minimum_filter1d
    g = minimum_filter1d(need, size=2 * la + 1)
    rc = np.exp(-1 / (release * SR)); out = np.empty_like(g); s = 1.0
    for i, v in enumerate(g):
        s = v if v < s else rc * s + (1 - rc) * v
        out[i] = s
    return st * out[:, None]


def write_atomic(base, y):
    """Write base.wav and base.ogg via temp names + os.replace so readers never see partial files."""
    import os, soundfile as sf
    y = to_stereo(y).astype(np.float32)
    tw, to = base + ".tmp.wav", base + ".tmp.ogg"
    sf.write(tw, y, SR, subtype="PCM_16", format="WAV")
    # libsndfile's Vorbis encoder overflows the stack on large single writes: stream in chunks
    with sf.SoundFile(to, "w", SR, y.shape[1], format="OGG", subtype="VORBIS") as f:
        for i in range(0, len(y), 16384): f.write(y[i:i + 16384])
    os.replace(tw, base + ".wav"); os.replace(to, base + ".ogg")
