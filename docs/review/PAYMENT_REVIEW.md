# 交易／支付穩定性審查（Payment and Transaction Stability Review）

- 日期：2026-12-02
- 審查者：Claude（獨立唯讀審查，未修改 `backend/` 任何檔案）
- 範圍：`backend/src/economy.service.ts`、`database.ts`、`auth.service.ts`、`http.ts`、`security.ts`、`p2p/p2p.service.ts`、`admin/admin.service.ts`、`migrations/001–003`、README / P2P_API / ADMIN_API / VERIFICATION
- 限制：未安裝或啟動 PostgreSQL 與 Docker；以下結論來自原始碼與結構描述（schema）閱讀，**並非執行期證據**。每一項都需在資料庫建立後以第 4 節的測試證實。

## 1. 總結

整體設計穩健：所有餘額＋庫存＋訂單變更都在單一交易（transaction）內，以帳號列鎖（row lock, `SELECT ... FOR UPDATE`）序列化；金錢使用整數 `bigint`；`coins/gems` 與 `inventory.qty` 有資料庫 CHECK 約束（CHECK constraint）防止負值；冪等鍵（idempotency key）有主鍵／唯一約束；交易內沒有外部網路呼叫。**未發現 P0（直接造成金錢遺失或複製）的缺陷。**

主要風險集中在：(a) 庫存（inventory）沒有帳本，無法對帳；(b) 帳本（ledger）不是資料庫層的只可附加（append-only）；(c) P2P 過期清掃（expiry sweep）可能被單一失敗的對局卡死而讓保留（reservation）永不釋放；(d) 沒有對死結／鎖逾時的重試與分類；(e) 未來真實付款（In-App Purchase, IAP）完全沒有接縫。

| 嚴重度 | 數量 |
|---|---|
| P0 金錢遺失／複製 | 0 |
| P1 | 4 |
| P2 | 10 |

## 2. 已驗證為正確的設計（依原始碼）

| 項目 | 證據 |
|---|---|
| 購買在一個交易內：鎖帳號 → 冪等檢查 → 目錄 `FOR SHARE` → 條件扣款 → 庫存 → 帳本 → 訂單 | `economy.service.ts:79-110` |
| 條件式扣款 `WHERE coins>=$2`，加上 `CHECK (coins BETWEEN 0 AND 1000000000)` 雙重防負 | `economy.service.ts:100`、`001_economy.sql:9-10` |
| 購買冪等：`PRIMARY KEY(player_id,purchase_id)`；相同鍵不同 sku/qty 回 409 | `001_economy.sql:51`、`economy.service.ts:83-87` |
| 價格快照：`unit_price, currency, catalog_version` 寫入 `purchases` | `economy.service.ts:106-107` |
| 管理端改價與購買互斥：購買 `FOR SHARE`、改價 `FOR UPDATE` + 樂觀版本（optimistic version） | `economy.service.ts:88`、`admin.service.ts:51-61` |
| 溢位界限：價格 ≤ 1e7、數量 ≤ 99 → 成本 ≤ 9.9e8 < 2^53 | `001_economy.sql:30,46` |
| 獎勵重複入帳防線：`ledger UNIQUE(player_id,currency,reason,reference)`，加上 `match_settlements` 主鍵、共用 advisory lock `match:<id>` | `001_economy.sql:62`、`economy.service.ts:151`、`p2p.service.ts:52,240` |
| 多帳號鎖順序一致（依 playerId 排序）避免死結（deadlock） | `economy.service.ts:149`、`p2p.service.ts:63-67` |
| 錯誤回應已去除 SQL／堆疊（stack trace） | `http.ts:9-28` |
| 交易有 `lock_timeout 5s`、`statement_timeout 10s` | `database.ts:32-33` |

## 3. 發現（依嚴重度排序）

### P1-1 庫存（inventory）變動沒有帳本，無法對帳或追查道具重複
- 位置：`economy.service.ts:102`（購買入庫）、`:137`（消耗）、`p2p.service.ts:133`（保留扣除）、`:291`（退還）、`auth.service.ts:206`（贈送 neon）。
- 情境：`ledger` 只記貨幣。若因程式錯誤、手動 SQL、或未來新路徑讓 `inventory.qty` 多出一個，無任何紀錄可發現；`item_consumptions` 與 `p2p_reservations` 只是部分證據，購買與 `purchases.qty` 可推算，但沒有一個不變量（invariant）`sum(inventory_ledger.delta) = inventory.qty` 可驗證。
- 建議：新增 `inventory_ledger(player_id, sku, delta, qty_after, reason, reference, UNIQUE(player_id,sku,reason,reference))`，所有庫存變動同交易寫入；加入定期對帳工作（reconciliation job）。

