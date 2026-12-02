"""Check calm/intense time alignment: correlation of onset envelopes and chroma at lags of whole beats."""
import numpy as np
from master_music import load, onset_env, chroma_frames
a, b = load("calm"), load("intense"); n = min(len(a), len(b)); a, b = a[:n], b[:n]
ea, h = onset_env(a); eb, _ = onset_env(b); beat = 60 / 128 * 48000 / h
ca, hc = chroma_frames(a); cb, _ = chroma_frames(b); beatc = 60 / 128 * 48000 / hc
for k in range(-4, 5):
    L = int(round(k * beat)); x, y = (ea[max(0, L):], eb[:len(eb) - max(0, L)]) if L >= 0 else (ea[:L], eb[-L:])
    m = min(len(x), len(y)); r = np.corrcoef(x[:m], y[:m])[0, 1]
    Lc = int(round(k * beatc)); X = ca[:, max(0, Lc):ca.shape[1] + min(0, Lc)]; Y = cb[:, max(0, -Lc):cb.shape[1] - max(0, Lc)]
    m = min(X.shape[1], Y.shape[1]); s = (X[:12, :m] * Y[:12, :m]).sum(0).mean()
    print(f"lag {k:+d} beats: onset r={r:.3f}  chroma sim={s:.3f}")
