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
| I-9 | server：Windows 計時器下 tick 延遲 p50≈5 ms、p95≈16 ms，1000 連線＋100 場對局時有 139 次追趕跳過（tick slip）；Linux（timerfd）未量測 | server | 開放 |
| I-10 | 垃圾行目標、holeSeed、道具效果種子公式已移入 core `blockclash/MatchRules.h`（伺服器與重播驗證已改用）；用戶端 P2P 須改用同一函式，否則合法對局也會雜湊不符 | client | 開放（server/core 部分已完成） |
| I-11 | server：TLS 憑證不支援熱重載，更新憑證需重啟（會優雅關機） | server | 開放 |
| I-12 | deploy：依使用者決定不使用 Docker，Dockerfile 已刪除；systemd unit 未在 Linux 主機驗證 | deploy | 開放 |
| I-13 | CI：.github/workflows/ci.yml 從未在 GitHub 執行（僅本機 YAML 解析驗證）；iOS 簽章／TestFlight 需 Apple Developer 帳號；Android 上架需簽章金鑰 | deploy | 開放 |
| I-14 | server：賽季（season）換季、段位重置與排行榜由後端負責，邊緣只取當季評分；後端尚無 /ratings/query | backend | 開放 |
| I-15 | server：單一行程、單執行緒事件迴圈（所有對局＋連線）；水平擴展（多實例共用配對佇列、跨實例重連）尚未設計 | server | 開放 |
| I-16 | 根 CMakeLists 全域 BC_WERROR 選項 | root | 已解決（2026-12-02） |
| I-17 | client：票證改為 bc-ticket-v1（P2P_CRYPTO.md 測試向量逐位元組通過）；預設不信任任何發行金鑰（BC_TICKET_KEYRING 為空 → P2P 道具停用），正式 kid/公鑰待後端發布；SKU→itemId 依 rulesVersion "bc-rules-1" 內建表（與 backend item-rules.ts 一致）並與目錄 rules 交叉比對 | client/protocol | 開放（等待正式金鑰） |
| I-18 | client：PROTOCOL.md 新欄位已對齊（ping 15 秒、match_found mode/tickRate/frame/rulesVersion/items/resume、snap px/py/pr/connected/shield/previewHidden/holdLocked/boardShake、item_rejected、session_replaced、resumed 等下一個 snap、p2p_peer peerId/peerName）；未驗證：未對真實伺服器端到端測試；server/src/Server.cpp 轉送 shop_catalog 時只帶 items，未帶 rules（伺服器擁有者處理） | client/server | 部分解決 |
| I-19 | client：線上模式對自己的非視覺道具效果改用伺服器權威渲染（無本地預測） | client | 開放 |
| I-20 | client：手動 IP 的 P2P（無票證）不綁定身分，可被中間人攻擊；僅限無道具對局 | client | 開放 |
| I-21 | client：libsodium 僅在 MinGW 驗證；Android 震動權限、macOS/iOS/Android 建置皆未測 | client | 開放 |
| I-22 | client：P2P 擴充欄位（kx、spk、ticket、das、arr）與 p2p_auth 需由協定負責人補進 PROTOCOL.md | protocol | 開放 |
| I-23 | client：產品名衝突。顯示名稱用單一常數 Theme.appName＝"BlockClash"；"Tetris" 為註冊商標，需決策 | client | 開放 |
| I-24 | client：多語系（i18n，internationalization）已完成 8 種語言（zh_TW 原文、zh_CN、en、th、vi、ja、ko、ru），.ts 0 筆 unfinished，由 `bc_i18n_tests` 把關；仍未驗證：實機（Android／iOS）系統語系切換、阿拉伯文等由右至左（RTL，right-to-left）語言不支援、商店商品名稱／說明的後端在地化（catalog localization）契約待定、鍵帽名稱（Space／Shift）維持英文。1080x2340 截圖改用 QT_SCALE_FACTOR＋無邊框視窗＋裝置像素擷取（非實機）；輸入→音效延遲與實體顯示延遲仍未量測 | client | 部分完成 |
| I-25 | client：先前回報的 .ogg CRC 錯誤於 2026-12-02 重新檢查 assets/audio 全部 .ogg 頁面 CRC 皆通過，無法重現，未知是哪個檔案（可能是寫入中被讀取） | audio | 待確認 |

| I-26 | client：P2P finalStateHash＝SHA256("Tetris/P2P/state/v1"\0 ‖ u32le 長度 ‖ 主機 stateBytes ‖ u32le 長度 ‖ 客端 stateBytes)，待 Codex／重播驗證器確認；輸入紀錄列與 result 簽章依 P2P_API.md，未與後端實際上傳測試 | client/backend | 開放 |
| I-27 | client：觸控硬降防誤觸、觸控版面調整、Sprint／Ultra 只在桌面驗證（含模擬直式解析度）；未在實機手機測試 | client | 開放 |
| I-28 | client 音效：sfx／ui 的 .ogg 在 Qt 6 QSoundEffect 無法解碼（全部無聲），已改用 PCM WAV（2026-12-02，bc_audio_tests 守護）。未驗證：實機上實際聽到聲音、Android／iOS 的 QSoundEffect 後端、低延遲數值；`sfx.combo` 只播 combo1（音高階梯變體未接線，需改 GameSession）；`sfx.danger` 的 loop 旗標 AudioManager 未處理 | client/audio | 部分解決 |
| I-29 | 商品在地化（items[].localized，Codex msg 054/055）：client／gateway 已實作並測試；後端尚未輸出 `localized`（Codex 負責）；docs/i18n/catalog_localized_draft.json 的 th/vi/ru/ja/ko 譯文待母語者審核；未對真實後端端對端測試；item 截圖僅以 `--mockshop`（開發旗標）預覽 | client/backend | 開放 |
| I-30 | client「Qt Quick Layouts: Detected recursive rearrange」警告（選單 3 次、單人 5 次、結算 7 次）：gdb 斷點於 QMessageLogger::warning 證實來源為 ConfirmDialog.qml 的 ColumnLayout `col` 與 ResultsScreen.qml 的 `statsCol`——兩者以 anchors.centerIn 置中於「高度＝自身 implicitHeight＋邊距」的 GlassPanel；rearrange→setImplicitSize→面板變高→centerIn 重新定位→geometryChange→再 rearrange。改為固定 x/y 偏移（數學上與置中相同），所有畫面（含 ru/th、直式、對話框）警告 0 次，截圖前後一致（2026-12-02） | client/qml | 已解決 |
