# Tetris 專案（暫定品牌 BlockClash，尚未經使用者核准改名）— 計畫與分工

產品名稱 BlockClash：原創落塊消行對戰遊戲（Tetris 為註冊商標，產品內不使用其名稱、美術、音樂）。
技術（使用者 2026-12-02 核准）：客戶端 Qt 6.5.1 + Qt Quick/QML 原生開發（不用瀏覽器/WebView）；商業後端 NestJS + PostgreSQL（帳號、商店、背包、訂單）；C++17 共用遊戲核心＋C++ 權威對局 worker／閘道（Qt Core/Network/WebSockets）。管理工具若需要也用原生 Qt。
舊的 Godot + Node 原型封存於 `legacy/godot-node/`，僅供參考，不再開發。

## 目標
1. 單人（Solo）、vs CPU、vs 其他玩家（線上 1v1）
2. 商店後端（NestJS＋PostgreSQL：錢包、商品目錄、冪等購買、背包、訂單）。道具會影響戰鬥（能力、速度、阻礙）——使用者需求；金流規格延後
3. 團隊對戰 2v2 … 5v5
4. 客戶端：Windows / Linux / macOS / iOS / Android（同一份 QML + C++）
5. 系統配對（Matchmaker）；1v1 另支援點對點（Peer-to-Peer, P2P）直連

## 目錄與擁有者（各自只改自己的目錄）
| 路徑 | 擁有者 | 內容 |
|---|---|---|
| `core/` | Claude | 純 C++17 決定性（deterministic）遊戲引擎、CPU AI；不依賴 Qt |
| `protocol/` + `docs/PROTOCOL.md` | Claude（變更需雙方同意） | 訊息定義、JSON 編解碼（Qt Core） |
| `client/` | Claude | Qt Quick 客戶端、P2P 直連、觸控 |
| `backend/` | Codex | NestJS＋PostgreSQL 商業服務（REST :3000/v1） |
| `server/` | Claude（Codex 獨立審查） | C++ 閘道＋權威對局 worker（WS :7650/ws）、配對、P2P 信令；商業請求轉送 Nest |
| `deploy/`、`.github/` | Claude | 各平台建置、CI、部署手冊 |
| `tests/` | 各自的子目錄 `tests/core` `tests/client` `tests/server` |
| 根 `CMakeLists.txt`、`docs/PLAN.md` | Claude | 新增子專案需通知 |

## 架構重點
- 決定性引擎：同 seed + 同輸入序列 ⇒ 同結果。伺服器與 P2P 都靠它（P2P 用 lockstep 交換輸入）。
- 線上對戰：伺服器權威，伺服器跑 `core::Game`，客戶端送輸入、收快照；客戶端可本地預測。
- 垃圾行：攻擊送往敵隊存活玩家（隊伍模式輪流指定目標）。
- 儲存：PostgreSQL 為唯一事實來源，由 NestJS 擁有；worker 透過驗證過的內部端點回報對局結果（冪等結算）。
- 戰鬥道具：客戶端只送使用意圖（item_use），伺服器驗證持有/冷卻/目標/隊伍並在指定 tick 套用效果；道具消耗於開局保留、結算時確認。

## 里程碑
- M0 合約：PLAN、PROTOCOL、core API 標頭（Claude）← 現在
- M1 並行：core 實作+測試（Claude agent）、client 單人/CPU（Claude agent）、server 帳號/商店/配對（Codex）
- M2 整合：線上 1v1、隊伍 2v2–5v5、P2P 直連 1v1
- M3 打包：Windows/Linux/Android 實機；macOS/iOS 需 Mac 主機

## 商用版品質標準（2026-12-02 使用者要求：以專業商用版程度實現）
每項功能都要符合以下標準，並附測試或量測證據，不接受「先這樣」：

**安全（Security）**
- 只用 `wss://`（TLS）。正式環境拒絕明文連線，開發模式才允許 `ws://`。
- 訪客 token 為 256-bit 隨機值；資料庫只存 SHA-256 雜湊；有效期限與輪替機制。
- 每個連線都限制訊息速率與大小；JSON schema 驗證；錯誤不洩漏內部細節。
- 伺服器權威（authoritative）：用戶端只送輸入，伺服器驗證每個 frame 的輸入合法性，防加速、防竄改分數。
- 商店交易使用資料庫交易（transaction）；`purchaseId` 冪等；稽核紀錄（audit log）；餘額不可為負。
- 真實金流：App Store / Google Play / Steam 收據由伺服器驗證，用戶端不可自行入帳。

**可靠度（Reliability）**
- 斷線重連：對局中 15 秒內重連可恢復；配對中斷線自動移出佇列。
- 優雅關機（graceful shutdown）：停收新對局，等進行中對局結束。
- 資料庫 schema 版本化遷移（migration）；SQLite 開發、PostgreSQL 正式，同一套 QSql 程式碼。
- 結構化日誌（JSON log）、健康檢查 `/healthz`、指標（metrics：線上人數、佇列長度、對局數、tick 延遲）。

**遊戲品質**
- 積分：Glicko-2 評分、段位、賽季；配對依評分＋等待時間逐步放寬範圍；隊伍取平均。
- 1v1 到 5v5 的垃圾行分配策略（目標輪替／鎖定攻擊者）可設定並測試。
- 重播（replay）：存 seed＋輸入序列，可回放；對局結束上傳摘要。
- 用戶端：60 FPS、可自訂按鍵、DAS/ARR 設定、音效與音樂（原創或可授權素材）、震動、色盲友善配色、多語系（繁中／英文起步，Qt `.ts`）、新手教學。
- P2P：lockstep＋狀態雜湊比對；不同步時明確提示；之後加 STUN/TURN NAT 穿透。

**工程**
- 測試：core 單元＋決定性跨平台雜湊、protocol 單元、server 整合測試（真 WebSocket）、壓力測試（1000 連線模擬）、ASan/UBSan。
- CI：Windows mingw、Linux gcc、Android 建置；警告視為錯誤。
- 文件：README、DEVLOG、ISSUES（未解決項目都要列）、部署手冊。
