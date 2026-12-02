"""Trim / loop / master raw ACE-Step renders -> assets/audio/music/*.ogg + .wav, writes music_meta.json."""
import os, json, numpy as np, soundfile as sf
from scipy import signal
from synth import write_atomic, SR, lufs, true_peak_db, lookahead_limiter, to_stereo

HERE = os.path.dirname(os.path.abspath(__file__)); RAW = os.path.join(HERE, "raw_music")
OUT = os.path.join(HERE, "..", "..", "assets", "audio", "music")
XF = 0.25          # loop-seam crossfade, seconds
TARGET = -16.0     # integrated LUFS
BPM = {"menu": 104, "calm": 128, "intense": 128, "victory": 128, "defeat": 80}

def load(tid):
    x, sr = sf.read(os.path.join(RAW, tid + ".wav"), always_2d=True)
    if sr != SR: x = signal.resample_poly(x, SR, sr, axis=0)
    return to_stereo(x[:, :2] if x.shape[1] >= 2 else x[:, 0])

def onset_env(x, hop=480):
    m = x.mean(1); f, t, Z = signal.stft(m, SR, nperseg=2048, noverlap=2048 - hop)
    S = np.log1p(np.abs(Z)); return np.maximum(0, np.diff(S, axis=1)).sum(0), hop

def beat_phase(x, bpm):
    """Offset (s) of the beat grid that best matches onsets."""
    env, hop = onset_env(x); per = 60 / bpm; fr = SR / hop
    cands = np.arange(0, per, 0.005)
    score = [env[np.clip((np.arange(per * 0 + c, len(env) / fr, per) * fr).astype(int), 0, len(env) - 1)].sum() for c in cands]
    return cands[int(np.argmax(score))]

def chroma_frames(x, hop=4800):
    m = x.mean(1); f, t, Z = signal.stft(m, SR, nperseg=8192, noverlap=8192 - hop); A = np.abs(Z)
    pc = (np.round(12 * np.log2(np.maximum(f, 1) / 440)) % 12).astype(int); C = np.zeros((12, A.shape[1]))
    for k in range(12): C[k] = A[(pc == k) & (f > 60) & (f < 4000)].sum(0)
    E = np.log1p(np.abs(Z)[(f > 30) & (f < 12000)].reshape(-1, A.shape[1]))  # spectral envelope
    feat = np.vstack([C / (np.linalg.norm(C, axis=0) + 1e-9), E[::8] / (np.linalg.norm(E[::8], axis=0) + 1e-9)])
    return feat, hop

def pick_loop(x, bpm, min_len=90, max_len=150):
    off = beat_phase(x, bpm); bar = 4 * 60 / bpm; dur = len(x) / SR
    feat, hop = chroma_frames(x); fr = SR / hop; ctx = int(2 * bar * fr)
    def sim(a, b):  # compare 2 bars before each point and 2 bars after each point
        ia, ib = int(a * fr), int(b * fr)
        if ia - ctx < 0 or ib + ctx >= feat.shape[1]: return -1
        return (feat[:, ia - ctx:ia + ctx] * feat[:, ib - ctx:ib + ctx]).sum(0).mean()
    best = None
    for sb in range(2, 24):
        s = off + sb * bar
        for nb in range(1, 200):
            L = nb * bar; e = s + L
            if L < min_len: continue
            if L > max_len or e > dur - 4: break
            if nb % 4: continue          # whole 4-bar phrases only
            sc = sim(s, e)
            if best is None or sc > best[0]: best = (sc, s, e, nb)
    return best, off

def make_loop(x, s, e):
    si, ei, n = int(round(s * SR)), int(round(e * SR)), int(XF * SR)
    y = x[:ei].copy(); w = np.sin(np.linspace(0, np.pi / 2, n)) ** 2
    y[ei - n:ei] = y[ei - n:ei] * (1 - w)[:, None] + x[si - n:si] * w[:, None]  # end flows into what precedes loopStart
    return y, si, ei

def master(x):
    """Gain to TARGET LUFS -> lookahead limiter; iterate so post-limiter loudness lands within 0.3 LU."""
    g = 10 ** ((TARGET - lufs(x)) / 20)
    for _ in range(5):
        y = lookahead_limiter(x * g, -1.8)
        if true_peak_db(y) > -1.5: y *= 10 ** ((-1.55 - true_peak_db(y)) / 20)
        err = TARGET - lufs(y)
        if abs(err) < 0.3: break
        g *= 10 ** (err / 20)
    return y

def seam_report(y, si, ei):
    d = np.abs(np.diff(y, axis=0)).max(1); jump = np.abs(y[ei - 1] - y[si]).max()
    return dict(seamJump=float(jump), p999Diff=float(np.percentile(d, 99.9)), maxDiff=float(d.max()), seamOK=bool(jump <= np.percentile(d, 99.9)))

def write(tid, y):
    os.makedirs(OUT, exist_ok=True); write_atomic(os.path.join(OUT, tid), y)

def stinger(x, bpm, bars, tail=2.0):
    on = np.nonzero(np.abs(x).max(1) > 0.02)[0][0]; L = int((bars * 4 * 60 / bpm + tail) * SR)
    y = x[on:on + L].copy(); f = int(tail * SR); y[-f:] *= (np.cos(np.linspace(0, np.pi / 2, f)) ** 2)[:, None]
    y[:48] *= np.linspace(0, 1, 48)[:, None]; return y

def main():
    meta = {}
    for tid in ["menu", "calm"]:
        x = load(tid); (sc, s, e, nb), off = pick_loop(x, BPM[tid])
        meta[tid] = dict(loopStart=s, loopEnd=e, bars=nb, similarity=float(sc), beatOffset=float(off))
        if tid == "calm":
            xi = load("intense"); n = min(len(x), len(xi))
            # time alignment of intense vs calm is verified separately by check_align.py (chroma peak at lag 0)
            meta["intense"] = dict(meta["calm"])
            yi, si, ei = make_loop(xi, s, e); yi = master(yi); write("intense", yi)
            meta["intense"].update(seam_report(yi, si, ei), lufs=lufs(yi), tp=true_peak_db(yi), dur=len(yi) / SR, loopStartSample=si, loopEndSample=ei)
        y, si, ei = make_loop(x, s, e); y = master(y); write(tid, y)
        meta[tid].update(seam_report(y, si, ei), lufs=lufs(y), tp=true_peak_db(y), dur=len(y) / SR, loopStartSample=si, loopEndSample=ei)
    for tid, bars in [("victory", 3), ("defeat", 2)]:
        y = master(stinger(load(tid), BPM[tid], bars)); write(tid, y)
        meta[tid] = dict(lufs=lufs(y), tp=true_peak_db(y), dur=len(y) / SR)
    for k, v in meta.items(): print(k, json.dumps({a: (round(b, 4) if isinstance(b, float) else b) for a, b in v.items()}))
    json.dump(meta, open(os.path.join(HERE, "music_meta.json"), "w"), indent=1)

if __name__ == "__main__": main()
