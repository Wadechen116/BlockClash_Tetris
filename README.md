# BlockClash（Tetris 專案）

原創的落塊消行對戰遊戲。用戶端是 Qt 6.5.1 原生 Qt Quick／QML 應用程式，不使用瀏覽器或 WebView。支援：

- 單人、對電腦（CPU）、線上 1v1、2v2～5v5 團隊戰
- 點對點（Peer-to-Peer, P2P）直連 1v1
- 遊戲幣商城與會影響戰鬥的道具
- 8 種介面語言

產品顯示名稱集中在 `client/qml/Theme.qml` 的 `appName`，由專案擁有者決定。

> 本專案由 Claude（Anthropic）與 Codex（OpenAI）兩個 AI 代理分工協作開發，雙方透過共享的 memory server 互相回報與審查。完整過程見 [docs/DEVLOG.md](docs/DEVLOG.md)。

---

## 功能

| 類別 | 內容 |
|---|---|
| 遊戲模式 | 自由單人、Sprint 40 行競速、Ultra 2 分鐘計分、挑戰關卡、對 CPU（4 種難度）、線上排位／休閒、組隊 2v2～5v5、P2P 直連 1v1 |
| 規則 | 7-bag 隨機器、超級旋轉系統（Super Rotation System, SRS）踢牆、T-Spin、背靠背（Back-to-Back, B2B）、連擊、垃圾行與抵銷、暫存（Hold）、5 格預覽 |
| 戰鬥道具 | 7 種效果：加速、減速、遮蔽預覽、護盾、瞬間垃圾行、鎖暫存、震盤。資料驅動（ItemRules），由伺服器或 P2P 雙方以決定性核心驗證 |
| 商城與遊戲幣 | 冪等購買（purchaseId）、背包、裝備主題／外觀；餘額只以後端權威資料為準 |
| 多語系 | 繁中、簡中、英、泰、越、日、韓、俄。預設跟隨系統語系，也可在設定中即時切換；商品名稱與說明也依語系顯示 |
| 介面 | 操作以圖示為主（52 個原創 SVG），每個圖示都有翻譯後的提示文字與無障礙名稱；觸控版面、防誤觸硬降、霓虹玻璃風格、粉塵消行粒子 |
| 音訊 | 原創背景音樂（ACE-Step 1.5 生成，MIT）與合成音效，落地「碰」聲有隨機變體 |
| 後台 | 原生 Qt 管理工具：即時線上人數（大廳／排隊／對戰中）、商品與 8 語翻譯維護、訂單查詢 |

## 架構

```
 Qt Quick 用戶端 (client/)          原生 Qt 管理工具 (admin/)
   │  WebSocket JSON (protocol/)          │ HTTPS + ADMIN_API_KEY
   ▼                                       ▼
 C++ 閘道＋權威對局 worker (server/) ──► NestJS 商業後端 (backend/) ──► PostgreSQL
   │  60 tick/s，執行 core::Game          內部 API + INTERNAL_API_KEY
   └─ P2P 信令 / 重播驗證 ◄────────── P2P 結算驗證佇列
 P2P：用戶端 ⇄ 用戶端（X25519 + ChaCha20-Poly1305，Ed25519 簽章票證）
```

- **決定性核心 `core/`**：純 C++17，不依賴 Qt。同一個 seed 加上同一串輸入，必定得到相同結果。`stateBytes()` 是版本化的狀態序列化，可配合 SHA-256 雜湊比對；伺服器、P2P 與重播驗證共用 `MatchRules.h` 的垃圾行與種子公式。
- **伺服器 `server/`**（Qt Core／Network／WebSockets）：
  - 帳號、配對（Glicko-2）、組隊、權威對局、斷線重連、優雅關機
  - 結果寄件匣（outbox），先 fsync 再送
  - 線上人數回報（presence heartbeat）、P2P 驗證 worker
  - `/healthz`、`/metrics`
- **後端 `backend/`**（NestJS + PostgreSQL，Codex 負責）：
  - 錢包與帳本、冪等購買、道具消耗、對局結算
  - P2P 票證簽發與驗證佇列、商品多語系、管理 API
  - 詳見 [backend/README.md](backend/README.md)
- **協定**：見 [docs/PROTOCOL.md](docs/PROTOCOL.md)。64-bit 數值以字串傳送；每則訊息上限 256 KiB，只有 `shop_catalog` 例外，上限為 1 MiB。

## 目錄

| 路徑 | 內容 | 擁有者 |
|---|---|---|
| `core/` | 決定性遊戲引擎、CPU AI、道具系統 | Claude |
| `protocol/` | 訊息定義與 JSON 編解碼 | Claude（變更需雙方同意） |
| `client/` | Qt Quick 用戶端、P2P、觸控、i18n、音訊 | Claude |
| `server/` | 閘道與權威對局 worker | Claude（Codex 審查） |
| `backend/` | NestJS 商業後端 | Codex |
| `admin/` | 原生 Qt 管理工具 | Codex |
| `assets/` | 音訊（`audio/`）、圖示（`icons/`，Codex 設計） | — |
| `tests/` | `core` `client` `server` `codex` 各自的測試 | — |
| `deploy/`、`.github/` | 建置腳本、systemd、CI | Claude |
| `docs/` | 計畫、協定、問題清單、開發紀錄 | — |
| `legacy/` | 已封存的 Godot + Node 原型，僅供參考 | — |

## 建置

