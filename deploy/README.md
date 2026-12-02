# BlockClash 伺服器部署手冊

本手冊涵蓋 C++ 遊戲伺服器 `blockclash-server`（邊緣閘道器（Edge Gateway）＋權威（Authoritative）對局工作程序）。
帳號、錢包、商店、庫存、訂單由商業後端（Business Backend，`backend/`，NestJS＋PostgreSQL）負責，部署方式見 `backend/README.md`。

## 1. 架構

```
用戶端 ──wss://:7650/ws──► blockclash-server ──HTTPS／HTTP(僅迴路)──► backend (NestJS) ──► PostgreSQL
                              │        ▲ 輪詢 GET /internal/v1/p2p/verifications → POST verified／reject
              /healthz /metrics│
                              ▼
                       監控（Prometheus）
```

- 遊戲埠 `port`（預設 7650）：WebSocket over TLS（傳輸層安全性（Transport Layer Security, TLS））。正式環境只接受 `wss://`；`ws://` 僅在 `--dev` 開發模式。
- 維運埠 `ops-port`（預設 7651，預設只綁 `127.0.0.1`）：`GET /healthz`、`GET /metrics`（Prometheus 文字格式）、`POST /internal/v1/replay/verify`（離線稽核用，需 `INTERNAL_API_KEY`）。**不要對外開放**。
- 對局結算（Settlement，`POST /internal/v1/matches/settle {matchId, results:[{playerId, won}]}`）先寫入持久化寄件匣（Durable Outbox，`spool-dir`：暫存檔＋flush＋fsync＋原子改名），再送後端；後端暫停時以指數退避（Exponential Backoff）重試，重啟後自動補送。磁碟寫入失敗時結果保留在記憶體並持續重試寫入，`/healthz` 回 503 `degraded`，指標 `blockclash_settlements_unspooled` > 0。
- 獎勵（Reward）只由後端決定：`match_end` 只帶 `settlement:"awaiting"`，後端確認後才送 `match_settled {results:[{playerId, coins, mmrDelta}]}`。
- 玩家請求一律以玩家自己的持有者權杖（Bearer Token）轉送，並附 `x-tetris-gateway-key`（＝`INTERNAL_API_KEY`）與 `x-tetris-client-address`（實際連入的對端 IP）；這兩個標頭只由伺服器產生，絕不轉送用戶端提供的值。

## 2. 設定

優先順序：內建預設 < JSON 設定檔（`--config`）< 環境變數（Environment Variable，`BC_<KEY>`）< 命令列（Command Line）。
範例：`deploy/config/blockclash-server.sample.json`。完整選項：`blockclash-server --help`。

| 選項 | 說明 |
|---|---|
| `tls-cert` / `tls-key` | PEM 憑證鏈與私鑰（RSA 或 EC）。非 `--dev` 時必填，否則拒絕啟動 |
| `nest-url` / `BC_NEST_TOKEN` | 後端原點（Origin，例如 `http://127.0.0.1:3000`；結尾 `/v1` 會被去除，不會重複）與後端 `INTERNAL_API_KEY`（≥ 32 字元）。不允許帳密（userinfo）、查詢字串、片段；`http://` 只允許迴路主機（`localhost` 或迴路 IP），其他一律 `https://`；不跟隨重新導向（Redirect）。金鑰**只用環境變數**提供（systemd `EnvironmentFile`，權限 0600） |
| `p2p-verify-poll-ms` / `p2p-issuer-keys` | P2P 驗證佇列輪詢間隔（0 停用）與受信任票證簽發公鑰 `kid=<raw32 base64url>[,…]`。未設公鑰時 P2P 對局維持待驗證直到逾時退還，絕不假造通過 |
| `max-message-bytes`、`rate-msgs-per-sec`、`rate-burst`、`max-violations`、`idle-timeout-sec` | 每連線限制：訊息大小、權杖桶（Token Bucket）速率、違規次數、閒置逾時 |
| `max-connections`、`max-connections-per-ip`、`listen-backlog` | 連線上限與 TCP 接受佇列（Accept Backlog） |
| `garbage-strategy` | 垃圾行分配：`rotate`（目標輪替）、`target-attacker`（鎖定攻擊者）、`random`（種子隨機） |
| `reconnect-grace-ms` | 對局中斷線重連寬限（預設 15000） |
| `shutdown-timeout-sec` | 優雅關機（Graceful Shutdown）等待進行中對局的上限，逾時則中止（aborted，不計分不發獎） |
| `log-level` | `debug`/`info`/`warn`/`error`；日誌為每行一筆 JSON（JSON Lines）輸出到 stderr |
| `dev`、`nest-mock` | 僅開發：允許 `ws://`、使用記憶體內模擬後端（Mock Backend）。`nest-mock` 不可用於正式環境 |

## 3. TLS 憑證

- 建議使用 Let's Encrypt（ACME 協定（Automatic Certificate Management Environment））取得憑證，`tls-cert` 指向 `fullchain.pem`、`tls-key` 指向 `privkey.pem`。
- 伺服器僅允許 TLS 1.2 以上。憑證更新後需重新啟動（`systemctl restart`，會優雅關機）；熱重載（Hot Reload）尚未實作，列於 ISSUES。
- 私鑰檔權限 0600，擁有者為服務帳號 `blockclash`。
- 由反向代理（Reverse Proxy，例如 nginx/HAProxy）終結 TLS 再以 `ws://` 轉入的部署型態目前**不支援**（非 `--dev` 一律要求伺服器自身 TLS）；若需要，代理到伺服器之間也請使用 TLS。
- Linux 上 Qt 使用 OpenSSL 3 後端（`libqopensslbackend.so`）；Windows 測試環境使用 `C:\Qt\Tools\OpenSSL\Win_x64\bin` 的 OpenSSL 1.1 DLL。

