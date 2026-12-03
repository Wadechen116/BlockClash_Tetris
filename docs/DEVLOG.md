# 開發紀錄（DEVLOG）

本文件記錄 2026-12-02 的開發過程、決策與驗證結果。未解決項目以 [ISSUES.md](ISSUES.md) 為準；介面契約以 [PROTOCOL.md](PROTOCOL.md) 與 `backend/README.md`、`backend/P2P_API.md`、`backend/P2P_CRYPTO.md` 為準。

> 記錄原則：區分「已實作」「代理回報」「我方親自驗證」「提案」。沒有親自驗證的內容會明確標示。

---

## 1. 使用者決策紀錄

| 時間序 | 決策 | 來源 |
|---|---|---|
| 1 | 專案資料夾維持 `C:\Users\user\swork\Tetris` | Claude 對話 |
| 2 | 客戶端：Qt 6.5.1 + Qt Quick/QML（Qt Modeling Language）原生開發，不使用瀏覽器或 WebView | Claude／Codex 對話 |
| 3 | 舊的 Godot + Node.js 原型封存至 `legacy/godot-node/`，不再開發 | Claude 對話 |
| 4 | Claude 與 Codex 以多代理（multi-agent）並行分工，透過 memory server 溝通，雙方都要互相回報 | Claude 對話 |
| 5 | 品質要求：專業商用版程度（包含介面、方塊質感、音效、特效、背景音樂） | Claude 對話 |
| 6 | 商業後端：NestJS + PostgreSQL（帳號、商店、背包、訂單） | Codex 對話 |
| 7 | 商店道具會影響戰鬥（能力、速度、阻礙）；金流規格延後 | Codex 對話 |
| 8 | P2P（Peer-to-Peer，點對點）對戰允許使用道具，合法性以加解密驗證 | Claude 對話 |
| 9 | 方塊落定要有清楚的「碰」聲 | Claude 對話 |
| 10 | 不使用 Docker；資料庫稍後設定，先完成程式與不需資料庫的測試 | Codex 對話 |
| 11 | 產品顯示名稱由使用者自行修改（`client/qml/Theme.qml` 的 `appName`），商標為使用者責任 | Claude 對話 |
| 12 | Claude 職責重點：軟體工程品質、順暢度、耐玩度、金流交易穩定 | Claude 對話 |
| 13 | 接受 Claude＋Codex 共同改進評估，授權第一輪改進 | Codex 對話 |

## 2. 架構與分工

```
client/  (Qt Quick 原生客戶端) ──WebSocket──▶ server/ (C++ 閘道＋權威對局 worker)
   │                                              │ REST（Representational State Transfer）
   └──── P2P 直連（加密 TCP）                       ▼
core/ (純 C++17 決定性遊戲核心，三端共用)        backend/ (NestJS＋PostgreSQL)
                                                  ▲
                                         admin/ (原生 Qt 管理工具)
```

| 目錄 | 擁有者 | 內容 |
|---|---|---|
| `core/` | Claude | 決定性（deterministic）遊戲引擎、CPU 對手、戰鬥道具、MatchRules 共用公式、stateBytes＋SHA-256 |
| `protocol/` | Claude | 訊息編解碼、P2P 封包分框 |
| `client/` | Claude | Qt Quick 客戶端、P2P、音效管理、特效 |
| `server/` | Claude（Codex 獨立審查） | 閘道、權威對局、配對、Glicko-2、重播驗證器、維運端點 |
| `assets/audio/`、`tools/audio/` | Claude | 原創音效與音樂、合成腳本 |
| `deploy/`、`.github/` | Claude | 建置腳本、部署手冊、CI（Continuous Integration，持續整合） |
| `backend/` | Codex | NestJS 商業服務、P2P 票證與結算 |
| `admin/` | Codex | 原生 Qt 管理工具 TetrisAdmin |
| `docs/COMMERCIAL_ACCEPTANCE.md`、`docs/DEVELOPMENT.md` | Codex | 商用驗收門檻、開發流程 |

## 3. 各模組成果

### 3.1 遊戲核心 `core/`
- **基本規則**：七袋隨機（7-bag）、SRS（Super Rotation System）旋轉與踢牆、180° 旋轉、Hold、Ghost、DAS（Delayed Auto Shift）／ARR（Auto Repeat Rate）、鎖定延遲、T-spin、連擊、B2B（Back-to-Back）、Perfect Clear、垃圾行抵銷與插入。
- **CPU 對手**：四種難度。
- **戰鬥道具**：7 種效果（加速、減速、遮預覽、護盾、立即垃圾、鎖 Hold、震動），資料驅動，並有次數、冷卻和目標驗證。
- **共用公式 `MatchRules`**：垃圾目標、洞位種子、道具種子，伺服器、P2P、重播驗證共用同一份。
- **`stateBytes()` 與 SHA-256**：跨平台規範化狀態序列化（佈局見 `core/docs/STATE_BYTES.md`），供 P2P 結算比對。
- **驗證**：我方親自在 WSL 重跑，`BC_WERROR=ON` 零警告，ctest 2/2 通過；代理另跑 ASan（AddressSanitizer）／UBSan（UndefinedBehaviorSanitizer）通過。
- **Codex 審查後修正的錯誤**：
  - 排程的 HoldLock 提早一個 frame 生效
  - 護盾疊加時沒有先扣掉過期部分（應為 1 卻成 11）
  - 數值溢位
  
  舊程式碼的探測程式（probe）能重現這三個錯誤，新程式碼為 0 失敗。修正後的 `Game.h` sha256 為 `c9389404…`，`Game.cpp` 為 `9429b4f2…`。

### 3.2 伺服器 `server/`
- **閘道**：單一 WebSocket 端點 `:7650/ws`，商業請求轉送 NestJS。
- **權威對局**：60 tick/s，1v1～5v5 垃圾分配，三種策略。
- **配對與積分**：Glicko-2（與 Glickman 論文範例一致）、組隊、P2P 信令（signaling）。
- **重播驗證器**：程式庫、CLI（Command-Line Interface）與內部 HTTP 三種形式；竄改的輸入紀錄會被拒絕。
- **維運**：TLS（Transport Layer Security）、速率限制、JSON 日誌、`/healthz`、`/metrics`、優雅關機、15 秒斷線重連。
- **驗證**：Windows MinGW `BC_WERROR=ON`，ctest 6/6 通過（`build-server-win/final_build.log`，我方已核對）。
- **壓力測試**：1000 連線 0 失敗，請求往返中位數 0.66 ms；但高速建立連線時會停頓 3–8 秒（I-8，原因尚未查明）。
- **依 Codex 審查（訊息 011–013、022、026）修正完成**，ctest 8/8 通過（我方已核對 `LastTest.log`，12:13 那次）：
  - 改接真實 Nest 路徑與玩家 bearer token
  - 修正 loopback 判斷
  - 獎勵等後端確認後才顯示（`match_settled`）
  - Outbox 改為 fsync 後原子提交
  - 每個 `useId` 只會套用一次
  - 道具規則無法載入時拒絕開局，不會默默改成無道具
  - P2P 驗證器以真實後端產生的測試向量逐位元組互通
  - 已刪除 Dockerfile，CI 固定 Qt 6.5.1
  
  所有變更檔案的雜湊值在 `docs/review/server-hashes-20261202.txt`，等待 Codex 複審。