### P1-2 帳本（ledger）不是資料庫層 append-only
- 位置：`001_economy.sql:54-63`；對照 `003_admin.sql` 對 `admin_audit` 已有觸發器（trigger）。
- 情境：任何有寫權限的程式或操作者可 `UPDATE/DELETE ledger`，破壞「帳本總和 = 餘額」的稽核依據；`accounts.coins` 也可在不寫帳本下被直接更新。
- 建議：比照 `admin_audit` 加 `BEFORE UPDATE OR DELETE / TRUNCATE` 觸發器；執行期角色（runtime role）只授 `INSERT, SELECT`；可選：在 `accounts` 加觸發器，要求餘額變動必須伴隨同交易的帳本列（或改為由帳本推導餘額）。

### P1-3 P2P 過期清掃可被單一「毒」對局卡死（head-of-line blocking），保留道具永不退還
- 位置：`p2p.service.ts:315-316`（`ORDER BY expires_at LIMIT 50` 的迴圈，任何 `expireOne` 例外即中止整批）、`:297-307`。
- 情境：最舊的對局 `expireOne` 失敗（例如退還觸發 `inventory.qty` 上限 CHECK、帳號被移除導致 `player_not_found`、鎖逾時），每 5 秒重試都在同一筆失敗，其後所有到期對局都不會被清掃；玩家的保留道具一直被扣住。只有玩家主動查詢該對局時才會走 `expireOne`。另外 `sweeping` 旗標是單一程序（process）內的，多實例不衝突（靠 `lockMatch`），這部分沒問題。
- 建議：逐筆 `try/catch`，失敗記錄 `matchId` 與 SQLSTATE 後繼續；加入失敗次數欄位與告警（alert）；用 `FOR UPDATE SKIP LOCKED` 取批次。

### P1-4 沒有死結／鎖逾時／序列化失敗的分類與重試
- 位置：`database.ts:28-41`（無重試）、`http.ts` Errors 把所有非 `ApiError` 轉成 500 `internal_error`，日誌只記 path 不記 SQLSTATE。
- 情境：熱門帳號在購買、P2P 註冊（鎖兩個帳號）、結算同時進行時，`55P03 lock_not_available`（lock_timeout）或 `40P01 deadlock_detected` 會變成 500。用戶端無法分辨「可安全重試」與「真的失敗」；由於有冪等鍵，重試本身安全，但需要明確語意。
- 建議：`transaction()` 對 `40001/40P01/55P03` 做有限次數（例如 3 次、指數退避 exponential backoff）重試；仍失敗則回 503 `retryable`＋`Retry-After`；日誌記錄 SQLSTATE（不記訊息內容）。

### P2-1 交易外的「預先過期」與交易內狀態判斷之間的時間差
- 位置：`p2p.service.ts:108-109`、`:151`、`:174`、`:223`（先 `expireOne` 再開新交易）。
- 情境：正確性靠第二個交易內的 `this.active(match)` 保證（已有），但 `verified()` 若在 `expires_at`（固定註冊後 1800 秒，`002_p2p.sql`）之後才到，會被判過期並全額退還，**雙方都拿不到獎勵**。重放驗證器（replay worker）延遲直接變成玩家損失。
- 建議：`pending_verification` 狀態應有獨立、較長的驗證期限（verification deadline），不要與對局期限共用；文件化驗證器 SLA。

### P2-2 結算單一玩家達上限會讓整場結算永久失敗
- 位置：`economy.service.ts:170-171`、`p2p.service.ts:250-251`。
- 情境：任一玩家 `coins` 接近 1e9，整個交易 rollback，其他玩家也拿不到獎勵，重試永遠 409。
- 建議：上限時對該玩家記 0（或截斷）並在回應／帳本註記，而非讓整場失敗。

### P2-3 `purchases` 缺少資料庫層約束
- 位置：`001_economy.sql:43-52`。
- 情境：`unit_price` 無 `> 0` CHECK、`currency` 無 `IN ('coins','gems')` CHECK、沒有 `total` 欄位；未來改程式可寫入不一致資料。`purchases` 與 `ledger` 也沒有外鍵（foreign key）關聯。
- 建議：加 CHECK；加 `total bigint GENERATED ALWAYS AS (unit_price*qty) STORED`；對帳查詢 `purchases.total = -ledger.delta (reason='purchase', reference=purchase_id)`。

### P2-4 冪等衝突比對不含價格／版本，重放回傳舊快照
- 位置：`economy.service.ts:85-86`。
- 情境：文件已說明重放回傳歷史 profile 快照（可接受）。但相同 `purchaseId` 在改價後重送，回傳的是舊價格成交結果，這是正確冪等行為；需在用戶端說明「重放成功 ≠ 以目前價格購買」。另 `purchaseId` 失敗不占用：餘額不足失敗後補款，同鍵重試會成功——需確認這是期望行為。
- 建議：文件化；回應加入 `replayed: true` 欄位便於用戶端判讀。

