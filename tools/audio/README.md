# 遊戲音訊產生管線（Game Audio Pipeline）

產出 `assets/audio/**`（OGG Vorbis 48 kHz + 16-bit WAV 備援 fallback）與 `assets/audio/manifest.json`。

## 環境（Environment）
使用既有 Windows conda 環境 `env_ACE_Step`（已含 numpy、scipy、soundfile、matplotlib、torch），未安裝任何新套件、未寫入系統路徑。以 Windows Python 執行（WSL 內透過 `cmd.exe /c`）：
```
cd C:\Users\user\swork\Tetris\tools\audio
set PYTHONIOENCODING=utf-8
C:\Users\user\dev\anaconda3\envs\env_ACE_Step\python.exe ace_generate.py        # 1. 生成原始音樂（GPU，約 1 分鐘/首）
C:\Users\user\dev\anaconda3\envs\env_ACE_Step\python.exe make_sfx.py            # 2. 合成全部 SFX / UI
C:\Users\user\dev\anaconda3\envs\env_ACE_Step\python.exe master_music.py        # 3. 音樂剪輯、循環、母帶
C:\Users\user\dev\anaconda3\envs\env_ACE_Step\python.exe build_manifest_and_qa.py  # 4. manifest + 量測 + 頻譜圖
C:\Users\user\dev\anaconda3\envs\env_ACE_Step\python.exe check_align.py         # (選) 驗證 calm/intense 對齊
```

## 檔案
| 檔案 | 用途 |
|---|---|
| `synth.py` | 合成工具：振盪器（Oscillator：sine/saw 多聲部失諧 detune/square）、頻率調變（FM, Frequency Modulation）、濾波雜訊（Filtered Noise）、ADSR 包絡（Attack-Decay-Sustain-Release Envelope）、音高掃頻（Pitch Sweep）、時變低通（Time-varying Low-pass）、軟削波（Soft Clipping）、卷積殘響（Convolution Reverb，自產脈衝響應 IR, Impulse Response）、立體聲寬度（Stereo Width, M/S Mid/Side）；量測：ITU-R BS.1770-4 K 加權（K-weighting）整合響度（Integrated Loudness, LUFS: Loudness Units relative to Full Scale）、4 倍超取樣真峰值（True Peak, dBTP: decibels True Peak）、前瞻限制器（Look-ahead Limiter） |
| `make_sfx.py` | 每個音效一個函式，固定亂數種子（Fixed Random Seed）；以「最大瞬時響度（Max Momentary Loudness, 400 ms 視窗）」做響度對齊，真峰值上限 -1.5 dBTP（留給 Vorbis 編碼過衝 overshoot 的餘量，解碼後仍 ≤ -1 dBTP） |
| `ace_generate.py` | 呼叫 ACE-Step 1.5 生成原始音樂到 `raw_music/`（含參數 JSON） |
| `master_music.py` | 拍點相位偵測（Beat Phase Detection）→ 以色度（Chroma）+ 頻譜包絡相似度挑選 4 小節倍數的循環區間 → 0.25 s 等功率交叉淡化（Equal-power Crossfade）讓 loopEnd 接回 loopStart → 響度正規化至 -16 LUFS + 限制器 |
| `build_manifest_and_qa.py` | 以 ffmpeg（`-v error -i f -f null -`，路徑可用環境變數 FFMPEG 覆寫）解碼驗證全部檔案；解碼 OGG 與 WAV 重新量測，輸出 `manifest.json`、`qa_report.json`、`qa_png/*.png` |
| `raw_music/` | ACE-Step 原始輸出（重做母帶需要，勿刪） |

## 原子寫入（Atomic Write）
所有音檔與 manifest 先寫成 `*.tmp.*` 暫存名，再以 `os.replace` 改名，讀取端不會讀到寫一半的檔案。

## 設計重點
- `sfx.lock`（3 個變體 variants）：200→78 Hz 下滑正弦本體 + 300–900 Hz 雜訊中頻 + 3 ms 高通點擊瞬態（Click Transient），長 160 ms，無長尾；明確的「碰」落定感。
- `sfx.land`：首次觸地的輕柔 tick（60 ms、響度比 lock 低約 5.5 LU）。
- `sfx.harddrop`：130 ms 下掃 whoosh + 更重的 150→42 Hz 衝擊 + 短殘響，與 lock 區隔。
- `sfx.combo`：8 個音高階梯變體（D 大調五聲音階向上）。
- `sfx.danger`：1.0 s 心跳脈衝，以環狀（Circular）方式合成，首尾無縫可循環。
- `music.game.calm` / `music.game.intense`：同為 D minor、128 BPM；intense 由 ACE-Step cover 任務以 calm 為來源產生，因此結構時間對齊；兩者長度與循環點完全相同，可同時播放並交叉淡化（Adaptive Layering）。

## 限制
- ACE-Step 在 GPU 上即使固定 seed 也不保證逐位元（Bit-exact）重現；`raw_music/` 才是權威來源。SFX 為完全決定性。
- 未經人耳主觀試聽（Subjective Listening），需使用者聆聽確認。
