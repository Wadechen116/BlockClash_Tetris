# Tetris 原生用戶端與後端開發流程

已確認技術方向為 Qt 6.5.1／C++／Qt Quick／QML 原生用戶端，以及 NestJS／PostgreSQL 業務後端。C++ 對戰服務使用同一份遊戲核心。此流程供本機開發及整合；正式發行門檻見 [COMMERCIAL_ACCEPTANCE.md](COMMERCIAL_ACCEPTANCE.md)。

## 原始碼與責任

| 目錄 | 責任 |
|---|---|
| `core/` | 不依賴 Qt GUI 的 C++17 遊戲規則與 CPU |
| `protocol/` | Qt JSON 訊息編解碼；線上契約見 [PROTOCOL.md](PROTOCOL.md) |
| `client/` | 原生 QML 畫面、C++ 橋接、輸入及連線 |
| `server/` | C++ 權威對局、配對與用戶端 WebSocket 入口 |
| `backend/` | NestJS API、PostgreSQL 遷移、帳號、商店、背包及訂單 |
| `deploy/` | 本機依賴、建置及部署工具；以目錄內實際文件為準 |
| `legacy/` | 舊原型參考，不作為現行入口 |

專案資料夾名稱為 `Tetris`；目前 CMake target、QML 模組及執行檔使用 `BlockClash`。這是現有建置命名，不代表已完成產品命名決策。

## 本機依賴

- CMake 3.21 以上及 C++17 編譯器。
- Qt **6.5.1**：Core、GUI／Quick、Network、WebSockets 與測試模組；不同 target 需對應 Qt kit。
- Node.js 22.18 以上、npm、PostgreSQL。資料庫與後端設定以 `backend/README.md` 及其實際環境範例為準。
- macOS／iOS 需 Mac 與相容 Xcode；Android 另需與 Qt 6.5.1 匹配的 SDK、NDK、JDK。

Windows 開發機已見 `C:\Qt\6.5.1\mingw_64` 與 `C:\Qt\Tools\mingw1120_64`。這只代表工具目錄存在；實際成功建置與測試仍需保留命令輸出。勿混用 Windows Qt kit 建置 Linux binary。

## 先驗證不依賴 Qt 的核心

在專案根目錄執行：

```sh
cmake -S . -B build-core-dev -DBC_BUILD_CLIENT=OFF -DBC_BUILD_SERVER=OFF -DBC_BUILD_TESTS=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build-core-dev --parallel
ctest --test-dir build-core-dev --output-on-failure
```

這些測試檢查核心，不會驗證 QML、網路、PostgreSQL 或平台打包。

## Windows 原生建置

以下 PowerShell 指令在專案根目錄使用獨立建置目錄，避免覆寫其他代理正在使用的 `build-win`：

```powershell
$qtPrefix = 'C:\Qt\6.5.1\mingw_64'
$env:PATH = "$qtPrefix\bin;C:\Qt\Tools\mingw1120_64\bin;C:\Qt\Tools\CMake_64\bin;C:\Qt\Tools\Ninja;$env:PATH"
cmake -S . -B build-win-dev -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo "-DCMAKE_PREFIX_PATH=$qtPrefix" -DBC_BUILD_CLIENT=ON -DBC_BUILD_SERVER=ON -DBC_BUILD_TESTS=ON
if ($LASTEXITCODE -ne 0) { throw 'Configure failed' }
cmake --build build-win-dev --parallel
if ($LASTEXITCODE -ne 0) { throw 'Build failed' }
ctest --test-dir build-win-dev --output-on-failure
if ($LASTEXITCODE -ne 0) { throw 'Tests failed' }
.\build-win-dev\client\BlockClash.exe
```

若只驗證本機單人畫面，可用 `-DBC_BUILD_SERVER=OFF`。此建置可在開發機 PATH 下啟動；交付乾淨電腦前仍須封裝 Qt 相依套件並另外驗收。

## Linux 原生建置

