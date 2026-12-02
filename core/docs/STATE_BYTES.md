# Game::stateBytes() 位元組配置（版本 1）

`Game::stateBytes()` 產生遊戲狀態的標準序列化（canonical serialization），供點對點（P2P, Peer-to-Peer）結算計算密碼學摘要（cryptographic digest）：

```cpp
Sha256::Digest d = Sha256::hash(game.stateBytes());   // blockclash/Sha256.h
```

`stateHash()`（CRC32, Cyclic Redundancy Check 32-bit）維持不變，只用於每幀的不同步偵測（desync detection）；它不是密碼學雜湊，不可用於結算。

## 編碼規則

- 所有整數皆為固定寬度、小端序（LE, Little-Endian），逐位元組寫出，與平台位元組序（endianness）及 `sizeof` 無關。
- `u8/u16/u32/u64`：無號整數。`i32`：有號 32 位元，以二補數（two's complement）表示後以 `u32` 寫出。
- `bool`：1 個位元組，`0` 或 `1`。
- 序列（sequence）一律先寫 `u32` 元素個數（explicit length），再依序寫出元素。
- 沒有填充（padding）、沒有對齊（alignment）、沒有可選欄位：同一狀態永遠產生同一串位元組。
- 涵蓋所有影響未來演進的狀態（future-affecting state），另含 `lastClear()` 事件以便結算比對。

## 欄位順序

| # | 欄位 | 型別 | 說明 |
|---|------|------|------|
| 1 | magic | 4 bytes | ASCII `"BCSB"`（`42 43 53 42`） |
| 2 | version | u16 | 目前為 `1`（`Game::kStateBytesVersion`） |
| 3 | settings | 6 × i32 | `das, arr, lockDelay, maxLockResets, startLevel, garbageDelay` |
| 4 | board | u32 長度 + 長度 × u8 | 長度恆為 `kCols*kTotalRows = 240`；由下往上逐列（row-major from bottom），值 0 空、1..7 方塊種類（PieceType）、8 垃圾行（garbage） |
| 5 | active piece | u8 type, i32 x, i32 y, u8 rotation | 目前操作中的方塊 |
| 6 | hold | u8 holdPiece, bool holdUsed | 保留（hold）槽 |
| 7 | queue | u32 數量 + 數量 × u8 | 後續方塊佇列（7-bag，含尚未顯示部分） |
| 8 | rng | u64 | 亂數產生器（RNG, Random Number Generator）狀態 |
| 9 | garbage | u32 數量 + 數量 × (i32 lines, u32 holeSeed, u64 readyFrame) | 等待插入的垃圾行，先進先出（FIFO, First-In First-Out）順序 |
| 10 | counters | u64 frame, u64 score, i32 lines, bool alive | |
| 11 | input | u16 prevKeys | 上一幀按鍵（邊緣偵測, edge detection 用） |
| 12 | timing | 9 × i32 | `dasDir, dasCounter, lastDir, gravityCounter, lockTimer, lockResets, lowestY, lastKick, combo` |
| 13 | flags | 3 × bool | `grounded, lastRotate, b2b`（連續困難消行, Back-to-Back） |
| 14 | lastClear | i32 lines, bool tSpin, bool tSpinMini, bool backToBack, bool perfectClear, i32 combo, i32 attack | 最近一次鎖定的消行事件 |
| 15 | itemsTouched | bool | 道具區段是否已啟用（影響 `stateHash()` 的內容） |
| 16 | rulesVersion | i32 | 道具規則表版本，0 = 未設定 |
| 17 | rules.items | u32 數量 + 數量 × (u16 id, u8 kind, i32 cooldownFrames, i32 durationFrames, i32 magnitude, u8 target, u8 stack) | 道具定義表（ItemDef），保持呼叫端給定的順序 |
| 18 | slots | u32 數量 + 數量 × (i32 slot, u16 itemId, i32 uses, bool used, u64 lastUse) | 依 slot 由小到大排序 |
| 19 | active effects | u32 數量（恆為 `kEffectKindCount = 8`）+ 數量 × (u8 kind, u16 itemId, u64 startFrame, u64 endFrame, i32 magnitude) | 以 EffectKind 為索引；kind = 0 表示該槽未啟用（其餘欄位為 0） |
| 20 | pending | u32 數量 + 數量 × (u8 kind, u16 itemId, u64 startFrame, i32 durationFrames, i32 magnitude, u8 stack, u32 seed) | 已排程（scheduled）尚未生效的效果，依到達順序 |

無道具的新遊戲（建構後佇列恆為 20 個方塊）總長為 605 位元組；之後佇列長度在 14..20 之間變動，總長隨之改變。

## 版本規則

- 任何欄位的新增、刪除、重新排序或寬度變更，都必須遞增 `kStateBytesVersion` 並同步更新本文件與 `core/src/Game.cpp` 的 `Game::stateBytes()`。
- 結算雙方必須使用相同版本；版本不同時應視為不相容（incompatible），而非不同步。

## 參考測試

`tests/core/core_tests.cpp` 的 `sha256_state_bytes` 測試：SHA-256（Secure Hash Algorithm 256-bit）NIST（National Institute of Standards and Technology）測試向量（空字串、`"abc"`、448 位元與 896 位元訊息、一百萬個 `'a'`），以及 `stateBytes()` 的標頭、決定性（determinism）、複製一致性與狀態敏感度。

P2P 結算的 `finalStateHash`（兩個盤面 stateBytes 的封裝雜湊）與固定跨語言向量 V1／V2／V3 見 docs/PROTOCOL.md「P2P finalStateHash 跨語言測試向量」，由 `tests/client/tst_p2p_parity.cpp` 守護。
