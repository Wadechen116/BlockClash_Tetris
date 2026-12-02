# 未解決項目（ISSUES）

| ID | 項目 | 擁有者 | 狀態 |
|---|---|---|---|
| I-1 | macOS/iOS 需 Mac 主機才能建置與簽章 | deploy | 開放 |
| I-2 | core 尚未在 MSVC/clang 驗證跨平台雜湊 | core | 開放 |
| I-3 | core 規則參數（180 踢牆、重力表、連擊表、分數加成）待使用者確認 | core | 開放 |
| I-4 | 真實金流收據驗證需各商店開發者帳號 | server | 開放 |
| I-5 | P2P 無法防止外掛輔助操作（bot），簽章只保證道具與結果合法 | product | 開放 |
| I-6 | P2P 加密庫選型：libsodium（Ed25519/X25519/ChaCha20-Poly1305），需五平台建置驗證 | client | 開放 |
| I-7 | server：`HttpNestClient` 從未對真實 backend 執行；假設的契約（server/docs/NEST_CONTRACT.md）與 backend/ 現有路由不同（玩家權杖 vs 服務權杖、/v1/catalog、/internal/v1/matches/settle、無 ratings/loadouts 端點），需與後端擁有者定案後改一方並加端到端測試 | server+backend | 開放 |
| I-8 | server：Windows 本機壓測在連線建立速率 >100/s 時出現約 3 秒級 TCP 重試延遲（connect p50 1.4 s；100/s 時 hello p99 122 ms）；Linux 尚未壓測（WSL 無 Qt），需在 Linux 主機量測並調整 | server | 開放 |
| I-9 | server：Windows tick 延遲已改善（2026-12-02）：所有對局共用一個 1 ms PreciseTimer（各對局仍以自身時鐘的絕對截止時間計 tick）＋關閉 Windows 電源節流（power throttling）讓 timeBeginPeriod(1) 生效、結束時 timeEndPeriod。1000 連線＋100 場：改前 p50 5.8–7.0 ms／p95 25–27 ms／p99 62–67 ms、slip 241–271；改後 3 次 p50 0.59–0.61 ms／p95 3.9–5.6 ms／p99 32–33 ms、slip 0–52。剩餘 p99 與少量 slip 發生在連線建立高峰（事件迴圈被握手佔用，與 I-8 同源）；Linux 未量測 | server | 部分解決 |
| I-10 | 垃圾行目標、holeSeed、道具效果種子由 core `blockclash/MatchRules.h` 決定。2026-12-02 用戶端 P2P 完成：移除舊 `GameSession::holeSeed`；雙人幀改為與 server `MatchSim::step` 相同順序（canReceive 先取樣、依索引 step 並立即路由）；道具使用與效果種子用對局幀；有票證時道具表限 id 1..3（原用完整 7 項表，stateBytes 第 0 幀即與驗證器不同）且雙方用預設 Settings（驗證器不知 DAS／ARR）；結算紀錄只列 core 接受的使用。證據：`bc_p2p_parity_tests::lockstepMatchesVerifierReplay`（雙端 GameSession 與編入的 server MatchSim 重播逐幀 stateBytes 相同，5586 幀、28 次垃圾行、4 次道具使用、1 次被拒使用未記錄） | client | 已解決 |
| I-11 | server：TLS 憑證熱重載已實作（2026-12-02，`TlsReload.*`）：檔案監看＋debounce、週期檢查、SIGHUP（POSIX）、ops `POST /internal/v1/tls/reload`；換用前完整驗證（解析、金鑰演算法與長度、有效期間、回環 TLS 握手證明金鑰屬於憑證），只套用到新連線，失敗保留舊憑證並記錄 `tls_reload_failed`＋`blockclash_tls_reload_failures_total`。Windows 整合測試通過；Linux 的 SIGHUP 與 inotify 行為未實機驗證 | server | 待 Linux 驗證 |
| I-12 | deploy：依使用者決定不使用 Docker，Dockerfile 已刪除；systemd unit 未在 Linux 主機驗證 | deploy | 開放 |
| I-13 | CI：.github/workflows/ci.yml 從未在 GitHub 執行（僅本機 YAML 解析驗證）；iOS 簽章／TestFlight 需 Apple Developer 帳號；Android 上架需簽章金鑰 | deploy | 開放 |
| I-14 | server：賽季（season）換季、段位重置與排行榜由後端負責，邊緣只取當季評分；後端尚無 /ratings/query | backend | 開放 |
| I-15 | server：單一行程、單執行緒事件迴圈；水平擴展設計草案見 server/docs/SCALING.md（gateway／worker／matchmaker 分工、matchId 黏著路由、故障處理），第 8 節 7 項決策待使用者／Codex 定案，尚未實作 | server | 設計待決 |
| I-16 | 根 CMakeLists 全域 BC_WERROR 選項 | root | 已解決（2026-12-02） |
| I-17 | client：票證改為 bc-ticket-v1（P2P_CRYPTO.md 測試向量逐位元組通過）；預設不信任任何發行金鑰（BC_TICKET_KEYRING 為空 → P2P 道具停用），正式 kid/公鑰待後端發布；SKU→itemId 依 rulesVersion "bc-rules-1" 內建表（與 backend item-rules.ts 一致）並與目錄 rules 交叉比對 | client/protocol | 開放（等待正式金鑰） |
| I-18 | client：PROTOCOL.md 新欄位已對齊（ping 15 秒、match_found mode/tickRate/frame/rulesVersion/items/resume、snap px/py/pr/connected/shield/previewHidden/holdLocked/boardShake、item_rejected、session_replaced、resumed 等下一個 snap、p2p_peer peerId/peerName）；未驗證：未對真實伺服器端到端測試；server/src/Server.cpp 轉送 shop_catalog 時只帶 items，未帶 rules（伺服器擁有者處理） | client/server | 部分解決 |
| I-19 | 線上模式自己的非視覺道具效果。2026-12-02：用戶端本來就有本地預測（Predict mode），現在 `effect`（to=自己）會在伺服器公布的第 f 幀 step 前以 core `applyEffect` 套到預測（f 已模擬過則從 confirmed 回溯重播），再由 snap 比對校正；itemId／magnitude／stack 取自 core 表（線上訊息沒有這些欄位），持續時間或商店規則不一致、`instant_garbage`（洞位種子需伺服器玩家索引）、超出回溯視窗時改權威渲染；`rejected` 的效果不套用。protocol `effect` 增加必填 `lines`、`rejected`。證據：`bc_client_tests::onlineEffectPrediction`（gravity_up 回溯、gravity_down、hold_lock 未來幀，1500 幀後預測 stateBytes 與參考 core 完全相同、snap 無不符；各回退路徑）。未驗證：對真實伺服器的端到端 | client | 已解決 |
| I-20 | client：手動 IP 的 P2P（無票證）不綁定身分，可被中間人攻擊；僅限無道具對局 | client | 開放 |
| I-21 | client：libsodium 僅在 MinGW 驗證；Android 震動權限、macOS/iOS/Android 建置皆未測 | client | 開放 |
| I-22 | P2P 擴充欄位（seed、das、arr、kx、spk、ticket、p2p_auth、封裝訊框、p2p_input.item、p2p_hash.crc）已依程式碼寫入 docs/PROTOCOL.md「P2P 直連擴充欄位」（2026-12-02）。證據：`bc_client_tests::p2pWireExtensionFields`（手寫對端與真實主機 P2PSession 握手：hello 鍵集合、kx／spk canonical base64url、ticket 原樣、p2p_auth 標準 Base64 簽章驗證、封裝計數器、帶道具的 p2p_input）、`bc_protocol_tests::p2pExtensionFields` | protocol | 已解決 |
| I-23 | client：產品名衝突。顯示名稱用單一常數 Theme.appName＝"BlockClash"；"Tetris" 為註冊商標，需決策 | client | 開放 |
| I-24 | client：多語系（i18n，internationalization）已完成 8 種語言（zh_TW 原文、zh_CN、en、th、vi、ja、ko、ru），.ts 0 筆 unfinished，由 `bc_i18n_tests` 把關；仍未驗證：實機（Android／iOS）系統語系切換、阿拉伯文等由右至左（RTL，right-to-left）語言不支援、商店商品名稱／說明的後端在地化（catalog localization）契約待定、鍵帽名稱（Space／Shift）維持英文。1080x2340 截圖改用 QT_SCALE_FACTOR＋無邊框視窗＋裝置像素擷取（非實機）；輸入→音效延遲與實體顯示延遲仍未量測 | client | 部分完成 |
| I-25 | client：先前回報的 .ogg CRC 錯誤於 2026-12-02 重新檢查 assets/audio 全部 .ogg 頁面 CRC 皆通過，無法重現，未知是哪個檔案（可能是寫入中被讀取） | audio | 待確認 |

