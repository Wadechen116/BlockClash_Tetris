# 水平擴展設計（I-15，僅設計，尚未實作）

狀態：草案 2026-12-02。本文件不改任何程式；第 8 節列出需要使用者／Codex 決定的項目。

## 1. 現況與限制
- 一個 `blockclash-server` 行程（process）同時是邊緣閘道（gateway，WebSocket 連線、驗證、限流）與權威對局工作者（worker，60 tick/s 模擬）。單一執行緒事件迴圈（event loop）。
- 配對佇列（matchmaking queue，`Matchmaker`）、隊伍（party）、P2P 房間碼、`accountId → matchId` 對照都只存在記憶體，因此兩個實例互相看不到對方的佇列與對局；斷線重連（`resume`）必須回到同一個行程。
- 已經是「每實例獨立」的部分：在線狀態（presence）以 `serverId` 為單位回報（`Presence.*`，後端以租約（lease）合併）；結算走冪等（idempotent）的 `matches/commit`，並有本機持久化發件匣（outbox，`spool/`）。
- 單機量測（I-8、I-9）：1000 連線＋100 場對局可運作，tick 延遲 p50 約 0.6 ms；瓶頸先出現在連線建立速率，不是模擬。

## 2. 目標
1. 任意數量的 gateway 與 worker 實例；新增或移除實例不需停機。
2. 同一佇列（模式＋隊伍人數＋段位帶）的玩家不論連到哪個 gateway 都能被配在一起。
3. 斷線重連在 15 秒寬限期內回到原對局所在的 worker。
4. 一個實例當機只影響該實例上的對局；其他對局與佇列不受影響。
5. 不改變決定性（determinism）：一場對局永遠只在一個 worker 上模擬。

## 3. 建議架構
```
client ──TLS/WS──> L4 負載平衡器（load balancer）──> gateway × N
                                                     │  內部 RPC（remote procedure call）
                                                     ├──> matchmaker（單一主動實例＋待命）
                                                     └──> worker × M（對局模擬）
gateway / worker / matchmaker ──HTTP──> backend（NestJS，PostgreSQL 為唯一事實來源）
```
- **gateway**：保持客戶端 WebSocket、hello 驗證、限流、商店／profile 代理、party。無對局狀態，可任意擴縮。
- **worker**：只跑 `MatchRoom`；接受 gateway 轉送的 input／item_use，回送 snap 等訊息給 gateway。對局數上限由設定決定（例：每實例 200 場）。
- **matchmaker**：持有全域佇列，決定配對結果與分派到哪個 worker。

### 3.1 為什麼合併部署仍可行
第一階段可以讓同一個執行檔以角色旗標（`--role gateway|worker|matchmaker|all`）啟動，`all` 即現在的單行程模式，開發與小型部署不變。

## 4. 配對佇列由誰持有（需決定，見 8.1）
| 方案 | 優點 | 缺點 |
|---|---|---|
| A. 專用 matchmaker 服務（建議） | 與現有 `Matchmaker` 程式碼相同語意；延遲低（記憶體內）；可用租約做主備切換（leader election） | 新增一種服務；需要主備機制 |
| B. 由 backend（NestJS）持有，存在 PostgreSQL 或 Redis | 部署元件最少；事實來源單一 | 每 200 ms 掃描佇列的負載落在 backend；配對演算法要用 TypeScript 重寫並與 C++ 版對齊 |
| C. 依佇列鍵分片（sharding，例如 `mode/teamSize` 雜湊到某個 gateway） | 無新服務 | 熱門模式集中在一台；分片重新平衡複雜 |

建議 A：matchmaker 為單一主動實例（active），以 backend 上的租約（例如 PostgreSQL advisory lock 或 `leases` 表，TTL 10 秒）選主。佇列狀態可在切換時遺失——玩家收到 `queue_cancelled {reason:"requeue"}`，客戶端自動重新排隊；不需要持久化佇列。

