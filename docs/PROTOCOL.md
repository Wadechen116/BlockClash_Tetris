# 通訊協定 v1（產品名暫定）

傳輸：WebSocket（Qt WebSockets）文字訊息，每則一個 JSON 物件，必有 `"t"`（type）欄位。
預設 `ws://127.0.0.1:7650/ws`。用戶端請求可帶 `"rid"`（request id），回應原樣帶回。
錯誤：`{"t":"error","rid":...,"code":"...","msg":"..."}`。`msg` 為固定說明文字，不含內部細節；對局相關錯誤可另帶 `matchId`、`frame`、`slot`。
64-bit 數值（`seed`）一律以**十進位字串**傳送（JSON 數字無法安全表示 u64）。
心跳：C→S `ping` → S→C `pong`（帶回 `rid`）。用戶端每 **15 秒**送一次；伺服器預設 60 秒無任何訊息即以 `idle_timeout` 斷線。

## 帳號
- C→S `hello {name, token?}` → S→C `welcome {playerId, token, tokenRotated, profile}`（無 token 建立訪客；有 token 時以該 token 取回同一帳號，`name` 忽略；後端不輪替 token，`tokenRotated` 恆為 false）
- `name`：與後端相同規則——NFC 正規化、去除前後空白後 1–24 個 Unicode 字元（code point），不得含控制（Cc）或格式（Cf）字元；不符回 `bad_name`。未給名稱時建立為 `Guest`。`playerId` 為 UUID。
- `profile = {id, name, coins, gems, mmr, inventory:[{sku, qty}], equipped:{theme, skin}}`
- 同帳號第二條連線登入時，舊連線收到 `error {code:"session_replaced"}` 後被關閉。

## 商店
- C→S `shop_list` → `shop_catalog {items:[{sku, name, kind, price, currency, stackable, description, presentation}]}`（`presentation` 見 backend `presentation.ts`；只是資源識別碼）；回應另含 `rules`：後端道具規則文件原樣轉送（`rulesVersion` `coreRulesVersion` `items[{sku,itemId,kind,cooldownFrames,durationFrames,magnitude,target,stack}]` `contentHash` …），用戶端快捷列依此顯示
  kind：`theme` `skin` `effect` `item`（對戰道具，影響戰鬥）
- C→S `buy {sku, qty, purchaseId}` → `purchase_ok {purchaseId, profile}` 或 error（`bad_qty` `unknown_sku` `already_owned` `insufficient_funds` `inventory_limit` `purchase_id_conflict`）
  `purchaseId`（8–128 字元 `[A-Za-z0-9_.:-]`）為冪等鍵：重送同一 id 回同一（歷史）結果，不重複扣款；同 id 不同內容回 `purchase_id_conflict`。
  `purchase_ok.profile` 是該 purchaseId 當時保存的快照（重播時是**歷史**狀態），用戶端只當 ack，不套用為目前錢包。每次成功／重播後伺服器以玩家 token 重新讀取權威 profile，推送 S→C `profile {profile, reason:"purchase", purchaseId}`；用戶端以此**整份取代** profile，不做本機加減。
- 授權 profile 推送：`profile {profile, reason, ...}`，`reason` 為 `purchase`（附 `purchaseId`）或 `match_settled`（附 `matchId`）；無 `reason` 為 `profile`/`equip` 的直接回應。每個連線的背景讀取採 latest-wins（generation）：被較新購買／裝備／讀取取代的較舊回覆會被丟棄，不會以舊快照覆蓋新餘額；讀取失敗時不推送，用戶端保留上一份並可手動 `profile` 重整。
- `shop_catalog.walletPolicy`（可選）：後端遊戲幣政策原樣轉送 `{currency, displayName, initialGrant, matchRewards:{win, other}, realMoneyEnabled, offlineRewards, …}`，僅供顯示；用戶端不以其推算餘額，缺少或無效時視為未知。（用戶端貨幣名稱依 `currency` 代碼翻譯，`displayName` 只為相容保留解析、不覆蓋所選語言。）
- `shop_catalog.items[].localized`（可選，Codex msg 054）：`{"zh-TW"|"zh-CN"|"en"|"th"|"vi"|"ja"|"ko"|"ru": {name, description}}`，gateway 原樣轉送。`items[].name/description` 仍為 zh-TW 預設（legacy）。用戶端逐項選一整筆（name+description 一起）：介面語言精確符合 → 語言／書寫系統對應（zh-Hant/zh-HK/zh-MO→zh-TW、zh-Hans/zh-SG→zh-CN、ja-JP→ja 等；不以另一種中文書寫系統替代）→ en → zh-TW → legacy。空字串 description 是有效內容。驗證：name 為非空字串 ≤96 個 Unicode code point、description 字串 ≤4096 code point（缺少／null＝空），不得含不成對 surrogate，移除控制字元；無效項目整筆丟棄並改用後備，`localized` 缺少或型別錯誤時用 legacy，永不停用商店。基礎 name/description 超過同一上限時只丟棄該商品（記錄警告），不使整份目錄失敗。
- 大小上限（Codex msg 055）：`shop_catalog` 專用上限 1 MiB（gateway 轉送與用戶端接收）；其他訊息維持 256 KiB。gateway 遇超過 1 MiB 的目錄回 `error{code:"catalog_too_large"}` 且不快取；用戶端收到無法解析的超大目錄時結束「載入中」並顯示 `bad_catalog`。
- C→S `equip {slot:"theme"|"skin", sku}` → `profile`（`bad_slot` `not_owned`）
- 真實金流（App Store / Google Play 收據驗證）列 M3，目前僅遊戲幣。