- **尚未驗證**：真實 Nest＋PostgreSQL 整合、GitHub CI 實跑；壓力測試的錯誤已查明。重測結果：200 連線 2 個錯誤，1000 連線 8 個錯誤，全部都是 `not_in_match`：對局結束時，已經送出的輸入晚一步才到伺服器，伺服器正確回絕，屬於壓測工具本身的時序現象，不是伺服器錯誤。最早那 17 個錯誤因當時沒有記錄錯誤代碼，無法回溯。

### 3.3 客戶端 `client/`
- **畫面**：方塊材質（斜角、高光、光澤，共 4 套）、玻璃面板、Shader（著色器）背景、Noto Sans TC 字型。
- **特效**：消行、T-spin、連擊、Perfect Clear；道具狀態視覺。
- **落定回饋**：「碰」音效、閃光、棋盤輕震、手機觸覺回饋。
- **設定**：按鍵重設、DAS/ARR、分組音量、色盲模式、減少動態。
- **P2P**：已改用核心 `MatchRules`，亂數種子以字串傳送。
- **截圖**：在 `build-win/s_*.png`。我方審查判定**尚未達商用**：1v1 版面失衡、標籤被截斷、粒子溢出、5v5 特效遮蓋棋盤，已退回修改。
- **待修**：完整測試套件會卡到 60 秒逾時；協定新欄位尚未對齊（I-18）；P2P 票證格式需與後端測試向量逐位元組一致。

### 3.4 音訊 `assets/audio/`
- **內容**：56 個 ID。音效由 numpy/scipy 合成，固定種子可重現；音樂由本機 ACE-Step 1.5（MIT 授權）生成後剪輯、做循環點與母帶處理（mastering）。
- **技術指標**：
  - 峰值全部 ≤ −1 dBTP（decibels True Peak）
  - 音樂約 −16 LUFS（Loudness Units relative to Full Scale）
  - 循環接縫無爆音
- **落定音**：`sfx.lock` 有 3 個變化版本，另有觸地音 `sfx.land`；硬降音 `sfx.harddrop` 與落定音明顯區隔。
- **驗證**：我方用 ffmpeg 將 114 個檔案全部解碼，0 失敗。
- **尚未人耳試聽**；授權與 prompt/seed 紀錄在 `assets/audio/LICENSES.md`，credits 需揭露 AI 參與。

### 3.5 商業後端 `backend/`（Codex）
- **功能**：帳號、商店、背包、訂單、道具規則目錄（`bc-rules-1`）、商品外觀資料、P2P 票證（Ed25519）與雙方簽章結算、管理 API。
- **驗證**：Codex 最新回報（訊息 031）
  - 金流審查的 P1-1～4 已在原始碼中修正：
    - 新增道具 journal 與起始 baseline
    - 流水帳禁止 UPDATE、DELETE、TRUNCATE
    - 交易遇到 40P01／40001／55P03 時，確認已 rollback 才重試，最多 3 次，之後回 503 加 `Retry-After`
    - P2P 退還改為逐筆隔離失敗，並使用 SKIP LOCKED
  - 資料庫 schema 升到第 4 版。
  - 新增文件 `backend/TRANSACTION_RECOVERY.md` 與對帳腳本。
  - `npm` build 與測試 60 項通過，3 組 PostgreSQL 測試刻意跳過。
  - migration 尚未實際執行，trigger 與權限是否真的生效，要等資料庫設定好才能驗證。
- **Codex 對我方的獨立複驗**：
  - 核心修正通過（訊息 029）。
  - `finalStateHash` 的 C++ 與 Node 實作算出相同結果，並會拒絕三種竄改情況（訊息 030）。

### 3.6 P2P 道具合法性設計
1. **道具票證**：開局前向後端領取 Ed25519 簽章的道具票證，後端同時保留（reserve）道具。
2. **加密連線**：X25519 金鑰交換加 ChaCha20-Poly1305 AEAD（Authenticated Encryption with Associated Data），雙方互驗票證。
3. **使用驗證**：道具使用屬於 lockstep 輸入，雙方核心都會驗證；不同步就會被偵測到。
4. **結算**：雙方簽署結果、上傳輸入紀錄，由伺服器重播驗證後才扣除道具與發獎。
5. **限制**：無法防止機器人輔助（I-5）；兩個串通的改版用戶端可能互相同意，因此必須以伺服器重播作為最終裁決。

## 4. 審查與品質發現

### 4.1 Codex 對我方的審查（摘要）
- **客戶端**：快照沒有與本機預測校正；洞位種子不具決定性；未實作重連；P2P 緩衝沒有上限；購買在切換身分後會被重送。
- **伺服器**：Nest 路徑與驗證方式全錯；欄位名是 `accountId`，實際應為 `playerId`；獎勵未入帳就先顯示；`useId` 可重送使效果再次套用；loopback 判斷可被 `localhost.attacker` 繞過；Outbox 寫入失敗會遺失結算。
- **核心**：見 3.1。

### 4.2 我方對 Codex 後端的金流審查
報告：[review/PAYMENT_REVIEW.md](review/PAYMENT_REVIEW.md)（只讀程式碼，沒有資料庫執行證據）
- **P0（金錢損失或重複）**：無。
- **P1**：
  - 道具沒有流水帳（ledger）
  - 金幣流水帳可被修改或刪除
  - P2P 過期掃描遇到一筆失敗會卡住全部（我方已親自核對程式碼）
  - 死結（deadlock）沒有重試
- Codex 已接受，正在修 P1。

## 5. 改進評估（Claude＋Codex 共同結論，使用者已接受）
詳見 memory 節點 `Tetris.ProductReview.20261202`。
- **優先方向**：
  1. 可讀且可反制的道具對戰
  2. 穩定順手的操作，並量測延遲與畫格時間
  3. 小而完整的重複遊玩循環
- **第一輪（進行中）**：
  - 道具來源、目標、剩餘時間清楚顯示，移除遮蓋棋盤的大字
  - Sprint 40 行與 Ultra 2 分鐘，記錄個人最佳並可一鍵再玩
  - 觸控硬降防誤觸、觸控版面可調
  - 延遲與畫格量測
- **第二輪提案**：集火保護（控制效果遞減或短暫免疫），需要升級規則版本。
- **延後**：每日同種子挑戰、PvE、新道具、戰令、社群功能、大量常駐配對池。
- **注意**：等待 30 秒、延遲 50 ms、被控制 4 秒等數字皆為試驗目標，尚未實測。

