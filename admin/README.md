# Tetris 原生營運工具

`TetrisAdmin` 是獨立的 Qt 6.5.1／C++17／Qt Quick 原生應用程式，與遊戲用戶端分開建置。沒有 HTML、瀏覽器或 WebView。介面直接呼叫 NestJS 管理 API；商品、訂單、稽核與玩家資訊均以實際服務資料呈現。

## 功能

- 營運總覽：登入後每 5 秒查詢伺服器心跳彙整，顯示已驗證且按玩家 ID 去重的上線、大廳、配對、對戰人數，以及另外計算的實體連線數。
- 商品目錄：搜尋、上架狀態篩選、新增與編輯商品。更新攜帶 `expectedVersion`，防止覆蓋其他管理員的修改。
- 商品名稱與說明：繁中、簡中、英、泰、越、日、韓、俄 8 語編輯。切換語言保留草稿，全部變更以同一版本、單次請求提交。缺譯會提示，不會阻止上架；移除翻譯須明確操作並最後確認。
- 訂單與操作稽核：只讀查詢，每頁 50 筆，可重新整理及翻頁。
- 玩家查詢：以 UUID 查閱錢包、背包與裝備；沒有任意補幣、改背包或刪除訂單操作。
- 管理員密鑰以隱藏輸入欄位輸入，只保留於目前程序記憶體；登出清除密鑰、資料集與執行中的請求。不使用 QSettings 儲存密鑰。

目前使用管理員共用密鑰，不等於完整的個人管理員帳號、細分角色或 MFA。正式營運前仍需驗證權限、管理身分稽核、金鑰輪替與實際 PostgreSQL 整合。

## 建置

Windows PowerShell：

```powershell
.\admin\build_windows.ps1
# 選擇封裝 Qt 執行相依套件：
.\admin\build_windows.ps1 -Deploy
.\build-codex-admin\TetrisAdmin.exe
```

預設使用 `C:\Qt\6.5.1\mingw_64`、`C:\Qt\Tools\mingw1120_64`、CMake 與 Ninja。可透過 `-QtPrefix`／`-QtTools` 指定安裝位置。此工具的 CMake 會檢查 Qt 精確版本為 6.5.1，避免無意切換基線。

其他桌面平台以對應原生 Qt 6.5.1 kit 建置：

```sh
cmake -S admin -B build-codex-admin -DCMAKE_PREFIX_PATH=/path/to/native/Qt/6.5.1/kit -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build-codex-admin --parallel
```

這些是建置指令，不代表已完成該平台的執行與部署驗證。最低視窗尺寸為 900×600；一般桌面建議 1440×900。手機營運工具未列入本工具目前的介面範圍。

## 連線

1. 先啟動 NestJS API，完成其 PostgreSQL 遷移，並在服務端設定 `ADMIN_API_KEY`。未設定管理密鑰時，管理 API 應停用。
2. 開啟工具，選「連線設定」。服務根網址預設 `http://127.0.0.1:3000`，不可包含 `/admin` 路徑、帳密、query 或 fragment。
3. 輸入服務端設定的管理員密鑰。工具以 `Authorization: Bearer <key>` 驗證並取得商品目錄，成功後才顯示「已驗證」。
4. 作業完成後使用「登出並清除資料」。

正式服務網址必須使用 HTTPS；只有精確的 `localhost`、`127.0.0.1` 或 `[::1]` 主機名稱允許 HTTP 開發連線。TLS 錯誤不忽略，重新導向不跟隨，避免將管理密鑰送往其他網址。服務應保護管理端點的網路存取。

操作請求一次只執行一個，最多等待 10 秒，回應限制 1 MiB。總覽使用獨立、最多一個的低優先背景讀取；使用者正在操作服務時跳過該次輪詢，不會重新載入商品或清除表單。登出停止輪詢並取消兩種請求。

總覽沒有有效心跳、回應 `fresh:false`、格式錯誤或請求失敗時，所有數字顯示未知（—）；不把未回報當成 0 人，也不沿用舊數字作為即時資料。已讀取的數字在本機也受 30 秒有效時間限制。`fresh:true` 且回報 0 人則顯示真實的 0。