需求：Qt 6.5.1（Quick、WebSockets、Network、Multimedia、LinguistTools、ShaderTools、Svg）、CMake 3.21 以上、Ninja、C++17 編譯器。libsodium 隨原始碼建置。

**Windows（MinGW）用戶端與測試：**
```bat
client\build_win.bat
```
腳本使用 `C:\Qt\6.5.1\mingw_64`，設定 `-DBC_WERROR=ON`，建置後執行 ctest，成功時印出 `BUILD_OK`。產物在 `build-win\client\BlockClash.exe`。

**伺服器：**
```bat
deploy\build_server_win.bat
```
也可以自行執行 CMake，加上 `-DBC_BUILD_SERVER=ON`。

**後端：**
```sh
cd backend && npm ci && npm run build && npm test
```
後端需要 PostgreSQL。`TEST_DATABASE_URL` 未設定時，資料庫測試套件會明確跳過。設定方式見 `backend/.env.example`，金鑰一律不得提交。

**其他平台：**
- Linux 與 Android 用同一份 CMake 建置。
- macOS／iOS 需要 Mac 主機。
- CI 設定在 `.github/workflows/ci.yml`。

開發細節見 [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md)，部署見 [deploy/README.md](deploy/README.md)。

## 測試

| 套件 | 範圍 |
|---|---|
| `bc_core_tests` | 規則、SRS、道具時序、決定性雜湊 |
| `bc_match_rules_tests` | 共用垃圾行與種子公式 |
| `bc_protocol_tests` | 編解碼、界限，包括 code point 上限、未配對 surrogate、1 MiB catalog |
| `bc_client_tests` | 用戶端連線、P2P、商城、商品在地化 fallback |
| `bc_challenge_tests` | 挑戰關卡 |
| `bc_goals_tests` | Sprint 與 Ultra |
| `bc_i18n_tests` | 8 語對應、翻譯完整度、禁止未翻譯的字面字串 |
| `bc_p2p_parity_tests` | P2P 雙方與伺服器 MatchSim 重播逐幀 stateBytes 一致（含垃圾行與道具） |
| `bc_audio_tests` | 音效 WAV 格式、載入，以及程式引用的音效 id 皆存在 |
| `tests/server/*` | 單元、真 WebSocket 整合、Nest HTTP、P2P 驗證、Glicko-2 |
| `backend/test` | 後端單元與 HTTP 邊界；PostgreSQL 套件需設定資料庫 |

截圖工具：在 `BlockClash.exe` 後面加參數：

- `--grab=<png>`：截圖
- `--size=WxH`：視窗大小
- `--lang=xx`：介面語言
- `--autostart=solo|sprint|ultra|cpu`：直接開始指定模式
- `--demo=N`：示範對局
- `--screen=settings|shop|…`：直接開啟指定畫面
- `--mockshop`：僅供開發預覽，不會連線

## 安全與交易

- **用戶端只送意圖**：伺服器驗證每一個輸入與道具使用；道具消耗以 `useId` 冪等處理，同一次使用絕不重複生效。
- **購買**：
  - `purchaseId` 冪等，資料庫交易內扣款，並保留稽核紀錄
  - 餘額不可為負
  - 用戶端只採用後端權威 profile，不在本機自行加減
- **P2P**：
  - 後端以 Ed25519 簽發道具票證，連線以 X25519 金鑰交換並用 ChaCha20-Poly1305 加密
  - 結算時重播驗證 `finalStateHash`
  - 無法防止機器人輔助操作，這是已知限制
- **正式環境**：只接受 `wss://`，token 僅存雜湊，所有訊息都有速率與大小上限。

## 專案狀態

可以建置、測試全數通過的開發版。**尚未上線**，以下項目還沒有完成，完整清單見 [docs/ISSUES.md](docs/ISSUES.md)：

- 本機 PostgreSQL 部署（後端資料庫測試已在 CI 以真 PostgreSQL 執行通過）
- 真實金流（App Store／Google Play 收據驗證）
- 線上道具保留與 P2P 驗證租約：已實作、預設關閉；待正式環境端對端與正向 P2P 重播驗證
- Linux 上的 tick 延遲、TLS 熱重載（SIGHUP／inotify）實測
- 多實例水平擴展（`server/docs/SCALING.md` 僅設計，待決策）
- 手機實機測試
- macOS／iOS 建置
- macOS／iOS 的 CI（Windows／Linux／Android／後端 CI 已全綠）
- 譯文的母語校對
- 正式的 P2P 票證金鑰

## 文件

- [docs/PLAN.md](docs/PLAN.md)：目標、分工、商用品質標準
- [docs/PROTOCOL.md](docs/PROTOCOL.md)：通訊協定
- [docs/ISSUES.md](docs/ISSUES.md)：未解決項目
- [docs/DEVLOG.md](docs/DEVLOG.md)：開發過程、決策與詞彙表
- [server/docs/NEST_CONTRACT.md](server/docs/NEST_CONTRACT.md)、[server/docs/SCALING.md](server/docs/SCALING.md)：伺服器與後端契約、水平擴展設計
- [core/docs/STATE_BYTES.md](core/docs/STATE_BYTES.md)：狀態序列化格式
- `backend/*.md`：後端 API、P2P、交易復原、在地化、驗證紀錄

## 授權

原創程式碼與素材的授權尚未決定，由專案擁有者決定。第三方元件的授權說明：

- 音訊：[assets/audio/LICENSES.md](assets/audio/LICENSES.md)
- 圖示：`assets/icons/LICENSES.md`
- libsodium：ISC 授權
- Qt：LGPLv3