### P2-5 下架 SKU 會凍結玩家既有道具
- 位置：`economy.service.ts:137`、`p2p.service.ts:133`（皆要求 `c.active=true`）。
- 情境：管理端把 `active=false` 後，已購買的消耗品無法使用也無退款流程。屬於商業政策，但在真實付款後會構成客訴／退款責任。
- 建議：`active` 只限制「販售」，使用另以 `usable` 旗標控制；或下架時提供補償流程。

### P2-6 沒有寶石（gems）入帳路徑與真實付款接縫（IAP seam）
- 位置：README「Gems have no client-facing credit endpoint」、無收據相關表。
- 情境：未來 App Store / Google Play 需要：收據驗證（receipt verification）、伺服器端交付冪等（以 `transactionId`/`purchaseToken` 為唯一鍵）、退款／撤銷（refund / revocation）webhook、已花費寶石的負餘額處理。目前 `CHECK (gems >= 0)` 會讓「撤銷已花掉的寶石」無法表達。
- 建議（設計草案）：
  - `iap_receipts(store, store_transaction_id PRIMARY KEY 組合, player_id, product_id, raw_payload_hash, status ∈ {pending, verified, fulfilled, refunded, revoked}, verified_at, ...)`。
  - 流程：交易外呼叫商店 API 驗證 → 交易內 `INSERT ... ON CONFLICT DO NOTHING` + 入帳 + 帳本（reason=`iap_grant`, reference=`store:txid`）。**外部呼叫絕不放進資料庫交易**。
  - Webhook：驗簽、以事件 ID 去重表 `iap_events(event_id PK)`、撤銷時寫 `iap_revoke` 帳本；餘額不足時記錄 `debt`（另一欄位或 `account_debts` 表）而非違反 CHECK。
  - 對帳：每日比對商店報表與 `iap_receipts`。

### P2-7 速率限制（rate limit）只有每程序、每 IP，無每帳號購買限制
- 位置：`security.ts:46,65,70`。
- 情境：多實例下限制被放大；同一 IP NAT 後多人共用；沒有每帳號每分鐘購買上限，被盜 token 可短時間耗盡餘額。
- 建議：入口（ingress）共享限制；加每帳號購買／消耗限制。

### P2-8 結算與註冊之間的身分防偽依賴內部呼叫者
- 位置：`economy.service.ts:147-179`（README 已承認）。
- 情境：持有 `INTERNAL_API_KEY` 即可對任意 matchId 給任意玩家獎勵（每場 25/10 coins，可無限 matchId）。在 coins 只能買外觀時影響有限；一旦 coins 與真錢掛鉤即成 P0。
- 建議：結算前要求已註冊的權威對局（authoritative match registration）並檢查成員；每帳號每日獎勵上限。

### P2-9 交易內使用連線池預設 READ COMMITTED，正確性完全依賴「所有庫存路徑都先鎖帳號」這個慣例
- 位置：`database.ts:31`；`purchase` 的 `reserved` 加總（`economy.service.ts:94`）只有在 `issueTicket` 也鎖同帳號（`p2p.service.ts:114`）時才正確。
- 情境：目前所有路徑都遵守（已核對 purchase/consume/equip/issueTicket/finalizeReservations/settle）。日後新增一條忘記 `lockPlayer` 的路徑就會出現遺失更新（lost update）或超過容量。
- 建議：把「鎖帳號」封裝成 `withAccountLocks(ids, fn)` 唯一入口；或在測試中加入靜態檢查。

### P2-10 `settleMatch` 的 `localeCompare` 排序與鎖順序
- 位置：`economy.service.ts:149`、`p2p.service.ts:64`。
- 情境：兩處都用 `localeCompare`，對小寫 UUID 結果一致；但 `localeCompare` 依地區設定（locale），若程序 locale 改變或 UUID 大小寫不一致，鎖順序可能不同而死結。
- 建議：改用純位元組比較 `a < b ? -1 : 1`，並在 `uuid()` 統一小寫。

## 4. 測試計畫（Test Plan，待資料庫建立後由 Codex 實作）

全部使用 `TEST_DATABASE_URL` 隔離 schema；併發測試以 `Promise.all` 搭配 N 個獨立連線，並在每個測試結束跑「對帳斷言」（第 4.7 節）。

### 4.1 併發購買競態（Concurrent Purchase Races）
1. 同帳號、同 `purchaseId`、50 個並行請求 → 恰一次扣款、一筆 ledger、一筆 purchases；其餘回傳位元組相同的 response。
2. 同帳號、50 個不同 `purchaseId`、餘額只夠 k 個 → 恰 k 成功，其餘 `insufficient_funds`，最終 `coins >= 0`。
3. 同 `purchaseId` 不同 sku/qty 並行 → 一個成功，其餘 `idempotency_conflict`。
4. 非堆疊（non-stackable）主題並行不同 `purchaseId` → 恰一筆成功，其餘 `already_owned`。
5. 購買與管理端改價並行 → 成交 `unit_price` 必為交易看到的那一版，且 `catalog_version` 對應。
6. 購買與 `issueTicket`（同 SKU）並行 → `owned + reserved` 不超過 1,000,000。