將 `TETRIS_QT_PREFIX` 設為 **Linux Qt 6.5.1** kit 的實際安裝位置：

```sh
export TETRIS_QT_PREFIX=/path/to/Qt/6.5.1/gcc_64
cmake -S . -B build-linux-dev -DCMAKE_PREFIX_PATH="$TETRIS_QT_PREFIX" -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBC_BUILD_CLIENT=ON -DBC_BUILD_SERVER=ON -DBC_BUILD_TESTS=ON
cmake --build build-linux-dev --parallel
ctest --test-dir build-linux-dev --output-on-failure
./build-linux-dev/client/BlockClash
```

Linux GUI 需要可用圖形工作階段與 Qt 平台相依套件。無畫面的核心測試成功，不代表 GUI 或部署套件已驗證。

## 業務後端啟動順序

1. 使用直接安裝的本機 PostgreSQL，或設定既有 PostgreSQL 服務，建立隔離的開發資料庫及專用帳號。依使用者要求，不啟用 Docker，也不以 Docker／Compose 作為先決條件；不要使用正式資料庫做開發測試。
2. 為後端程序設定 `DATABASE_URL`。內部服務所需密鑰與 C++ worker 必須一致，實際變數名稱依 `backend/README.md` 與 worker 啟動說明。密鑰不寫入原始碼或提交版本庫。
3. 在 `backend/` 安裝相依套件、執行遷移、建置並測試。
4. 啟動 NestJS 業務 API，再啟動 C++ 對戰服務，最後啟動原生用戶端。

在已設定環境變數的終端執行：

```sh
cd backend
npm install
npm run migrate
npm run build
npm test
npm start
```

`npm run migrate` 會修改 `DATABASE_URL` 指定的資料庫，執行前確認目的地。後續可用 `npm ci` 依鎖檔安裝；首次開發安裝命令不等於可重現的發行建置。

本機整合的預定端點是 NestJS `127.0.0.1:3000/v1` 及用戶端 WebSocket `ws://127.0.0.1:7650/ws`。以服務實際啟動設定為準。正式入口需 HTTPS／WSS，內部結算與道具消耗端點只開放受驗證的服務呼叫。

不要用手工修改餘額、偽造 profile 或略過資料庫的方式，判定商店流程成功。測試須涵蓋真 PostgreSQL 交易、冪等購買與並行請求。

## 畫面與效能驗證

現有用戶端提供開發用參數；支援範圍以 `client/qml/Main.qml` 及 `client/src/main.cpp` 為準：

```powershell
.\build-win-dev\client\BlockClash.exe --autostart=solo --fps
.\build-win-dev\client\BlockClash.exe --autostart=cpu
.\build-win-dev\client\BlockClash.exe --screen=shop
.\build-win-dev\client\BlockClash.exe --portrait
```

`--grab=<file.png>` 可用於擷取開發畫面，仍須打開圖片檢查。`--fps` 日誌僅是初步觀測，不能替代指定裝置上的持續效能量測。商店畫面擷取若沒有後端資料，應呈現真實空／離線狀態，不注入假餘額或假商品銷售狀態。

## 行動平台與 P2P

Android kits 已存在不代表 SDK／NDK／JDK 組合與簽章已通過。先記錄工具鏈版本，產生可安裝套件，再做觸控、背景切換、斷線恢復與旋轉測試。

macOS／iOS 在取得 Mac、Xcode 與裝置前維持待驗證。五平台共用主要原始碼，各平台仍需分別建置、簽章、封裝及實機測試。

P2P 的局域網或已開埠直連，與跨 NAT 的網際網路連線是不同驗收項目。測試紀錄應列明網路拓樸；不得把 localhost 或同區網測試當作 NAT 穿透完成。

## 開發紀錄

整合時保存建置與測試輸出，並將結果對應到 [COMMERCIAL_ACCEPTANCE.md](COMMERCIAL_ACCEPTANCE.md)。只把實際執行成功的案例標記通過；編譯錯誤、缺少設備、尚未串接的功能及跳過的測試分別記錄。