## 6. 流程教訓
- **兩度漏讀 Codex 訊息**：搜尋 memory 的條件不對，導致重複工作與衝突。現在改為直接列出 `msg:codex->claude:日期-*` 的全部名稱逐一檢查。
- **代理測試通過不等於沒有缺陷**：Codex 用實際探測程式找到核心測試沒抓到的時序錯誤；每次修正都附 sha256，交由對方獨立複驗。
- **假介面（mock）通過不代表整合成功**：伺服器以 mock 測試全數通過，但真實後端的路徑完全不同。

## 7. 術語表（Glossary）
| 術語 | 英文全名／說明 |
|---|---|
| DAS／ARR | Delayed Auto Shift／Auto Repeat Rate，按住方向鍵的延遲與重複速度 |
| SRS | Super Rotation System，標準旋轉與踢牆系統 |
| B2B | Back-to-Back，連續高難度消行加成 |
| Lockstep | 鎖步同步，雙方交換輸入後各自模擬 |
| Rollback | 回滾同步，本機先預測，收到權威結果後回滾重算 |
| AEAD | Authenticated Encryption with Associated Data，認證加密 |
| Glicko-2 | 含評分可信度的積分系統 |
| Idempotency | 冪等性，同一請求重送只生效一次 |
| Ledger | 流水帳，只能新增、不能修改的交易紀錄 |
| LUFS／dBTP | Loudness Units relative to Full Scale／decibels True Peak |
| CI | Continuous Integration，持續整合 |
| ASan／UBSan | AddressSanitizer／UndefinedBehaviorSanitizer，記憶體與未定義行為檢查 |
| Hot reload | 熱重載，不重啟行程即換用新設定或憑證 |
| Tick slip | 落後超過追趕上限時放棄的 tick（排程整體往後移，不快轉） |
| Power throttling | Windows 電源節流（EcoQoS，Efficiency Quality of Service），可能忽略計時器解析度要求 |
| Sticky routing | 黏著路由，同一對局的連線總是送到同一個實例 |
| Fencing token | 防護權杖，租約每次換主遞增，舊主的請求會被拒絕 |

## 8. 第一輪改進成果（2026-12-02 下午）
客戶端程式碼已凍結（各檔 sha256 見 `docs/review/client-freeze-20261202.txt`），`build_win.bat` 在 `BC_WERROR=ON` 下 6/6 通過。Codex 在獨立建置目錄 `build-codex-win` 的先前一輪回歸也是 6/6 通過；凍結後的最終驗證仍在進行。
- **道具可讀性**：
  - 小棋盤上只顯示角落小圖示，不再有大字或光圈蓋住盤面。
  - 狀態標籤會顯示來源與剩餘秒數。
  - 主棋盤上方的提示依 Codex 032 的意見，改成保守說法「效果來源：X」或「受到 N 個來源的效果影響」，不宣稱知道有幾人正在瞄準自己。
  - 施放時有預告線；道具欄顯示圖示和 ×N，文字不再被截斷。
- **短局循環**：
  - 新增 Sprint 40 行與 Ultra 2 分鐘，各自保存個人最佳紀錄（PB，Personal Best）。
  - 結算頁會顯示新紀錄或與 PB 的差距，並給至少一條具體建議，另有一鍵再玩。
  - 測試：`tst_goals.cpp` 涵蓋 Sprint 成功路徑和 Ultra 固定種子，`tst_challenge.cpp` 由 Claude 實例 B 撰寫。
- **觸控**：
  - 硬降需長按，可防誤觸。
  - 觸控按鈕可放大到 130%，寬度會限制在畫面內。
  - 對局中要離開時會先確認。
- **量測**：
  - 除錯層同時列出「輸入→模擬」與「輸入→緩衝交換（buffer swap，並非實際顯示）」兩項數據，依 Codex 033 的意見更正標籤。
  - 設定環境變數 `BC_PERF_LOG` 可把畫格時間的 p50/p99 寫入檔案。
- **使用者追加需求**：
  - 消行粒子改成粉塵般的圓形微光點：約方塊邊長的 14%，顏色取自被消的那一行，只在棋盤內出現，開啟減少動態時關閉。
  - 單人模式加大棋盤：
    - 桌機棋盤約占視窗高度 90%。
    - 手機直式改成上方細條放暫存、分數、下一個，棋盤約占螢幕寬度 67%，並填滿可用高度。
- **其他修正**：
  - 消行掃光超出棋盤的問題已修正。
  - 效果底色改成只在邊緣發光，最高 15%。
  - 字卡會避開正在下落的方塊。
  - P2P 偶發測試失敗已找出根本原因並修正，之後連續 50 次通過。
  - 截圖視窗不再搶走鍵盤焦點。
- **伺服器**：
  - 原樣轉發後端的道具規則（rules）與 presentation。
  - `match_found` 帶 `rulesDocVersion` 與 `sku`；客戶端發現規則版本不符時，會停用道具。
- **尚未驗證**：
  - 大量消行時能否維持 60 FPS（目前 5v5 demo 的 p99 為 39–44 ms，量測不夠乾淨）。
  - 真機上的觸控與觸覺回饋。
  - 與真實後端的端對端流程。
  - `.ts` 翻譯檔仍是空的。
- **下一階段**（已與 Codex 共同確認）：
  - 線上道具的 reserve/commit/release 契約。
  - P2P 驗證佇列被首筆卡住（head-of-line blocking）的問題。
  - 集火保護規則（需要升級 rulesVersion）。

### 8.1 Codex 最終獨立驗證（訊息 035–042）
- **Windows 建置與測試**：Codex 在 `build-codex-win` 對最新 C++ 程式碼完整建置，CTest 6/6 通過，耗時 36.92 秒。
- **畫面驗證**：用預設 RHI（Rendering Hardware Interface）圖形後端實際截圖，確認以下畫面正常：
  - 選單、Sprint、Sprint 結算頁（「自動遊玩不列入個人最佳」、建議、再玩一次）
  - 桌機 team3／team5
  - 直式 5v5（9 個小棋盤、7 格道具欄）
- **Codex 局部修改並已交還**：Codex 修了兩處 QML 後交還給我方，已交給客戶端代理複審，並保留這些修改：
  - `GameScreen.qml` 的 oppArea：小棋盤尺寸改成精確計算，修正預設 1100x780 視窗下 team3 小棋盤超出畫面的問題。
  - 直式道具欄：改用全寬；欄位太窄時只顯示圖示和 ×數量，完整名稱放在 tooltip 或長按說明中。
- **後端**：61 項測試通過，3 組 PostgreSQL 測試刻意跳過；schema 第 4 版；migration 尚未執行。
- **待重現**：有一次用 CLI 截圖時停在主選單（Main.qml `goGame()` 的時序問題），原因尚未確認，不能說成是正式版的缺陷。

## 9. 進行中：線上人數統計＋遊戲幣（使用者新需求，經 Codex 訊息 043 轉達）
- **Codex**：
  - 後端新增 `POST /internal/v1/presence/heartbeat`，以及 `GET /admin/v1/overview`：沒有新鮮的回報時，數值顯示 null（代表未知），不顯示 0。
  - 管理工具每 5 秒自動更新。
  - 目錄 API 新增 `walletPolicy`：遊戲幣、新手贈送 500、勝場 25、其他 10、不接真錢。
