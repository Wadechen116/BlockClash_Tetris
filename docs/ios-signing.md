# iOS 開發版簽章（Development signing）

目標：CI 的 `ios` job 產出可安裝到已登記 iPhone 的 `BlockClash-development.ipa`。
沒有設定下列 secrets 時，job 照舊產出未簽章的 `.app`（無法安裝）。

## 一次性準備（需 Apple Developer 帳號，不需 Mac）

1. **憑證簽署請求（CSR, Certificate Signing Request）**：本機已產生於
   `C:\Users\user\dev\ios-signing\BlockClash-dev.certSigningRequest`（私鑰 `dev.key` 在同目錄，勿外流、勿提交）。
2. developer.apple.com → Certificates → `+` → **Apple Development** → 上傳上述 CSR → 下載 `development.cer`。
3. Identifiers → `+` → App IDs → App → 填 Bundle ID（例如 `com.<你的公司>.blockclash`，明確 ID，非萬用）。
4. Devices → `+` → 登記 iPhone 的 UDID（裝置識別碼，Unique Device Identifier）。
5. Profiles → `+` → **iOS App Development** → 選上述 App ID、憑證、裝置 → 下載 `.mobileprovision`。
6. 在 WSL 執行：`/mnt/c/Users/user/dev/ios-signing/make-secrets.sh development.cer <profile>.mobileprovision`
   （會檢查私鑰與憑證相符，產生 `.p12` 與三個 `IOS_*.txt`）。
7. GitHub → repo → Settings → Secrets and variables → Actions → New repository secret，建立：
   - `IOS_CERT_P12_BASE64` ← `IOS_CERT_P12_BASE64.txt` 內容
   - `IOS_CERT_PASSWORD` ← `IOS_CERT_PASSWORD.txt` 內容
   - `IOS_PROFILE_BASE64` ← `IOS_PROFILE_BASE64.txt` 內容
   - 若描述檔用萬用 App ID（`*`），另建 Variables `IOS_BUNDLE_ID`。

## CI 做的事

- 建立暫時鑰匙圈（keychain）匯入 `.p12`，描述檔讀出 Team ID、Bundle ID、名稱，job 結束刪除鑰匙圈。
- CMake 變數 `BC_IOS_BUNDLE_ID`／`BC_IOS_TEAM_ID`／`BC_IOS_PROFILE` 設定 `BlockClash` 目標的 Xcode 簽章屬性（根目錄 `CMakeLists.txt`）。
- 打包前驗證：`codesign --verify --deep --strict`、`embedded.mobileprovision` 存在、`CFBundleIdentifier` 等於描述檔的 Bundle ID。
- Artifact：`BlockClash-ios-development-ipa`。

## 限制

- 只能安裝到描述檔內登記的裝置；憑證一年到期、描述檔到期需更新 secrets。
- 沒有 Mac 時的安裝方式另行決定（OTA（Over-The-Air）網頁安裝需 HTTPS 主機，或 Windows 側載工具）。