## 配對
- C→S `queue {mode:"ranked"|"casual"|"party", teamSize:1..5}` → `queued {mode, teamSize, waiting}`（隊伍時由隊長送，全體成員都收到）
- C→S `queue_cancel` → `queue_cancelled {reason}`（`cancelled` `member_disconnected` `party_changed` `shutting_down`）
- C→S `party_create` / `party_join {code}` / `party_leave`：組隊（同隊一起排）→ `party {code, leader, members:[{playerId, name, leader}]}`（`members` 為物件陣列；離隊者收到 `party {code:"", members:[]}`）
- 配對分數使用後端 `profile.mmr`。排隊期間（查詢 mmr 尚未回來）送 `queue_cancel` 或隊伍成員異動，該次排隊作廢。
- 開局前伺服器以後端道具規則與每位玩家目前庫存建立道具配置；無法建立時不開局：`error {code:"loadout_unavailable", retryable:true}` 與 `queue_cancelled {reason:"loadout_unavailable"}`，可重新排隊。
- S→C `match_found {matchId, mode, seed:"u64字串", teamSize, tickRate, frame, rulesVersion, items:[{slot, itemId, uses, cooldown}], resume?, you:{playerId, team, slot}, players:[{playerId, name, team, slot}]}`
  （`items` 為本人的道具配置（loadout）：`slot` = 該 SKU 在後端 `rules.items` 的索引（item_haste 0、item_slow 1、item_obscure 2），`itemId` 1–3，`uses` = 開局時持有數量（上限 99）；`rulesVersion` 為核心規則版本 1，`rulesDocVersion` 為後端規則文件版本 `bc-rules-1`，`items[].sku` 為該格 SKU。所有模式皆可用道具；`resume=true` 為斷線重連後重送）

## 對局（伺服器權威）
- 固定 60 tick/s。`frame` 為伺服器 tick 編號。
- C→S `input {matchId, frame, keys}`：keys 為位元遮罩（見 core `InputBits`）
- S→C `snap {matchId, frame, players:[{playerId, board:"base64 200 bytes", piece, px, py, pr, hold, next:[...], score, lines, pendingGarbage, alive, connected, shield, previewHidden, holdLocked, boardShake}]}` 每 3 tick 一次
  （`px py pr`＝目前方塊原點與旋轉；`shield`＝剩餘護盾行數）
- S→C `garbage {matchId, from, to, lines, frame, holeSeed}`（frame＝生效 tick，holeSeed 由伺服器決定，雙方決定性一致）
- C→S `item_use {matchId, frame, slot, target?}`：只送意圖；伺服器先驗證，再向後端扣除一個道具（`/internal/v1/items/consume`，每次使用有唯一 useId），扣除成功後於下一個 tick 生效 → S→C `effect {matchId, frame, kind, from, to, durationFrames, lines, rejected}`；或 error `item_rejected`（`msg`：`cooldown` `no_uses_left` `no_such_slot` `bad_target` `not_alive` `stale_frame` `item_pending`（同一格前次使用仍在處理）`item_unavailable`（後端扣除失敗）`items_disabled` `rate_limited`）。同一次使用絕不重複生效。所有模式（casual／ranked／party／P2P）皆可使用道具。
- 垃圾行目標、`holeSeed`、道具效果種子由 core `blockclash/MatchRules.h`（`GarbageRouter`、`garbageHoleSeed`、`itemEffectSeed`）決定；伺服器、P2P 與重播驗證必須呼叫同一實作。
- `effect.kind` 字串對應 core `EffectKind`：`gravity_up` `gravity_down` `preview_hide` `garbage_shield` `instant_garbage` `hold_lock` `board_shake`。順序契約：同一 frame 先處理道具使用，再 `step()`；效果依玩家索引順序送達。
- C→S `resume {matchId}`（重新 hello 後 15 秒內）→ S→C `resumed {matchId, frame, state}` 完整權威狀態；`match_end {matchId, winnerTeam, aborted, frames, settlement, results:[{playerId, team, forfeited}]}`（`aborted=true`：伺服器關機逾時中止，不結算不發獎，`settlement:"none"`；`winnerTeam=-1` 為平手）。
- `match_end` **不含**金幣／MMR：`settlement:"awaiting"` 表示等待後端結算（用戶端顯示「結算中」）。後端確認後 S→C `match_settled {matchId, results:[{playerId, coins, mmrDelta}]}`，數值完全照後端回應（目前勝 25、負 10 金幣，`mmrDelta` 0；排名尚未實作）。後端永久拒絕時 `match_settled {matchId, results:[], rejected:true}`。斷線中的玩家不會收到，重新登入後以 `profile` 查詢餘額。
  伺服器實作：重連後先送 `match_found {resume:true}`，`resumed` 帶 `{matchId, frame}`，完整狀態由下一個 `snap` 提供。