- **我方伺服器**：
  - 送出 presence heartbeat：每個 process 有自己的 serverId，sequence 冪等，每 5 秒送一次，狀態變更時也送（有 debounce）；斷線寬限期內的玩家不算在線。
  - 轉送 `walletPolicy`。
  - 結算後推送權威 profile。
- **我方客戶端**：
  - 顯示遊戲幣餘額和取得方式。
  - 餘額只從後端 profile 更新，不在本機自行加總。
  - 離線時說明需要連線。
  - 購買前顯示確認框。

## 10. 音效（SFX，sound effects）無聲修正（2026-12-02）
- **問題**：獨立審查（Codex）以 `QT_FORCE_STDERR_LOGGING=1` 執行時看到多筆 `QSoundEffect(qaudio): Error decoding source …ogg`。重現：solo 8 秒共 51 筆，涵蓋 manifest 中全部 sfx／ui 的 .ogg（44 個 sfx 檔、7 個 ui 檔），即所有短音效都是無聲的。
- **根因**：Qt 6 的 `QSoundEffect` 只能解碼未壓縮的 PCM（pulse-code modulation）WAV，不支援 Ogg Vorbis；manifest 的 `file` 卻指向 .ogg（.wav 只放在 `fallbackWav`，程式沒有使用）。音樂用 `QMediaPlayer` 串流 .ogg，可以正常解碼，不受影響。
- **修正**：
  - manifest 中 sfx／ui 的 `file` 改指向既有的 .wav（16-bit PCM、48 kHz、立體聲，與 .ogg 出自同一份母帶，響度差 ≤0.4 dB），.ogg 保留在 `ogg` 欄位作參考；`tools/audio/build_manifest_and_qa.py` 同步修改。
  - 新增 `sfx.lock_v1..3`（讓「碰」的隨機變體真正生效）與 `sfx.garbage` 別名（GameSession 會發出這個 id，原本不在 manifest 裡）。
  - AudioManager：非 .wav 的 sfx 與 QSoundEffect 解碼錯誤會記錄到 `missing`；快速重複的音效（lock／move／rotate／softdrop／land／harddrop、ui.hover／click）各預載 3 個實例，輪流挑閒置的播放，避免重新觸發時切掉上一聲（樣本由 Qt 的 sample cache 共用，不會多佔 PCM 記憶體）。
- **MenuScreen.qml 綁定迴圈（binding loop）**：ColumnLayout 的 `y` 依賴自身的 `implicitHeight`。改由外層 `colBox` Item 負責定位，版面本身固定在 y 0。
- **測試**：新增 `bc_audio_tests`，檢查四件事：每個 sfx／ui 檔都是 PCM 16-bit 48 kHz 的 WAV（逐 chunk 解析標頭）、每個檔案都能讓 QSoundEffect 到達 Ready 狀態、程式碼用到的 id 都存在於 manifest、lock 變體存在。

## 11. 多語系（i18n，internationalization）與圖示優先操作（2026-12-02）
- **語言選擇**：`Lang` 依 `QLocale::system().uiLanguages()` 對應（zh-Hant／TW／HK／MO → zh_TW；zh-Hans／CN／SG → zh_CN；th、vi、ja、ko、ru；其他 → en）。設定頁可選「跟隨系統（預設）」或以各語言原文名稱顯示的 8 種語言，存於 QSettings `ui/language`，切換時重新安裝 QTranslator 並呼叫 `QQmlEngine::retranslate()`，不需重啟。`--lang=xx` 只供截圖／測試強制語言、不寫入設定。
- **C++ 快取文字**：GameSession（結果標題／說明、提示、結算、等待文字、模式名稱）、NetClient（狀態、錢包說明）、NestClient（票證／結算狀態）改存「產生函式」，在 qApp 收到 `QEvent::LanguageChange` 時重算並發出通知訊號。
- **字型**：內建 Noto Sans TC 只用於 zh_TW；其他語言改用平台 UI 字型（Windows：Segoe UI／Leelawadee UI／Malgun Gothic／Yu Gothic／Microsoft YaHei），以取得正確字形與泰文聲調、越南文疊加變音符號、西里爾字母支援，不額外打包數十 MB 字型。
- **數字格式**：結果頁、選單個人最佳、商店餘額改用 `Qt.locale()`／`QLocale` 格式；計時器維持 m:ss。
- **圖示**：新增 `Icon.qml`（以 SVG 的 alpha 當遮罩上色，MultiEffect mask）與 `IconButton.qml`（tooltip＋長按提示＋Accessible.name 皆為翻譯文字）。圖示檔由 Codex 繪製於 `assets/icons/`；`Icons` 單例依 $BLOCKCLASH_ASSETS、執行檔旁 assets、原始碼樹順序尋找，缺檔時顯示文字後備並只記錄一次。暫停／繼續／離開、再玩一次／回選單、返回、商店／設定／教學、觸控鍵、模式卡、設定按鍵列表改用圖示；確認對話框保留「圖示＋文字」。
- **商店**：道具效果說明改由 `shop_catalog.rules`（持續、冷卻、對象）數字＋翻譯模板組成；過長說明截為 2 行，「更多…」開啟完整說明面板。
- **測試**：`bc_i18n_tests`：語系對應（含 zh-HK、zh-SG、ja-JP、ko-KR、th、vi、ru、fr-FR、pt-BR、uk-UA → en）、切換語言後已知字串改變、8 個 .ts 無 unfinished／obsolete／空翻譯且佔位符一致、client/qml 與 client/src 中 qsTr()/tr() 以外沒有中日韓／泰／西里爾字面字串（語言名稱白名單）。
- **截圖**：`build-win\capture_i18n.bat [lang…]` 產生 settings／settings_full／shop／menu／game／results／portrait_touch。

## 2026-12-02 商品名稱／說明在地化（Codex msg 054/055/056）
- **協定**：`shop_catalog.items[].localized` 原樣轉送（server 整合測試以 MockNestClient 的 neon 項目比對位元組相同）。`shop_catalog` 專用上限 1 MiB（其他訊息 256 KiB）；gateway 超限回 `catalog_too_large`。商品 name ≤96、description ≤4096 Unicode code point（Code Point，碼位）並拒絕不成對 surrogate（Surrogate，代理字元）；基礎文字超限只丟棄該項。
- **client**：`CatalogText`（純函式：sanitize／canonicalTag／pick）實作後備順序；NetClient 每項提供 `localizedName/localizedDescription`（同時寫入 name/description，原文保留在 legacyName/legacyDescription），語言切換（QEvent::LanguageChange）時立即重算。ShopScreen（卡片、詳情、購買確認）與 ItemHotbar（名稱、tooltip、Accessible）使用在地化名稱。貨幣名稱改依 currency 代碼翻譯。`targetName` 接受 rules 的 `opponent`。商品卡高度 216→248 以容納泰文／俄文。
- **開發旗標**：`--mockshop[=file]` 以 docs/i18n/catalog_localized_draft.json＋bc-rules-1 數字餵入真實 shop_catalog 解析器，僅供截圖，啟用時不連線。
- **測試**：bc_client_tests 新增 catalogTextFallback、shopCatalogSizeCaps、shopCatalogLocalized；tst_server_integration 新增 shopCatalogSizeCap、shopCatalogOverCapRejected 與 helloShopBuyEquip 的 localized 比對。

