# 音訊素材授權（Audio Asset Licenses）

## 音效（SFX, Sound Effects）與介面音（UI Sounds）
- 來源：`tools/audio/synth.py` + `tools/audio/make_sfx.py` 以程式合成（Procedural Synthesis），本專案原創，未使用任何取樣（Sample）或第三方音檔，未模仿任何既有遊戲音效。
- 授權：隨本專案授權釋出（專案擁有者自有著作）。

## 音樂（Music）
- 方法：ACE-Step 1.5 本機生成（Text-to-Music Generation），再由 `tools/audio/master_music.py` 剪輯、製作循環點（Loop Point）與母帶處理（Mastering）。
- 程式碼：ACE-Step 1.5，repo `C:\Users\user\swork\github\ACE-Step-1.5`（commit `ca1e85fe9430179831e6bc6be790c332190a3866`），MIT License。
- 模型權重：`acestep-v15-turbo`（DiT, Diffusion Transformer）、`acestep-5Hz-lm-1.7B`（語言模型 LM, Language Model）、`vae`（變分自編碼器 VAE, Variational Autoencoder）、`Qwen3-Embedding-0.6B`；權重目錄 README 標示 `license: mit`。
- 輸出條款：ACE-Step README「License & Disclaimer」未對生成內容另設授權限制；但要求使用者自行確認原創性、揭露 AI 參與（AI Involvement Disclosure），並對著作權（Copyright）風險自負。建議在遊戲 credits 註明「Music generated with ACE-Step 1.5 (AI-assisted)」。
- 注意：AI 生成音樂在部分法域（Jurisdiction）可能不受著作權保護；發行前請自行評估。

| 檔案 | task | 模型 | seed | BPM（Beats Per Minute） / 調性（Key） | 提示詞（Prompt / Caption） |
|---|---|---|---|---|---|
| music/menu | text2music（含 LM 思考 thinking） | v15-turbo + 5Hz-lm-1.7B | 41017 | 104 / F major | instrumental electronic synthwave lounge, warm analog pads, plucky arpeggio, soft sidechained kick, deep sub bass, glassy bell lead melody, relaxed futuristic menu music, clean modern mix, no vocals |
| music/calm | text2music（thinking） | 同上 | 52021 | 128 / D minor | instrumental electronic synthwave, steady four-on-the-floor drums, pulsing bass, shimmering arpeggiator, airy pads, focused puzzle game background music, hypnotic, minimal melody, clean mix, no vocals |
| music/intense | cover（以 calm 為來源 src_audio，audio_cover_strength=0.45） | v15-turbo | 52021 | 128 / D minor | instrumental energetic electronic synthwave, driving drums with fast hi-hats, aggressive saw bass, soaring supersaw lead, high-energy battle game music, tense, powerful, clean loud mix, no vocals |
| music/victory | text2music（thinking） | v15-turbo + 5Hz-lm-1.7B | 7301 | 128 / D major | instrumental short triumphant synthwave fanfare, bright supersaw chords, big drums, uplifting ending, no vocals |
| music/defeat | text2music（thinking） | 同上 | 7302 | 80 / D minor | instrumental short melancholic synth ending, slow descending pad chords, soft piano, sad game over, no vocals |

共同參數：lyrics=`[Instrumental]`、instrumental=true、inference_steps=8、guidance_scale=1.0、LM 負向提示（Negative Prompt）=`vocals, singing, voice, choir, speech, lyrics, chiptune, 8-bit, folk, russian`。完整參數見 `tools/audio/raw_music/*.json`。

- 格式（2026-12-02）：sfx／ui 遊戲內使用 16-bit PCM WAV（Qt 6 QSoundEffect 不能解碼 Ogg），同名 .ogg 為同一母帶的壓縮版；音樂使用 .ogg 串流，.wav 為母帶。授權與來源不變。