## 5. 路由與重連（黏著路由，sticky routing）
- **matchId → worker 對照**：matchmaker 建立對局時在 backend 的 `matches/reserve` 一併寫入 `workerId` 與 worker 的內部位址。gateway 以 `matchId` 查詢（本機快取＋backend 為準）。
- **重連**：客戶端可能連到不同的 gateway。gateway 在 `resume {matchId}` 時查對照、驗證該帳號屬於此對局，再把連線「掛」到該 worker 的對局通道。客戶端協定不變。
- **玩家 → gateway 對照**：worker 送出訊息時需知道玩家目前在哪個 gateway。由 gateway 在掛上對局時向 worker 註冊（`attach {matchId, accountId, gatewayId}`）；worker 只把訊息送往最新的註冊（與現在「新連線取代舊連線」語意相同）。
- **同帳號多連線**：現在同一行程內「新 hello 取代舊連線」。跨 gateway 時需要全域的帳號 → gateway 租約（存 backend 或 matchmaker），新 hello 取得租約並通知舊 gateway 關閉舊連線。
- **負載平衡器**：只需 L4（TCP）且不需黏著；黏著由 matchId 對照完成，不依賴來源 IP（行動網路換 IP 時仍能重連）。

## 6. 在線狀態（presence）與指標
- presence 已以 `serverId` 回報；多 gateway 時每個 gateway 自己回報其連線，backend 以租約合併，不需改動。worker 不回報玩家（避免重複計算），只回報對局數。
- 需注意：同帳號短時間出現在兩個 gateway（重連途中），backend 合併時以「最新 sequence 的 gateway」為準或去重計數——需在 backend 定義（8.4）。
- `/metrics` 每實例各自暴露；新增 `blockclash_role`、`blockclash_worker_capacity` 量表（gauge）供 matchmaker 分派。

## 7. 故障處理
| 故障 | 影響 | 處理 |
|---|---|---|
| gateway 當機 | 其上的連線中斷 | 客戶端重連到其他 gateway；對局在 worker 上繼續，15 秒寬限期內 `resume` 可回到對局；佇列中的玩家由 matchmaker 偵測 gateway 心跳逾時後移除 |
| worker 當機 | 其上的對局中止 | matchmaker 偵測心跳逾時；backend 依 `matches/reserve` 的逾時執行 `release`（退還道具，不結算）；gateway 對玩家送 `match_end {aborted:true}`。已在發件匣中的結算由該 worker 重啟後補送；若主機永久損毀，backend 以 reserve 逾時釋放 |
| matchmaker 當機 | 新配對暫停 | 待命實例取得租約後接手；排隊中的玩家被要求重新排隊；已開始的對局不受影響 |
| backend 不可用 | 無法新開對局與結算 | 與現在相同：開局失敗回錯誤；結算留在發件匣重試 |
| 網路分割（partition） | 兩個 matchmaker 都以為自己是主 | 租約帶遞增的 fencing token；worker 只接受目前 token 的建房請求 |

決定性不受影響：一場對局只在一個 worker 上跑，不做跨機遷移（live migration）。worker 優雅關機（`beginShutdown`）時停止接新對局、跑完現有對局，與現在相同。

## 8. 需要使用者／Codex 決定的事項
1. **佇列持有者**：A 專用 matchmaker（建議）／B backend／C 分片。
2. **內部 RPC 形式**：gateway↔worker 用 WebSocket＋現有 JSON（最少新程式碼）或 gRPC／protobuf（效率高、多一個相依套件）。訊息量估計：每場 1v1 每秒約 20 個 snap × 2 玩家。
3. **matchId → worker 對照存放處**：backend `matches/reserve` 增加 `workerId`（需改 backend 合約，屬 Codex 範圍）或由 matchmaker 自己保存（matchmaker 切換時遺失）。
4. **presence 去重**：同帳號短暫出現在兩個 gateway 時 backend 如何計數。
5. **帳號 → gateway 租約**：放在 backend（多一次往返）或 matchmaker（較快、切換時需重建）。
6. **部署形態**：是否先做「`--role all` 單行程＋多實例只擴 worker」的過渡版本。
7. **容量目標**：每個 worker 的對局上限與目標總同時在線數，決定何時需要這套設計（目前單機 100 場對局 tick 延遲仍在 1 ms 內）。

## 9. 協定與 backend 需要的變更（摘要）
- 客戶端協定：不需改變（`resume` 語意不變）。可選：`welcome` 增加 `gatewayId` 供除錯。
- backend：`matches/reserve` 接受並保存 `workerId`／`workerAddr`；新增 `GET /internal/v1/matches/{id}/route`；租約端點（matchmaker 選主、帳號 → gateway）；reserve 逾時自動 `release`（若尚未實作）。
- server：拆出 `Gateway`、`Worker`、`MatchmakerService` 三個類別（依狀態擁有權切分：連線狀態／對局狀態／佇列狀態），以介面互相呼叫，`--role all` 時以行程內直接呼叫實作，分散部署時以 RPC 實作。