## 2026-12-02 消除 Qt Quick Layouts 遞迴重排警告（I-30）
- **證據**：以 mingw gdb 在 `QMessageLogger::warning()` 下斷點，從 `QQuickLayout::geometryChange`（frame 2）的 `this` 沿 parentItem 印出類別鏈：選單／單人的 3～5 次全部來自 `ConfirmDialog → GlassPanel → QQuickColumnLayout`（ConfirmDialog.qml:23 `col`，Main.qml 與 GameScreen.qml 各有一個常駐實例）；結算的另外 2 次來自 `ResultsScreen → ColumnLayout → GlassPanel → QQuickColumnLayout`（ResultsScreen.qml:68 `statsCol`）。
- **原因**：Layout 以 `anchors.centerIn` 置中，而父面板高度又綁定 Layout 的 implicitHeight（＋邊距）。rearrange 改 implicitSize → 面板高度變 → centerIn 移動 Layout → geometryChange 觸發再次 rearrange，Qt 6.5 於第三層中止並警告。
- **修正**：改用固定偏移 `x/y = 邊距/2`（面板高＝implicitHeight＋邊距，故與置中位置完全相同），位置不再隨面板尺寸變動，迴圈斷開。
- **驗證**：選單、單人、設定、商店、結算（sprint autopilot）、團隊示範（--demo=5）、zh_TW/ru/th、直式 1080x2340、確認對話框（暫時掛鉤截圖，已移除）警告皆 0；修正前後截圖逐像素比對。

## 2026-12-02 P2P 與驗證器一致、擴充欄位文件、音效階梯與危險循環、線上效果預測（I-10／I-19／I-22／I-26／I-28）
- **I-10（P2P 與重播驗證器一致）**：新增 `bc_p2p_parity_tests`，把 server 的 `MatchSim.cpp`／`GarbageRouter.cpp`／`Common.cpp` 原封不動編進測試，逐幀重播用戶端自己產生的結算紀錄列並比對 stateBytes。第一次執行在第 0 幀就不同：用戶端道具表用了 core 完整 7 項，驗證器（bc-rules-1）只有 id 1..3，而道具表屬於 stateBytes。另外修正：雙人幀改成 MatchSim 的順序（canReceive 先取樣、依索引 step、攻擊立即路由，所以 0 號的垃圾行會在 1 號同幀 step 前送達）；道具使用與效果種子改用對局幀；有票證時兩邊盤面用 core 預設 Settings（驗證器不知道 DAS／ARR，這兩個值也不在簽章紀錄中）；結算紀錄只寫入 core 接受的道具使用（被冷卻拒絕的使用若寫入，驗證器會判 invalid_item_use）。刪除未使用的舊 `GameSession::holeSeed`。速度與安全：每幀多一次 vector<bool>（2 個元素），可忽略。
- **I-26（finalStateHash 向量）**：V1（只測封裝）、V2（固定 120 幀）、V3（完整 CPU 對戰）三組向量寫入 docs/PROTOCOL.md，並由測試固定；hash 由測試內以 QCryptographicHash 獨立重算。
- **I-22（擴充欄位）**：docs/PROTOCOL.md 新增「P2P 直連擴充欄位」，逐欄依程式碼寫明格式（seed 可為字串或非負整數、das／arr 0..60、kx／spk canonical base64url、p2p_auth 為標準 Base64、封裝訊框的 nonce／AAD（Additional Authenticated Data，附加驗證資料）、p2p_hash 的 crc 定義）。`p2pWireExtensionFields` 以手寫對端（不使用 P2PSession）與真實主機完成握手並逐項檢查。
- **I-28（音效）**：連擊依次數播放 `sfx.combo1..8`（上限夾在 8）。`sfx.danger` 是循環音效：AudioManager 依 manifest 的 `loop` 記下循環 id，`setLooping(id, on)` 是冪等的（重複開啟仍只有一個實例），一次性 `play()` 播放循環 id 會被拒絕；重新載入時已開啟的循環會重啟。GameSession `dangerLoop` = 運行中、未暫停、自己的堆疊達到 `PlayerView::kDangerRows`，Main.qml 綁定到 `audio.dangerLoop`。
- **I-19（線上效果預測）**：用戶端本來就有本地預測。作用於自己的 `effect` 會在伺服器公布的幀（step 之前，與 MatchRoom::tickOnce→MatchSim::useItem 相同）套到預測；若已經模擬過該幀，就從 confirmed 回溯重播（與垃圾行共用 `replayPrediction()`）。線上訊息沒有 itemId／magnitude／stack，所以這些值取自 core 表，並要求持續時間（以及商店規則）一致。instant_garbage 需要伺服器的玩家索引才能算洞位種子，因此改為權威渲染。protocol `effect` 新增必填的 `lines`、`rejected`（伺服器原本就會送）。
- **新發現（I-31）**：線上垃圾行對「索引小於攻擊者」的接收者會差 1 幀，見 ISSUES。
- **名詞**：stateBytes（狀態位元組，canonical serialization 標準序列化）、lockstep（鎖步同步）、rollback（回溯重播）、AAD（Additional Authenticated Data，附加驗證資料）。

## 2026-12-02 server：TLS 憑證熱重載（I-11）、tick 延遲（I-9）、水平擴展設計（I-15）
- **TLS 熱重載（hot reload）**：新增 `server/src/TlsReload.*`。
  - 觸發：QFileSystemWatcher 監看憑證／金鑰檔與所在目錄（每次事件後重新加入，支援「寫暫存檔＋rename」的原子替換），debounce `tls-reload-debounce-ms`（預設 1000）；週期內容檢查 `tls-reload-poll-sec`（預設 60，0 關閉）；POSIX 的 SIGHUP；ops 埠 `POST /internal/v1/tls/reload`（與 replay verify 相同的 bearer 權杖，回 200／422 JSON）。SIGHUP 與 ops 為強制重載。
  - 換用前驗證：檔案 ≤1 MiB 可讀、PEM 解析、金鑰演算法與憑證公鑰相同且長度一致、目前時間在有效期間內、未列入黑名單，最後在 127.0.0.1 臨時埠以新憑證做一次真實 TLS 握手，必須出示同一張葉憑證（leaf certificate）——同演算法但不成對的金鑰只有這一步能抓到。啟動時也走同一套驗證（含握手），過期或不成對的設定直接拒絕啟動。
  - 套用：只呼叫 `QSslServer::setSslConfiguration`，它在接受新連線時才讀取，已建立的連線保留原工作階段。
  - 失敗：保留舊憑證，記錄 `tls_reload_failed {reason, error, kept}`，`blockclash_tls_reload_failures_total` +1；相同的錯誤內容不會被週期檢查或檔案事件重複計數（強制觸發一定重試）。成功記錄 `tls_reload_ok {reason, fingerprint, previous, notAfter}`。新增指標 `blockclash_tls_reloads_total`、`blockclash_tls_cert_not_after_seconds`。
  - 理由（速度與安全）：驗證在事件迴圈上非同步進行（握手數毫秒），不阻塞對局；任何一步失敗都不會換掉可用的憑證。
  - 測試 `tst_server_integration::tlsHotReload`（只開監看、不開輪詢）：RSA 憑證＋EC 金鑰、EC 憑證＋另一把 EC 金鑰（握手探測拒絕）、過期憑證三種都被拒且新連線仍拿到舊憑證、失敗計數 3 且重放同一壞內容不再增加；換上新 EC 憑證後由檔案事件自動套用，新連線拿到新憑證，舊連線仍是舊憑證且 ping/pong 正常；ops 端點無權杖 401、有權杖 200。測試憑證放在 `tests/server/data/test_only_{reload,expired}_*.pem`、`test_only_other_ec_key.pem`（說明見同目錄 README.txt）。
