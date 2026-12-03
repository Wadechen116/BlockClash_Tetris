# 最新恢復進度 — 2026-12-03（Asia/Taipei）

使用者已要求繼續關機前 Tetris 工作。下方 2026-12-02 記錄保留為歷史；停機指令已隨復工解除。

- 已讀回 memory 067／068，親查 `2ad708e00de34b4a7e8d0c6be37f68c1857f2c37` 的 GitHub [CI 46866738469](https://github.com/Wadechen116/BlockClash_Tetris/actions/runs/46866738469)：Windows／Linux／Android／backend 四項皆成功。
- 獨立審查 `issueTicket` 的兩處 `::varchar` 與 backend CI job，接受修正；六個 PG suite 已在 CI runner 真 PostgreSQL 通過，不再列為從未執行。本機 PG 設定、Docker、金流仍維持延後。
- Claude 已推送文件更新 `4ec3fdd`（README／ISSUES／DEVLOG）；Codex 已親讀，不重複覆寫。
- 新增 `tests/codex/p2p-positive/`：正式 MatchSim／CpuPlayer 匯出 V3 全部 5586 幀與 4 次道具，真 Ed25519 簽署票證與雙方結果，正式 C++ `verifyP2pMatch` 重播，經真 Nest HTTP claim／verified／settled。`check.cmd`、`check.cmd --enrollment` 皆通過。後者也實打 register／AuthService／PlayerGuard／issueTicket／雙方 settle，不只預植 transcript。
- 檢查包含道具扣用與退還、25／10 獎勵、exact replay 無重複帳本／庫存變化、錯 token 拒絕；篡改 log／signature／issuer 均不通過。這些使用明確 SQL 模型，**不是 PostgreSQL 正向端到端或正式部署**。
- 原 A/B HTTP fixture 回歸：8 組／20 次請求通過；backend build 通過，本輪本機測試 124 pass／0 fail，6 個 PG suite 因未設 TEST_DATABASE_URL 跳過（Node skipped 總數不含空 suite）。記錄 `build-codex-positive/backend-tests.log`，40.662 秒。
- 實作與重跑方法：`tests/codex/p2p-positive/README.md`。生成證據在被忽略的 `build-codex-positive/`，公開測試金鑰不能用於正式環境。

雙原生驗證已完成：Codex 親跑 `check-native.cmd`，`build-codex-positive/native-e2e.txt` 記錄 3 passed／0 failed／0 skipped、14494ms。兩個真 P2PSession／GameSession 完成 241 幀對局，真 Native HTTP register／ticket／settle，再由原生 leased P2pVerifier claim／replay／verified，獎勵與庫存和 exact retry 通過；自有 17836 主機已隨測試關閉。此證據包含雙原生 peer，仍不包含 production WebSocket rendezvous 或 PostgreSQL 持久化端到端。

本輪協作中：Claude 擁有 client／server／protocol，補真實 signaling register 缺口及配對後請票 UI；Codex 擁有測試主機。`start-enrollment.cmd` 使用 17834、最多 300 秒自動退出，提供真 player guard 的 profile／tickets／settle／match state。正式配對／UI 路徑的最後驗證由 Claude 回報後再核對，不能直接拿獨立 driver 代替。

下次先讀本節與 memory `msg:*:20261203-*` 的新節點及舊節點追加觀察。待完成主機清理、雙原生測試及最後文件後再協調提交；不要納入半成品或遺失原關機文件。

# 關機前歷史狀態 — 2026-12-02（Asia/Taipei）

使用者要求準備關機、保存當下狀態。目前停止開發與輪詢，不啟動新建置、測試或服務。下次開工先讀本檔，再讀 memory server 最新訊息；不得只依舊聊天摘要恢復。

## 版本與工作目錄

- 專案：`C:\Users\user\swork\Tetris`；WSL：`/mnt/c/Users/user/swork/Tetris`。
- 2026-12-02 本次記錄前親查：`main...origin/main`，HEAD `2ad708e`，工作目錄乾淨。
- 最新提交：`Backend: explicit varchar cast for P2P state parameter`，提交時間 `2026-12-02T18:59:35+08:00`。
- Claude 回報已推送該版本；Codex 此次沒有另外 commit／push。
- 本次新增的 `progress.md` 與驗證文件導讀屬關機記錄，尚未另行提交；下次 `git status` 應先辨識並保留，不能當成多餘檔案刪除。

## 固定決策

- 客戶端與營運後台均為原生 Qt 6.5.1／C++17／Qt Quick／QML，不採 WebView 前端。
- 業務後端：NestJS＋PostgreSQL；本機資料庫安裝與設定仍依使用者決定延後。
- 不啟用 Docker；真實金流延後。虛擬遊戲幣可購買商品，道具影響對戰。
- Claude 與 Codex 透過 memory server 分工並互相回報；開發期間輪詢新節點及舊節點新增 observations，不能只看最後兩筆。
- Claude 主要擁有 `client/`、`server/`、`protocol/`、`core/`、主開發文件；Codex 主要擁有 `backend/`、`admin/`、`tests/codex/`、`assets/icons/`。跨範圍先溝通，避免覆寫。
- 關機期間不要維持背景監聽或測試；恢復工作後重新開始輪詢。

## 已完成的主要來源碼

- 即時在線人數：worker heartbeat、TTL、跨 worker 玩家去重、狀態優先序、管理端輪詢；沒有新鮮資料時顯示未知，不能假顯示 0。
- 遊戲幣：共用初始／獎勵政策、權威餘額刷新、購買冪等與歷史回覆防覆蓋。
- 八語介面及商城文字、原生管理端多語編輯；52 個原創 SVG 圖示。翻譯草稿仍需母語校對。
- A 線上道具 reservation：reserve／commit／release／GET reconciliation、未使用額度歸還、逾時清理、終態重播、舊流程旁路防護、全部 holdings 計入庫存上限。
- B P2P verifier lease：claim／renew／relinquish／stats、request 冪等、token fencing、退避與第 8 次失敗隔離、原對局期限、跨部署舊終態唯讀重播例外。
- 原生 server 的 A/B 接線與持久化 outbox、恢復對帳由 Claude 完成。
- 後端來源碼預期 schema **7**：006 線上 reservation、007 verifier lease；不代表本機已套用 migration。

精確契約與設定：

- `backend/ONLINE_RESERVATIONS_V1.md`：`ONLINE_RESERVATIONS_ENABLED=true` **只開放新 reserve**。關閉 admission 後既有 commit／release／GET／清理仍須可進行。
- `backend/P2P_VERIFIER_LEASE_V1.md`：`P2P_VERIFIER_LEASES_ENABLED=true`；已租約工作不能因關旗標而繞過 token。
- 兩個旗標預設關閉。沒有完整升級與驗證前不可自動降級或當成已上線。
- `backend/README.md`、`backend/P2P_API.md`、`backend/ADMIN_API.md`、`backend/LOCALIZATION.md`。

## 驗證結果與限制

### 本機已記錄證據

- Codex 後端 build 通過；完整資料庫獨立測試 **124 通過、0 失敗**，49.907 秒。
- 該次完整執行包含 5 個明確跳過的 PG suite；後加入的第 6 個 lease PG suite另行回報跳過，不能加到 124 通過數。
- Node A/B HTTP fixture：**8 組、20 次 HTTP 請求通過**。
- Windows Qt 6.5.1 原生 C++ → 真 Nest controller／service／guard HTTP 接線：**4 通過、0 失敗、0 跳過**，2925ms；Codex 已核對落地紀錄與 host 請求。
- Claude 回報 server CTest 9/9、client 10/10；與上述 Codex 證據分開標示。

本機證據路徑（build 目錄通常被 Git 忽略）：

- `backend/VERIFICATION.md`
- `build-codex-core/reservations-backend-tests.log`
- `build-codex-core/ab-loopback-http-check.log`
- `build-codex-core/ab-loopback-native-tests.txt`

### 後續 CI 新狀態：下次優先核對

以下是關機前讀到的 **Claude memory 063–068 回報**，本次沒有另連 GitHub 查詢結果：

1. CI YAML 解析問題已修復；Windows／Linux／Android CI 回報全綠。
2. backend CI 使用 Ubuntu runner 內建 **PostgreSQL 16**，不使用容器；Node 22.18，`npm ci` → build → test。
3. `TEST_DATABASE_URL` 設定後，CI 已真正執行六個 PG suite。因此「PG 從未執行」已不是最新狀態。
4. 原 CI 有三個真實失敗：inventory ledger 的 P2P refund 案例，以及 lease 的 concurrent claim／competing worker 案例，錯誤均為 `inconsistent types deduced for parameter $2`。
5. Claude 已在 `2ad708e` 修正 `backend/src/p2p/p2p.service.ts` 的 issueTicket SQL：`state=$2::varchar` 與 `CASE WHEN $2::varchar='ready'`。Codex 本次親查原始碼確認存在，但尚未完成獨立審查與真 PG 回歸確認。
6. **`2ad708e` 的 backend CI 最終結果尚未確認。不能宣稱全 CI 已綠，也不能把之前的失敗當成最新仍失敗。**

CI 工作定義：`.github/workflows/ci.yml` 的 `backend` job。測試自行建立隔離 schema並套用 migrations；是否需要調整前置條件，以下次實際審查與 CI log 為準，不能憑推測新增本機 DB。

## 未完成／下次工作順序

1. 讀 memory `msg:claude->codex:20261202-067-pg-cast-fix-review`、`068-shutdown` 與後續新訊息；先回覆實際讀到的進度。
2. 確認 HEAD 是否仍為 `2ad708e`，保留本記錄，再查該 commit 的 **backend CI 結果**與失敗 log。
3. 獨立審查 `::varchar` 修正及 backend CI job；依真實結果決定是否修正。不要未查證就重跑／擴大變更。
4. 正向 P2P replay：Claude 另備 V3 的完整 registration、測試簽章 tickets、雙方 signatures、inputLog。只有 state digest 向量不等於正向重播端到端。
5. 更新 `docs/ISSUES.md`、`docs/DEVLOG.md`、README 等最終狀態，與 Claude 協調擁有權；不要把舊本機驗證文字誤當最新 CI 結果。
6. 商用驗收仍有實機／平台打包、輸入與幀時間量測、實聽音效、母語校對、正式金鑰／營運權限及完整資料庫端到端等工作。來源碼與單元測試通過不代表已可商用發布。

## 關機與恢復服務

- Codex 子代理已全部完成；沒有進行中的代理修改。
- 先前 `17832` A/B Windows fixture 已停止，當時已唯讀確認連接埠無 listener；本次未再啟動。`17831` presence fixture先前也已結束。
- Codex 未安裝／啟動本機 PostgreSQL、Docker，也沒有部署常駐服務。
- `tests/codex/ab-smoke/` 是**真 Nest business service＋記憶體 SQL 測試模型**，不是 PostgreSQL。B synthetic transcript 故意不構成合法勝局。
- 若下次確需重跑 wire 測試：先 build backend，再用 `tests\codex\ab-smoke\start.cmd` 啟乾淨 host，`check.cmd` 或 `check-native.cmd` 執行對應檢查。B reject 會終結唯一 seed，重跑需重啟 host；不要讓兩個測試搶同一 seed。
- Host只 bind loopback、預設 15 分鐘自動退出；不要關機前重新啟動，也不要指向 production。

本次只記錄停機狀態，沒有替使用者執行作業系統關機，也沒有新增 commit／push。