### 4.2 步驟間崩潰（Crash Between Steps，故障注入 fault injection）
- 以可注入的 `SqlConnection` 包裝器，在第 n 個查詢後丟出例外或 `pg_terminate_backend` 自身連線，n 涵蓋 purchase 的每一步（扣款後、入庫後、帳本後、寫訂單前）、consume、issueTicket（扣庫存後、寫 ticket 前、寫 reservation 前）、verified（部分退還後）。
- 斷言：每個 n 都完全回滾（帳號、庫存、帳本、訂單不變），之後同鍵重試成功且只生效一次。
- 在 `COMMIT` 成功後、HTTP 回應前中斷 → 重試得到相同 response。

### 4.3 重複 webhook／結算重放（Duplicate Webhook / Settlement Replay）
1. `settleMatch` 同結果並行 20 次 → 一次入帳；不同結果 → 409。
2. `settleMatch` 與 P2P `register` 同 matchId 並行 → 只有一方成功。
3. `verified()` 同 verdict 重放、與 `/matches/settle` 同 matchId 並行 → 獎勵只入帳一次（ledger 唯一鍵）。
4. （未來 IAP）同 `store_transaction_id` 的通知 10 次並行、以及「交付 → 退款 → 退款重放」順序。

### 4.4 保留過期與提交競態（Reservation Expiry vs Commit Race）
1. 把 `expires_at` 設為 now+δ，同時觸發 `verified()` 與 `sweepExpired()` → 恰一個終態（settled 或 expired），庫存 = 初始 − 已消耗（settled）或 = 初始（expired），不會兩者皆發生。
2. `reject()` 與 `verified()` 並行 → 恰一個終態。
3. 只有一方取得 ticket 後到 `start_deadline` → 過期並全額退還。
4. 毒對局：讓最舊對局退還時違反 CHECK → 驗證其他對局仍被清掃（目前預期失敗，對應 P1-3）。
5. 驗證器延遲超過 `expires_at` → 記錄結果（目前預期雙方無獎勵，對應 P2-1）。

### 4.5 消耗（Item Consume）
- 同 `useId` 並行 → 只扣一次；不同 context 重用 → 409；庫存為 1 時兩個不同 `useId` 並行 → 一成功一 `not_owned`。

### 4.6 死結與鎖逾時
- 玩家 A、B 交錯：A 購買 + B 購買 + A/B P2P 註冊 + 結算(A,B) 高併發 1,000 次 → 無 `40P01`；人為持鎖 6 秒 → 觀察 `55P03` 的 HTTP 回應（目前 500，對應 P1-4）。

### 4.7 帳本對帳（Ledger Reconciliation Check）
每個測試後與每日排程執行：
```sql
-- 貨幣：帳本總和必須等於餘額
SELECT a.id, c.currency, CASE c.currency WHEN 'coins' THEN a.coins ELSE a.gems END AS balance,
       COALESCE(SUM(l.delta),0) AS ledger_sum
FROM accounts a CROSS JOIN (VALUES ('coins'),('gems')) c(currency)
LEFT JOIN ledger l ON l.player_id=a.id AND l.currency=c.currency
GROUP BY 1,2,3 HAVING CASE c.currency WHEN 'coins' THEN a.coins ELSE a.gems END <> COALESCE(SUM(l.delta),0);
-- 訂單必須對應帳本扣款
SELECT p.* FROM purchases p LEFT JOIN ledger l ON l.player_id=p.player_id AND l.reason='purchase'
  AND l.reference=p.purchase_id AND l.currency=p.currency
WHERE l.id IS NULL OR l.delta <> -(p.unit_price*p.qty);
-- 每筆帳本的 balance_after 必須連續（依 id 排序的累計和）
-- 庫存（在 P1-1 修正前的近似）：purchases.qty 總和 + 贈送 − item_consumptions 筆數 − 已終結 reservation.consumed − 未終結 reservation.uses = inventory.qty
```
任何一列輸出即測試失敗。

## 5. 建議修正順序
1. P1-3（清掃不中斷）與 P1-4（重試＋SQLSTATE 日誌）——改動小、影響玩家道具可用性。
2. P1-2（ledger append-only 觸發器與權限）。
3. P1-1（inventory_ledger）＋ 4.7 對帳工作。
4. 真實付款前：P2-6 IAP 設計、P2-8 權威結算、P2-7 每帳號限制。