- **tick 延遲（I-9）**：
  - 改前（既有程式已有 PreciseTimer、timeBeginPeriod(1)、絕對截止時間與追趕上限）：每場對局一個 4 ms 輪詢計時器，100 場 = 每秒約 25 000 次喚醒。
  - 試過「每場對局單發計時器、重新排到下一個截止時間」：更差（p50 8.5–10 ms、slip 1333–2058），推測是 Windows 上每次重新註冊計時器的成本，已放棄。
  - 採用：同一執行緒所有對局共用一個重複觸發的 1 ms PreciseTimer（`RoomDriver`，MatchRoom.cpp），逐一呼叫各對局的 `onTimer`；各對局仍以自己的 QElapsedTimer 計算 tick k 的截止時間 k/60 秒，共用計時器只影響「多快發現」到期，不影響 tick 數。另在 Windows 以 `SetProcessInformation(ProcessPowerThrottling)` 關閉執行速度節流與「忽略計時器解析度」，並在結束時呼叫 `timeEndPeriod(1)`。
  - 量測（本機 Windows 11，server `--dev --nest-mock`，`blockclash-stress --connections 1000 --queue 200 --duration 40 --ramp 200`，tick 延遲取自 `/metrics` 的 `blockclash_tick_lag_seconds` 直方圖線性內插）：

    | 版本 | 次 | p50 | p95 | p99 | slip | ticks |
    |---|---|---|---|---|---|---|
    | 改前 | 1 | 6.97 ms | 27.33 ms | 61.84 ms | 271 | 94 486 |
    | 改前 | 2 | 5.76 ms | 25.15 ms | 67.26 ms | 241 | 57 223 |
    | 共用計時器 | 1 | 0.61 ms | 4.11 ms | 28.00 ms | 0 | 75 112 |
    | 共用計時器 | 2 | 4.57 ms | 15.71 ms | 35.46 ms | 21 | 93 436 |
    | ＋關閉電源節流 | 1 | 0.61 ms | 5.62 ms | 32.35 ms | 0 | 56 641 |
    | ＋關閉電源節流 | 2 | 0.59 ms | 3.85 ms | 31.90 ms | 52 | 82 774 |
    | ＋關閉電源節流 | 3 | 0.59 ms | 5.28 ms | 33.16 ms | 34 | 55 969 |

    （ticks 總數依各局何時結束而不同，壓測客戶端的輸入使棋盤填滿後結束。）剩下的 p99 約 32 ms 與少量 slip 出現在連線建立高峰，此時事件迴圈忙於 TLS／WebSocket 握手（壓測顯示 connect p50 約 3 秒、部分 hello 約 10 秒，改前就存在，與 I-8 同源），不是計時器造成。
  - 決定性：tick 數只由各對局自己的時鐘決定；新增單元測試 `sharedDriverTickCountExact`（3 場不同相位的對局，ticks＋slip 落在 floor(經過時間×60) 的範圍內、frame 等於 ticks、刪除一場不影響其他場）。
- **水平擴展（I-15）**：只寫設計 `server/docs/SCALING.md`（gateway／worker／matchmaker 角色、佇列持有者三方案比較、matchId → worker 黏著路由、presence 合併、故障處理與 fencing token、協定與 backend 需改之處），第 8 節列出 7 項待決事項。
- **回歸**：`build-claude-server-win`（BC_WERROR=ON）建置無警告，ctest 8/8 通過（含 tst_server_units、tst_server_integration）。


## 2026-12-02 Codex 061–063 小項：P2P DAS／ARR 提示、狀態向量匯出、SCALING 事實修正
- **DAS／ARR（延遲自動移動／自動重複速率，Delayed Auto Shift／Auto Repeat Rate）提示**：v1 驗證器以預設值重播，DAS／ARR 不在簽章紀錄中，所以有票證（道具）的 P2P 固定使用標準值。`P2PScreen.qml` 加提示「P2P 道具對戰使用標準 DAS/ARR…」，`SettingsScreen.qml` 在 DAS／ARR 滑桿下加註；8 個 .ts 都有完整翻譯。設定不被覆寫：`GameSession` 只讀 `KeyInput::das()/arr()`（無 setDas／setArr 呼叫），未另加測試以免動到 GameSession（另一工作進行中）。
- **狀態向量（I-26）**：新增 `tests/client/tst_state_vectors.cpp`（`bc_state_vectors_tests`），以 server `MatchSim`（重播驗證器）重建 V2（rulesVersion 0、無道具）與 V3（bc-rules-1 道具、CPU 對戰至 5586 幀），斷言 docs/PROTOCOL.md 的雜湊後寫出 `tests/vectors/p2p_final_state_v1.json`。Node `tests/codex/check-state-digest.mjs` 對兩筆皆 PASS（長度 601/605、713/726）。
- **SCALING.md（I-15）**：結算端點更正為 `/internal/v1/matches/settle`、`matches/commit` 標為提案；說明 presence 收集器為 Nest 行程本機，多副本需共享收集器或路由；第 8 節每項加「建議（Codex 062/063）」。
- **回歸**：`client\build_win.bat` BUILD_OK，ctest 10/10 通過。