## 4. Linux（systemd）

```bash
sudo useradd --system --home /var/lib/blockclash blockclash
sudo install -d -o blockclash /var/lib/blockclash/spool
sudo install -d /etc/blockclash
sudo cp deploy/config/blockclash-server.sample.json /etc/blockclash/server.json
echo 'BC_NEST_TOKEN=<與後端相同的 INTERNAL_API_KEY>' | sudo tee /etc/blockclash/server.env && sudo chmod 600 /etc/blockclash/server.env
sudo cp deploy/systemd/blockclash-server.service /etc/systemd/system/
sudo systemctl daemon-reload && sudo systemctl enable --now blockclash-server
curl -s http://127.0.0.1:7651/healthz
```

`systemctl stop` 送出 SIGTERM：停止配對與新對局、`/healthz` 回 503（負載平衡器（Load Balancer）會摘除）、等進行中對局結束（最多 `shutdown-timeout-sec`），送完結算後結束。再送一次訊號則立即結束。

## 5. 容器（Container）

依使用者要求，本專案**不使用 Docker／Compose**，也不提供容器映像檔；部署採原生服務（第 4 節 systemd）。

## 6. PostgreSQL

遊戲伺服器本身**不連資料庫**。PostgreSQL 由商業後端使用，建立與遷移（Migration）見 `backend/README.md`、`backend/migrations/`。
建議：獨立資料庫帳號、僅允許後端主機連線（`pg_hba.conf`）、啟用 TLS（`sslmode=verify-full`）、每日備份與時間點復原（Point-In-Time Recovery, PITR）。

## 7. Windows 建置與測試

```bat
deploy\build_server_win.bat      :: 設定 + 建置（build-server-win）+ ctest
deploy\run_stress_win.bat 1000 200 :: 啟動開發伺服器並以 1000 連線壓力測試（其中 200 連線實際打 1v1）
```
需要 Qt 6.5.1 MinGW（`C:\Qt\6.5.1\mingw_64`）、MinGW 11.2、CMake、Ninja、OpenSSL（`C:\Qt\Tools\OpenSSL`）。

## 8. 監控指標（Metrics）

`/metrics` 重點：`blockclash_players_online`、`blockclash_connections`、`blockclash_queue_players(_by_queue)`、`blockclash_matches_active`、
`blockclash_tick_seconds`（每 tick 模擬耗時）、`blockclash_tick_lag_seconds`（tick 延遲）、`blockclash_tick_slips_total`（追趕上限造成的跳過）、
`blockclash_rate_limited_total`、`blockclash_upstream_errors_total`、`blockclash_settlements_pending`（應趨近 0）、`blockclash_replay_rejected_total`。
建議告警：`settlements_pending > 0` 持續 5 分鐘、`tick_lag` p99 > 50 ms、`upstream_errors` 增加率。

## 9. 重播驗證（Replay Verification）

- 伺服器權威對局在本機記錄重播（seed＋輸入變化＋道具使用＋投降）；後端結算介面目前不收重播。
- `blockclash-replay-verify <檔案> [--require-claims]`：命令列重新模擬並輸出 JSON 結果（離線稽核用）。
- P2P：工作程序輪詢 `GET /internal/v1/p2p/verifications`，驗證票證與雙方簽章（Ed25519，libsodium）、標準化輸入紀錄雜湊、完整重新模擬、最終狀態摘要（定義見 `server/docs/NEST_CONTRACT.md`）與勝者後，送 `POST /internal/v1/p2p/verified` 或 `/reject`。

## 10. 持續整合（Continuous Integration, CI）

`.github/workflows/ci.yml`（GitHub Actions）：
- `linux`：Ubuntu＋gcc 建置整個專案（client＋server＋core）並跑 ctest，`-DBC_WERROR=ON`。
- `linux-sanitizers`：位址／未定義行為消毒器（AddressSanitizer / UndefinedBehaviorSanitizer, ASan/UBSan）跑 core＋server 測試。
- `windows`：Qt 6.5.1 MinGW 建置、ctest、`windeployqt` 打包成 zip 上傳。
- `macos`：clang 建置、ctest（core/protocol/server 實際執行）、`macdeployqt` 產生 .dmg。
- `ios`：Xcode 產生器（Generator）建置 iOS 模擬器版，不簽章（`CODE_SIGNING_ALLOWED=NO`）。**上架 TestFlight／App Store 需要 Apple Developer 帳號、簽章憑證與佈建描述檔（Provisioning Profile）**，目前未設定。
- `android`：arm64-v8a 未簽章 APK（Java 17、NDK 25.1.8937393）。上架需另建簽章金鑰（Keystore）並以 GitHub Secrets 提供。
- `backend`：若存在 `backend/package.json`，以 Node 22 跑建置與不需資料庫的測試（不使用容器、不啟動 PostgreSQL；資料庫整合測試依使用者決定延後，未設 `TEST_DATABASE_URL` 時明確略過，**不代表資料庫正確性**）。
- 全部工作固定 Qt 6.5.1（使用者核准的基準版本）。
- `-DBC_WERROR=ON`（根 `CMakeLists.txt` 全域選項）讓所有目標把警告視為錯誤。

**此 CI 尚未在 GitHub 上實際執行過**（需使用者推送），首次執行時預期需要修正，見 ISSUES。