- C→S `forfeit {matchId}`

## P2P 1v1（直連）
- 信令：C→S `p2p_offer {code?, port?}` → `p2p_room {code, expiresInSec}`；對方 `p2p_join {code, port?}` → 雙方收 `p2p_peer {addr, port, seed:"u64字串", host:bool, peerId, peerName}`（`port`＝各自的直連監聽埠；代碼單次使用、逾時失效）
- 也可不經伺服器：手動輸入 IP:port（區網/已開埠）。
- 直連協定（TCP，長度前綴 JSON）：`p2p_hello {version, name}`、`p2p_input {frame, keys}`（lockstep，延遲 3 frame）、`p2p_hash {frame, crc}`（每 60 frame 比對防不同步）、`p2p_end`
- NAT 穿透（STUN/TURN）列 M3；目前不宣稱可穿越對稱型 NAT。

### P2P 道具合法性（使用者 2026-12-02 決定：P2P 允許道具，以加解密驗證）
1. **道具票證（Item Ticket）**：開局前各自向 Nest 申請 `POST /v1/p2p/tickets {p2pCode}`。Nest 在 PostgreSQL 交易中**保留**（reserve）道具，回傳以伺服器 Ed25519 私鑰簽章的票證：
   `{v, ticketId, matchId, seed, playerId, peerPlayerId, items:[{slot, sku, uses}], rulesVersion, sessionPubKey, issuedAt, expiresAt, sig}`。
   `sessionPubKey` 是用戶端為這場對局產生的 Ed25519 臨時金鑰對（Ephemeral Key）的公鑰；私鑰只在記憶體中。
2. **連線加密**：直連以 X25519 金鑰交換（Key Exchange）＋ ChaCha20-Poly1305 認證加密（AEAD）；握手時互相出示票證並以 sessionKey 簽 transcript，綁定身分，防中間人（MITM）與竄改。
3. **對方驗證**：用戶端內建伺服器公鑰，驗證對方票證簽章、到期時間、matchId/seed 一致、peerPlayerId 指向自己。任何一項失敗即拒絕連線。
4. **使用驗證**：`p2p_input {frame, keys, item?:{slot, target}}` 屬 lockstep 輸入；雙方的決定性核心都會檢查次數、冷卻與目標，非法使用會讓 stateHash 不一致，因此被偵測到。
5. **結算**：結束時雙方用 sessionKey 簽 `{matchId, finalFrame, inputLogHash, finalStateHash, winner}` 並上傳完整輸入紀錄 `POST /v1/p2p/settle`。C++ 工作程序輪詢 Nest 驗證佇列（`GET /internal/v1/p2p/verifications`），以同一 seed 與輸入**重新模擬**（Replay Verification）並驗證票證、雙方簽章、輸入紀錄雜湊、勝者與 `finalStateHash`（定義見 `server/docs/NEST_CONTRACT.md`：`SHA256("Tetris/P2P/state/v1"\0 || u32le len || 主機 stateBytes || u32le len || 客端 stateBytes)`，提案中），全部相符才送 `verified` 確認消耗與發放獎勵；不符或只有一方上傳時，只返還保留的道具，不給獎勵，並記錄可疑事件。逾時未結算的保留自動釋放。
6. **限制（誠實說明）**：加密與簽章能防偽造道具、竄改輸入與結果，但無法阻止改版用戶端做機器人輔助操作；這需另外的反作弊措施，記在 ISSUES。