工具不自動重試新增／更新。寫入逾時、伺服器錯誤或版本衝突時，結果可能尚未確認；先重新整理商品並核對版本，再決定下一步。錯誤顯示 HTTP 狀態、服務訊息及 Request ID，不輸出密鑰。

## 管理 API 契約

以下路徑皆相對於服務根網址，需 Bearer `ADMIN_API_KEY`：

| 方法與路徑 | 請求 | 成功回應 |
|---|---|---|
| `GET /admin/v1/overview` | 無 | `{observedAt,fresh,source,ttlSeconds,onlinePlayers,lobbyPlayers,queuedPlayers,playingPlayers,connections,reportingServers}` |
| `GET /admin/v1/catalog` | 無 | `{items:[item]}` |
| `POST /admin/v1/catalog` | `{sku,name,kind,price,currency,stackable,description,active,localized?}` | `{item}` |
| `PATCH /admin/v1/catalog/:sku` | `{expectedVersion,price,name,description,active,localized?}` | `{item}` |
| `GET /admin/v1/orders?limit=50&offset=N` | 無 | `{orders:[order],limit:50,offset:N}` |
| `GET /admin/v1/audit?limit=50&offset=N` | 無 | `{entries:[entry],limit:50,offset:N}` |
| `GET /admin/v1/players/:uuid/profile` | 無 | `{profile}` |

`item` 必須包含 `sku,name,kind,price,currency,stackable,description,active,version`；`kind` 為 `theme/skin/effect/item`，`currency` 為 `coins/gems`，價格為 1–10,000,000 整數。商品名稱最多 96 個 Unicode 字元、說明最多 4096 個字元，可包含換行。`version` 為正整數；更新使用的 `expectedVersion` 上限為 2,147,483,646。戰鬥道具 `item` 必須可堆疊，外觀商品不可堆疊，介面依類型設定。新增後不在本工具修改 SKU、類型、幣別與可堆疊性。

商品回應可含 `localized:{'zh-TW':{name,description},'zh-CN':{name,description},en:{name,description},th:{name,description},vi:{name,description},ja:{name,description},ko:{name,description},ru:{name,description}}`。繁體中文固定由頂層 `name/description` 產生；舊服務未回傳 `localized` 時，工具仍以這兩欄建立預設內容。

寫入的 `localized` 只提交已修改的其他 7 語，不能覆寫 `zh-TW`。每個非空項目必須完整提供 `name` 與 `description`，各自沿用 96／4096 字元上限。更新可用 `{en:null}` 明確刪除英文翻譯；新增時不接受 `null`，未填寫的語言直接省略。沒有提交的語言保持原值；只改翻譯仍透過同一次商品版本檢查與稽核。

此功能只編輯商品內容的語言版本，營運工具介面仍使用中文。「8 語內容齊備」表示資料欄位完整，不代表翻譯已經母語校對或通過正式發行審核。

`order` 欄位為 `playerId,purchaseId,sku,qty,unitPrice,currency,createdAt`。`entry` 欄位為 `id,actor,action,target,details,createdAt`。`profile` 為玩家 API 使用的 profile，包含 `id,name,coins,gems,mmr,inventory:[{sku,qty}],equipped`。

總覽 `source` 固定為 `game-server-heartbeats`、`ttlSeconds` 為 30，`observedAt` 為 ISO 時間。`fresh:true` 的計數為非負整數；`fresh:false` 的計數可為 `null`，工具一律顯示未知。`connections` 是實體連線數，不能直接當作去重玩家數。`coins` 在介面標示「遊戲幣」，API 值保持 `coins`。

伺服器錯誤可回傳 `{error:{code,message,requestId}}` 或 `{code,message,requestId}`；HTTP `X-Request-Id` 可回傳服務端追蹤碼。時間建議為 ISO 8601 字串。金額數值不可超出 JavaScript／JSON 安全整數範圍。

## 畫面擷取

```powershell
.\build-codex-admin\TetrisAdmin.exe --grab=C:\Users\user\swork\Tetris\admin-empty.png
```

此參數擷取目前未登入介面後結束程序，用於檢查原生 QML 是否可載入及基本配置。不注入示範資料，也不等於管理 API、已登入畫面或商用驗收完成。