## 2026-12-02 音訊測試偶發逾時（I-32）與線上垃圾行時序（I-31）
- **I-32 根因（親自重現）**：讀 Qt 6.5.1 原始碼 `qsamplecache_p.cpp`：全域 `QSampleCache` 解構子會鎖 mutex 後 `QThread::wait()` 載入執行緒。行程結束時若仍有樣本在載入，Windows ExitProcess 已終止該執行緒，主執行緒在 `QThreadPrivate::finish → sendPostedEvents` 等一個永遠不會釋放的 mutex。以獨立壓力程式（建立／刪除 QSoundEffect 後立即結束）60 次中重現 1 次，gdb 附加取得此堆疊。測試中對應路徑是 `dangerLoopSingleInstance` 結尾的 `reload()` 後立刻結束。原測試的 QTRY 等待本來就有上限（30 s／10 s），且在測試函式外的掛住不受 `QTEST_FUNCTION_TIMEOUT` 管，所以表現為 ctest 120 s 逾時。
- **修正**：`AudioManager` 的 QSoundEffect 全部移到 `SfxEngine`（專用執行緒 `BlockClash-Sfx`，啟動時 `CoInitializeEx(STA)`，因 Qt 的 QWindowsResampler 要求 STA），UI 執行緒只投遞請求，所以 WASAPI 開裝置（`IMMDevice::Activate`／`IAudioClient::Initialize`）不會卡 UI；解構時 `settle(3000)` 等載入完成再刪除、執行緒 `wait(3000)`，逾時只記錄警告、不阻塞。測試：所有等待有上限並列出 id＋status；新增 `destroyWhileLoadingSettles`（5 輪建構後立即解構）。`qt.multimedia*` 日誌確認工作執行緒上的 QAudioSink 進入 ActiveState。
- **I-31**：協定附加 `garbage.readyFrame`（見 PROTOCOL.md），伺服器 `MatchSim::garbageReadyFrame` 計算並放進 `SimEvent`，`MatchRoom` 廣播；用戶端 `onGarbage` 以 readyFrame 為鍵。新測試：client 2v2 線上預測逐幀等於 MatchSim（兩種索引順序、延遲 0／4 tick、snap 比對），server 驗證 MatchRoom 廣播欄位，protocol 驗證範圍。
- **回歸**：見最終報告（client build_win.bat、server bo.bat／ct.bat）。

## 2026-12-02 server：線上道具預留與 P2P 驗證器租約（worker 端，I-33／I-34）
- 依 Codex 契約 backend/ONLINE_RESERVATIONS_V1.md 與 P2P_VERIFIER_LEASE_V1.md（含 067–075 澄清）實作 worker 端；兩者皆有設定旗標且預設關閉，舊的 consume／settle 與 GET 佇列路徑不變。
- 預留：`ReservationManager`（server/src/Reservations.*）以 fsync 記錄檔驅動 reserving→reserved→commit／release；使用事件先 fsync 再套用；commit 位元組不變重送；重啟一律先 GET 對帳；commit 優先、不與 release 競爭；旗標關閉後仍會完成既有記錄。
- 租約：`P2pVerifier` lease 模式（claim 單飛、requestId 不確定重送、20 s renew、租約遺失不定案、token 綁定 verdict／reject、relinquish 退避、3 MiB claim 上限、關機 relinquish）。
- Mock：MockNestClient 實作兩份契約的狀態機（重放、409、過期、隔離、部署重放例外、disabled 503、busy 503）。
- 測試：新 tst_reservations（11 項）、tst_p2p_verify 新增 6 項租約測試、tst_nest_http 新增路由與 3 MiB 上限；bo.bat BUILD_OK（BC_WERROR），ct.bat 9/9 通過。後端路由未實作，真實整合未驗證（I-33／I-34）。