| I-26 | P2P finalStateHash＝SHA256("Tetris/P2P/state/v1"\0 ‖ u32le 長度 ‖ 主機 stateBytes ‖ u32le 長度 ‖ 客端 stateBytes)，Codex 已以 Node 向量確認；固定跨語言向量 V1／V2／V3 記於 docs/PROTOCOL.md 並由 `bc_p2p_parity_tests` 守護；用戶端結果與 server 重播驗證器（MatchSim）逐幀一致。剩餘：未與真實後端上傳／結算端到端測試 | client/backend | 已解決（未對真實後端上傳） |
| I-27 | client：觸控硬降防誤觸、觸控版面調整、Sprint／Ultra 只在桌面驗證（含模擬直式解析度）；未在實機手機測試 | client | 開放 |
| I-28 | client 音效：sfx／ui 的 .ogg 在 Qt 6 QSoundEffect 無法解碼，已改用 PCM WAV（bc_audio_tests 守護）。2026-12-02：`sfx.combo` 改依連擊數播 `sfx.combo1..8`（超過 8 夾在 8，`GameSession::comboSoundId`）；`sfx.danger`（manifest loop:true）由 AudioManager `setLooping`／`dangerLoop` 管理單一實例，GameSession `dangerLoop`＝運行中、未暫停且自己堆疊達危險列，Main.qml 綁定；以一次性 play 播放循環 id 會被拒絕。證據：bc_client_tests `comboSoundLadder`、`dangerLoopFollowsStackPauseAndEnd`，bc_audio_tests `comboLadderInManifest`、`dangerLoopSingleInstance`。未驗證：實機上實際聽到聲音、Android／iOS 的 QSoundEffect 後端、低延遲數值、循環接縫是否有爆音 | client/audio | 部分解決（僅剩實機聆聽） |
| I-29 | 商品在地化（items[].localized，Codex msg 054/055）：client／gateway 已實作並測試；後端尚未輸出 `localized`（Codex 負責）；docs/i18n/catalog_localized_draft.json 的 th/vi/ru/ja/ko 譯文待母語者審核；未對真實後端端對端測試；item 截圖僅以 `--mockshop`（開發旗標）預覽 | client/backend | 開放 |
| I-30 | client「Qt Quick Layouts: Detected recursive rearrange」警告（選單 3 次、單人 5 次、結算 7 次）：gdb 斷點於 QMessageLogger::warning 證實來源為 ConfirmDialog.qml 的 ColumnLayout `col` 與 ResultsScreen.qml 的 `statsCol`——兩者以 anchors.centerIn 置中於「高度＝自身 implicitHeight＋邊距」的 GlassPanel；rearrange→setImplicitSize→面板變高→centerIn 重新定位→geometryChange→再 rearrange。改為固定 x/y 偏移（數學上與置中相同），所有畫面（含 ru/th、直式、對話框）警告 0 次，截圖前後一致（2026-12-02） | client/qml | 已解決 |
| I-31 | 線上預測：伺服器 `garbage{frame:f}` 在 MatchSim::step 第 f 幀內產生，索引小於攻擊者的接收者已先 step（其盤面幀為 f+1），但用戶端一律在 f 幀 step 前套用 → 這種情況 readyFrame 差 1，snap 比對會不符而退回權威渲染（安全但失去預測）。修正需協定提供玩家索引（與 I-19 的 instant_garbage 相同），需與 server 擁有者定案 | client+server | 開放 |
| I-32 | client 測試：`bc_audio_tests` 在 2026-12-02 一次完整 ctest 中逾時（120 s 上限，正常約 1.7 s），隨後單獨與完整重跑 4 次皆通過。推測與 QSoundEffect 等待音訊裝置（Windows 音訊端點被其他程序占用）有關，尚未證實；需重現並加入等待上限／診斷輸出 | client/audio | 開放 |
