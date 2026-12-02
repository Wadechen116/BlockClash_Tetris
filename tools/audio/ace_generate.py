"""Generate raw music stems with ACE-Step 1.5 (run with env_ACE_Step python on Windows).
Usage: python ace_generate.py [track_id ...]
Outputs raw WAV into tools/audio/raw_music/<id>.wav plus <id>.json (params used).
"""
import json, os, sys, shutil, glob

ACE_ROOT = r"C:\Users\user\swork\github\ACE-Step-1.5"
CKPT = r"C:\Users\user\dev\anaconda3\envs\env_ACE_Step\checkpoints"
os.environ.setdefault("ACESTEP_CHECKPOINTS_DIR", CKPT)
sys.path.insert(0, ACE_ROOT)
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "raw_music")

from acestep.handler import AceStepHandler
from acestep.llm_inference import LLMHandler
from acestep.inference import GenerationParams, GenerationConfig, generate_music

NEG = "vocals, singing, voice, choir, speech, lyrics, chiptune, 8-bit, folk, russian"
TRACKS = {
    "menu": dict(caption="instrumental electronic synthwave lounge, warm analog pads, plucky arpeggio, soft sidechained kick, "
                         "deep sub bass, glassy bell lead melody, relaxed futuristic menu music, clean modern mix, no vocals",
                 bpm=104, keyscale="F major", duration=130, seed=41017),
    "calm": dict(caption="instrumental electronic synthwave, steady four-on-the-floor drums, pulsing bass, shimmering arpeggiator, "
                         "airy pads, focused puzzle game background music, hypnotic, minimal melody, clean mix, no vocals",
                 bpm=128, keyscale="D minor", duration=130, seed=52021),
    "intense": dict(caption="instrumental energetic electronic synthwave, driving drums with fast hi-hats, aggressive saw bass, "
                            "soaring supersaw lead, high-energy battle game music, tense, powerful, clean loud mix, no vocals",
                    bpm=128, keyscale="D minor", duration=130, seed=52021, cover_of="calm", cover_strength=0.45),
    "victory": dict(caption="instrumental short triumphant synthwave fanfare, bright supersaw chords, big drums, uplifting ending, no vocals",
                    bpm=128, keyscale="D major", duration=12, seed=7301),
    "defeat": dict(caption="instrumental short melancholic synth ending, slow descending pad chords, soft piano, sad game over, no vocals",
                   bpm=80, keyscale="D minor", duration=12, seed=7302),
}

def main(ids):
    os.makedirs(OUT, exist_ok=True)
    dit = AceStepHandler()
    msg, ok = dit.initialize_service(project_root=ACE_ROOT, config_path="acestep-v15-turbo", device="auto", offload_to_cpu=False)
    print("DiT:", ok, msg); assert ok
    llm = LLMHandler()
    msg, ok = llm.initialize(checkpoint_dir=CKPT, lm_model_path="acestep-5Hz-lm-1.7B", backend="pt", device="auto", offload_to_cpu=False, dtype=None)
    print("LM:", ok, msg)
    if not ok: llm = None
    for tid in ids:
        t = TRACKS[tid]
        kw = dict(task_type="text2music", thinking=llm is not None, caption=t["caption"], lyrics="[Instrumental]",
                  instrumental=True, bpm=t["bpm"], keyscale=t["keyscale"], timesignature="4", vocal_language="unknown",
                  duration=t["duration"], inference_steps=8, guidance_scale=1.0, seed=t["seed"], lm_negative_prompt=NEG)
        if "cover_of" in t:
            kw.update(task_type="cover", src_audio=os.path.join(OUT, t["cover_of"] + ".wav"),
                      audio_cover_strength=t["cover_strength"], thinking=False)
        params = GenerationParams(**kw)
        cfg = GenerationConfig(batch_size=1, use_random_seed=False, seeds=[t["seed"]], audio_format="wav")
        tmp = os.path.join(OUT, "_tmp_" + tid)
        shutil.rmtree(tmp, ignore_errors=True)
        res = generate_music(dit, llm, params=params, config=cfg, save_dir=tmp)
        print(tid, res.success, res.status_message, res.error if hasattr(res, "error") else "")
        if not res.success: continue
        wavs = glob.glob(os.path.join(tmp, "**", "*.wav"), recursive=True)
        shutil.move(wavs[0], os.path.join(OUT, tid + ".wav"))
        shutil.rmtree(tmp, ignore_errors=True)
        meta = dict(model="ACE-Step 1.5 acestep-v15-turbo + acestep-5Hz-lm-1.7B", **{k: v for k, v in kw.items() if k != "src_audio"},
                    negative_prompt=NEG, src=t.get("cover_of"))
        json.dump(meta, open(os.path.join(OUT, tid + ".json"), "w"), indent=1)

if __name__ == "__main__":
    main(sys.argv[1:] or list(TRACKS))