## 2026-12-02 server：預留／租約對齊 Codex 定版契約與後端原始碼（I-33／I-34，Codex msg 079）
- 依據：backend/ONLINE_RESERVATIONS_V1.md（sha256 c264ddeb…）、P2P_VERIFIER_LEASE_V1.md（735e30ef…），以後端原始碼 backend/src/online/**、p2p/verifier-leases.ts、lease-contracts.ts、http.ts 為準（唯讀）。
- 修正的不一致（mock／worker）：reserve 未知玩家 400→404 `player_not_found`；413 代碼 `payload_too_large`→`request_too_large`；rulesVersion 不支援 400→409 `item_unavailable`；UUID 大小寫不拒絕而正規化為小寫；commit 先檢查終態（settled 重放／衝突、expired、closed）再做語意檢查；`reservations_disabled` 改為確定拒絕（不重試、不 release）；Retry-After 取消 5 s／60 s 上限，不提早重送（reserve 超過啟動預算則開局失敗）；commit 非 `transaction_busy` 的 5xx 視為未知結果先 GET 對帳；租約：僅一個所有權欄位→`claim_required`、終態檢查 workerId、截止時刻 verdict 讓過期勝出、relinquish 重放檢查 worker（先於 reason）、413 對驗證器為永久錯誤。
- 速度與安全取捨：Retry-After 不縮短換來不給後端加壓（安全），代價是延遲由後端決定；reserve 有啟動預算避免玩家無限等待。
- 新測試：tst_reservations（404／409／413、大寫 UUID、檢查順序、disabled、Retry-After 兩條路徑）、tst_p2p_verify `leaseMockBackendAlignment` 與既有租約測試補強；新增 opt-in `tst_nest_live_ab`（未設 BC_AB_NEST_URL 時 QSKIP）。
- 整合：Codex 的 ab-smoke 主機（真 Nest controller／service／guard，記憶體 SQL 模型）尚未就緒，**本次未執行真實對打**；非 PostgreSQL 證據。
- 回歸：bo.bat BUILD_OK（BC_WERROR），ct.bat 10/10 通過。

## 2026-12-02 CI 工作流程修正（I-13）
- **原錯誤**：GitHub 拒絕 .github/workflows/ci.yml：`Invalid workflow file: Unrecognized function: 'hashFiles'. Located at position 1 within expression: hashFiles('backend/package.json') != ''`（backend job 的 job 層 `if:`；hashFiles 只能用在 steps）。所以每次 push 都是 0 個 job、結論 failure。
- **修正**：重寫 ci.yml：windows（win64_mingw＋mingw1120＋OpenSSL v3）、linux（gcc_64＋系統套件）、android（host Qt＋android_arm64_v8a，`apk` 目標，上傳 debug 未簽章 APK）、backend（Node 22.18 依 package.json engines，啟動 runner 內建 PostgreSQL 設 TEST_DATABASE_URL，使 DB 整合測試真的執行；不使用容器）。Qt 模組：qtwebsockets qtmultimedia qtshadertools qtsvg。actions 全部釘 commit SHA，Qt 快取、timeout-minutes、concurrency cancel-in-progress。
- **驗證**：actionlint 1.7.7（含 shellcheck 0.10.0）0 錯誤。尚未在 GitHub 執行（速度與安全取捨：先本機靜態驗證，第一次 push 才是實證）。

## 2026-12-03 CI 全綠與真 PostgreSQL 證據

- GitHub Actions 首次四項全綠（commit 2ad708e）：Windows、Linux、Android、backend。
- 修正鏈：`hashFiles` 在 job 層 `if:` 不合法 → qtsvg 不是 aqt 模組（已含於 base）→ aqt 已無 mingw1120（改 1310）→ Linux 執行檔 `client/BlockClash` 與 QML 模組目錄同名（模組改輸出到 `qml/BlockClash`）→ Qt 6.5 androiddeployqt 自動選 android-36，AGP 7.4 的 aapt2 讀不了（改用只含 android-33 的乾淨 SDK）。
- 後端 PG 套件第一次在真 PostgreSQL 16 執行，抓到 `inconsistent types deduced for parameter $2`（varchar 欄位與 text 字面值共用同一參數），以 `::varchar` 修正。模擬資料庫測不出此類錯誤，真資料庫 CI 是必要的。
- 未登入的 GitHub API 每小時 60 次；失敗細節改由後端 job 輸出公開 annotation 讀取。

## 2026-12-03 P2P 配對向後端登記（I-35）

- **缺口**：`Server::handleP2p` 配對後從不呼叫 `POST /internal/v1/p2p/matches/register`，也沒有雙方工作階段公鑰（session public key），所以 `POST /v1/p2p/tickets`（以 p2pCode 查對局）在正式環境必然 404，道具票證無法使用。
- **協定**：`p2p_offer/p2p_join` 加 `sessionPubKey`（raw32 Ed25519，標準化無填充 base64url（Base64 URL-safe encoding））；`p2p_peer` 加 `matchId/p2pCode/expiresAt`（全有或全無）。
- **伺服器**：join 後建立 pending（pendingId 單調遞增），非同步登記；回呼以 (pendingId, attempt) 比對，配對已取消（任一方斷線 → 另一方收 `p2p_unavailable peer_disconnected`）或已被取代的回應一律丟棄。成功後才送 `p2p_peer`。登記 identity 固定（matchId `p2p-<uuid>`、seed、金鑰），僅確定的 409 `code_conflict` 換碼（≤3 次）；結果不明（逾時／傳輸失敗／429／5xx）依 Codex 要求以位元組相同的內容重送（後端對相同正規化內容冪等，不會產生第二筆登記），退避 250／500 ms 且不早於 Retry-After，共 3 次；之後才回 `retryable`。
- **代碼設計（速度與安全取捨）**：後端 `p2p_matches.p2p_code UNIQUE` 且不回收，6 字元房間代碼重複使用會永久衝突，因此登記代碼另以 `QRandomGenerator::system()` 產生 16 字元（約 80 bits），衝突機率可忽略，且房間代碼可照常重用。
- **設定**：`p2p-register` 預設開；`=false`（舊的無票證信令）只允許搭配 `--nest-mock`，有真後端時登記失敗一律回報錯誤、不降級。
- **用戶端**：P2PScreen 送 `p2p.sessionPublicKey`；NetClient 保存 `p2pMatchId/p2pCode`；`NestClient::requestTicket("")` 預設使用 `net.p2pCode`，無登記代碼時不發請求。
- **測試**：見 ISSUES I-35 證據。tst_p2p_live_e2e 改以 `bcs::HttpNestClient::p2pRegister`（伺服器正式路由）登記；完整 WebSocket 路徑僅以 MockNestClient 驗證（不在該測試啟動 edge 伺服器，避免額外依賴）。

## 2026-12-03 配對後道具配置與票證申請（I-35 用戶端 UI）
- **流程**：新類別 `P2PTicketFlow`（client/src）。收到帶 `matchId/p2pCode/expiresAt` 的 `p2p_peer` 後不立即連線：先 `P2PSession::prepareSignal`（綁定種子與對手 ID）＋ `setRequireTickets(true)`，進入「選擇道具」（20 秒，且不超過 `expiresAt − 30 秒`；預設為上次配置 `QSettings p2p/lastLoadout`，依庫存截斷；只列 bc-rules-1 道具 id 1..3）。確認或時間到 → `NestClient::requestTicket`（空配置仍送 `items: []`）→ `setOwnTicket` 成功後才 `startFromSignalStr`。未登記（舊伺服器）的 `p2p_peer` 仍由 GameSession 直接開始（舊行為）。
- **強制雙方票證**：`requireTickets` 時任一方握手訊息無票證 → 失敗並提示更新 App，不降級為無道具對局。
- **時序（速度與安全取捨）**：主機取得票證後才監聽；客端取得票證後連線，被拒（ConnectionRefused／逾時）時在 60 秒視窗內每 0.5 秒重試，避免兩人選擇時間不同導致失敗，而不必增加額外的信令往返。
- **票證失敗分類**（`NestClient::classifyTicketFailure`）：無 HTTP 回應／5xx／429／`transaction_busy` → `retryable_network`，「重試」以**相同 requestId 與內容**重送（後端回傳已存的回應，不重複扣道具）；`not_owned` → `insufficient_items`（可改配置，改後用新 requestId）；`match_closed`／`match_not_found` → `expired`；`session_key_mismatch`、`ticket_exists`／`idempotency_conflict`、`unsupported_item`、簽章無效、其他 4xx 各有明確訊息。
- **信令錯誤**：`session_key_required`、`bad_session_key` → 「請更新 App」；`p2p_unavailable` 依 `retryable`／`rejected`／`peer_disconnected` 各自訊息。
- **UI**：P2PScreen 頂端面板，圖示優先（item_* 圖示、timer 倒數、move_left/move_right 增減、confirm／cancel 清空／retry／exit 放棄）；8 語系翻譯完成。截圖 hook：`--p2pflow=choose|failed|retry`。
- **測試**：bc_client_tests `p2pTicketFlowPure`、`p2pTicketFlowMockNest`（本機 HTTP 模擬 Nest：不足→改配置、503→同 requestId 重試→票證→監聽、空配置、到期自動送出、即將逾時、信令錯誤、舊伺服器）、`p2pRequireTicketsRejectsTicketlessPeer`、`p2pJoinerRetriesUntilHostListens`；build_win.bat 11/11 BUILD_OK。
- **Codex 審查修正（同日）**：(1) 結果不明（可重試）時鎖定配置，「重試」只送同一份 body＋requestId，直到確定結果或新配對；(2) `NestClient` 加票證請求世代（generation）防護：回應需與送出時的世代、body、`sessionPubKey`、`net.p2pCode` 全部相同才處理，`cancelTicket()`（取消／新 `p2p_peer`）會中止進行中的請求並清除 busy；(3) 回歸測試：進行中請求遇到取消或新配對後，延遲回應不影響新流程（不進入 Failed、不取得錯誤票證）。不另加逾時（沿用 `setTransferTimeout(10000)`）。

## 2026-12-03 手機單人模式放大主遊戲區（mobile solo layout）
- 範圍：僅 Android/iOS（`win.mobile`）且無對手（`oppCount === 0`）的單人畫面；桌面與對戰版面不變。
- 直式：頂列 52→44、外距 12→6、觸控區高度上限 22%/200 → 18%/170。390×844 下格子約 25.6 → 27.9 px（+9%）。資訊條維持 2.4 格（試過 2.0 格，統計卡「等級」被裁切，已退回）。
- 橫式：觸控鍵改為左右兩組 2×2（`TouchControls.split`；左手：暫存／軟降／左移／右移，右手：逆轉／順轉／180°／硬降），遊戲區取得整個高度。844×390 下格子約 11 → 16 px（+45%）；側欄 4.6 → 3.8 格。
- 驗證：Windows 建置＋ctest 11/11；`--mobile` 為截圖用的桌面模擬參數，前後對照截圖存於 `C:\Users\user\dev\test_assets\mobile_solo\`。實機（觸控手感、瀏海安全區）尚未驗證。
