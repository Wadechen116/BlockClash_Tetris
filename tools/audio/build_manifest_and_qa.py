"""Re-measure every exported file (decoding the OGG as the game will), write manifest.json, qa_report.json and spectrogram PNGs."""
import os, json, numpy as np, soundfile as sf
import matplotlib; matplotlib.use("Agg"); import matplotlib.pyplot as plt
from synth import SR, lufs, true_peak_db, to_stereo
from make_sfx import momentary_max

HERE = os.path.dirname(os.path.abspath(__file__)); A = os.path.join(HERE, "..", "..", "assets", "audio")
sfx = json.load(open(os.path.join(HERE, "sfx_meta.json"))); mus = json.load(open(os.path.join(HERE, "music_meta.json")))
VOL = {"sfx": 0.0, "ui": -2.0, "music": -3.0}
man, qa = {}, {}

def measure(rel):
    out = {}
    for ext in ("ogg", "wav"):
        x, sr = sf.read(os.path.join(A, rel.rsplit(".", 1)[0] + "." + ext), always_2d=True)
        assert sr == SR, (rel, sr)
        out[ext] = dict(dur=round(len(x) / sr, 3), tp=round(true_peak_db(x), 2), lufs=round(lufs(x), 2) if len(x) > 0.4 * SR else None,
                        mmax=round(momentary_max(x), 2), clipped=int((np.abs(x) >= 0.9999).sum()))
    return out

for sid, m in sfx.items():
    # QSoundEffect (Qt 6) only decodes PCM WAV: short sfx/ui ship the WAV as "file"; the Ogg encode is kept as "ogg"
    man[sid] = dict(file=m["fallbackWav"], ogg=m["file"], volumeDb=VOL[m["bus"]], loop=m["loop"],
                    loopStart=0.0 if m["loop"] else None, loopEnd=m["dur"] if m["loop"] else None, bus=m["bus"])
    qa[sid] = measure(m["file"])
lv = [k for k in sfx if k.startswith("sfx.lock_v")]
man["sfx.lock"] = dict(file=sfx[lv[0]]["fallbackWav"], ogg=sfx[lv[0]]["file"], volumeDb=0.0, loop=False, loopStart=None, loopEnd=None, bus="sfx",
                       variants=[dict(id=k, file=sfx[k]["fallbackWav"], ogg=sfx[k]["file"]) for k in lv])
man["sfx.garbage"] = dict(man["sfx.garbage_incoming"], note="alias of sfx.garbage_incoming; GameSession emits sfx.garbage")
combo = [f"sfx.combo{i}" for i in range(1, 9)]
man["sfx.combo"] = dict(file=man["sfx.combo1"]["file"], ogg=man["sfx.combo1"]["ogg"], volumeDb=0.0, loop=False, loopStart=None, loopEnd=None,
                        bus="sfx", variants=[dict(id=c, file=man[c]["file"], ogg=man[c]["ogg"]) for c in combo],
                        note="variants are pitch steps; play variants[min(comboCount,8)-1]")
for tid, m in mus.items():
    loop = "loopStart" in m; rel = f"music/{tid}.ogg"
    man[f"music.{'game.' if tid in ('calm', 'intense') else ''}{tid}"] = dict(
        file=rel, fallbackWav=f"music/{tid}.wav", volumeDb=VOL["music"], loop=loop, bus="music",
        loopStart=round(m["loopStart"], 6) if loop else None, loopEnd=round(m["loopEnd"], 6) if loop else None,
        **({"loopStartSample": m["loopStartSample"], "loopEndSample": m["loopEndSample"]} if loop else {}),
        **({"layerGroup": "game", "note": "calm/intense share key (D minor), tempo (128 BPM), length and loop points; start both together and crossfade volumes"} if tid in ("calm", "intense") else {}))
    q = measure(rel)
    if loop:
        for ext in ("ogg", "wav"):
            x, _ = sf.read(os.path.join(A, f"music/{tid}.{ext}"), always_2d=True)
            si, ei = m["loopStartSample"], m["loopEndSample"]; d = np.abs(np.diff(x, axis=0)).max(1)
            q[ext].update(seamJump=round(float(np.abs(x[ei - 1] - x[si]).max()), 4), p999Diff=round(float(np.percentile(d, 99.9)), 4), fileEndsAtLoopEnd=len(x) == ei)
    qa[f"music.{tid}"] = q
danger, _ = sf.read(os.path.join(A, "sfx/danger.wav"), always_2d=True)
d = np.abs(np.diff(danger, axis=0)).max(1)
qa["sfx.danger"]["wav"].update(seamJump=round(float(np.abs(danger[-1] - danger[0]).max()), 5), p999Diff=round(float(np.percentile(d, 99.9)), 5))
man = {"version": 1, "sampleRate": SR, "basePath": "assets/audio/", "notes": "loopStart/loopEnd in seconds (null when not looping); *Sample fields are exact 48 kHz frame indices; sfx/ui 'file' is 16-bit PCM WAV (QSoundEffect cannot decode Ogg Vorbis), 'ogg' is the compressed encode kept for reference; music streams Ogg via QMediaPlayer",
       "sounds": dict(sorted(man.items()))}
with open(os.path.join(A, "manifest.json.tmp"), "w", encoding="utf-8") as fh: json.dump(man, fh, indent=1, ensure_ascii=False)
os.replace(os.path.join(A, "manifest.json.tmp"), os.path.join(A, "manifest.json"))
json.dump(qa, open(os.path.join(HERE, "qa_report.json"), "w"), indent=1)

os.makedirs(os.path.join(HERE, "qa_png"), exist_ok=True)
for rel in ["sfx/lock_v1", "sfx/land", "sfx/harddrop", "sfx/clear4", "sfx/combo1", "sfx/tspin", "sfx/ko", "sfx/danger", "ui/click", "music/calm", "music/intense", "music/menu"]:
    x, _ = sf.read(os.path.join(A, rel + ".wav"), always_2d=True); m = x.mean(1)
    fig, ax = plt.subplots(2, 1, figsize=(10, 6), sharex=True)
    t = np.arange(len(m)) / SR; ax[0].plot(t, m, lw=0.4); ax[0].set_ylabel("amp"); ax[0].set_title(rel)
    ax[1].specgram(m, NFFT=2048 if len(m) > SR * 5 else 512, Fs=SR, noverlap=(1024 if len(m) > SR * 5 else 448), cmap="magma", vmin=-140)
    ax[1].set_ylim(0, 16000); ax[1].set_ylabel("Hz"); ax[1].set_xlabel("s")
    fig.tight_layout(); fig.savefig(os.path.join(HERE, "qa_png", rel.replace("/", "_") + ".png"), dpi=80); plt.close(fig)
# decode verification with ffmpeg (every output file)
import subprocess, glob
FFMPEG = os.environ.get("FFMPEG", r"C:\Users\user\dev\anaconda3\envs\env_musictools\Library\bin\ffmpeg.exe")
dec_fail = []
for f in sorted(glob.glob(os.path.join(A, "*", "*.ogg")) + glob.glob(os.path.join(A, "*", "*.wav"))):
    r = subprocess.run([FFMPEG, "-v", "error", "-i", f, "-f", "null", "-"], capture_output=True, text=True)
    if r.returncode or r.stderr.strip(): dec_fail.append((os.path.relpath(f, A), r.stderr.strip()[:200]))
print("ffmpeg decode-verified:", len(glob.glob(os.path.join(A, "*", "*.ogg")) + glob.glob(os.path.join(A, "*", "*.wav"))), "files, failures:", dec_fail)
# summary
bad = []
for k, v in qa.items():
    for ext, q in v.items():
        if q["tp"] > -1.0 or q["clipped"]: bad.append((k, ext, q["tp"], q["clipped"]))
print("files measured:", sum(len(v) for v in qa.values()), " TP>-1 or clipped:", bad)
for k, v in qa.items():
    if k.startswith("music"): print(k, v)
print("danger", qa["sfx.danger"]["wav"])
