import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import TetrisAdmin

ApplicationWindow {
    id: win
    width: 1440; height: 900
    minimumWidth: 900; minimumHeight: 600
    visible: true
    title: "Tetris 營運平台"
    color: "#0b1320"
    font.family: "Microsoft JhengHei UI"
    font.pixelSize: 13
    readonly property color ink: "#e3edfa"
    readonly property color muted: "#8c9fb9"
    readonly property color line: "#22334b"
    readonly property color panel: "#101d2e"
    palette.window: "#142237"
    palette.windowText: ink
    palette.base: "#0d1929"
    palette.text: ink
    palette.button: "#1c3049"
    palette.buttonText: ink
    palette.highlight: "#477da9"
    palette.highlightedText: ink
    palette.mid: "#34506e"
    property int page: 0
    property string notice: ""
    readonly property var titles: ["營運總覽", "商品目錄", "訂單紀錄", "操作稽核", "玩家查詢"]
    readonly property var subtitles: ["由遊戲伺服器心跳彙整，查看目前已驗證玩家與連線狀態。", "維護商品內容與上架狀態，所有變更皆採版本檢查。", "查閱由服務端保存的交易紀錄；本工具不提供餘額調整。", "追蹤管理操作的身分、目標與時間。", "以玩家 ID 查閱錢包、背包及裝備狀態。"]
    readonly property var productLocaleCodes: ["zh-TW", "zh-CN", "en", "th", "vi", "ja", "ko", "ru"]
    readonly property var productLocaleLabels: ["繁體中文 · zh-TW", "简体中文 · zh-CN", "English · en", "ไทย · th", "Tiếng Việt · vi", "日本語 · ja", "한국어 · ko", "Русский · ru"]
    readonly property var filteredCatalog: {
        const rows = api.catalog
        const term = search.text.toLowerCase().trim()
        const active = filter.currentIndex
        const result = []
        for (let i = 0; i < rows.length; ++i) {
            const item = rows[i]
            if (active === 1 && !item.active) continue
            if (active === 2 && item.active) continue
            if (term && (item.name + " " + item.sku).toLowerCase().indexOf(term) < 0) continue
            result.push(item)
        }
        return result
    }

    AdminApi {
        id: api
        onMutationSucceeded: message => { win.notice = message; productDialog.close() }
    }

    function value(v, fallback) { return v === undefined || v === null || v === "" ? (fallback || "—") : String(v) }
    function dateText(v) {
        if (!v) return "—"
        const date = new Date(v)
        return isNaN(date.getTime()) ? String(v) : date.toLocaleString(Qt.locale())
    }
    function category(v) { return ({theme:"介面主題", skin:"方塊外觀", effect:"視覺效果", item:"對戰道具"})[v] || value(v) }
    function currency(v) { return v === "coins" ? "遊戲幣" : v === "gems" ? "寶石" : value(v) }
    function counter(field) { return api.overviewFresh && api.overview[field] !== undefined && api.overview[field] !== null ? Number(api.overview[field]).toLocaleString(Qt.locale(), 'f', 0) : "—" }
    function loadPage() {
        notice = ""
        if (!api.authenticated || api.busy) return
        if (page === 0) api.refreshOverview()
        else if (page === 1) api.refreshCatalog()
        else if (page === 2) api.loadOrders(api.ordersOffset)
        else if (page === 3) api.loadAudit(api.auditOffset)
    }
    function signOut() { api.signOut(); secret.clear(); notice = ""; playerId.clear(); productDialog.close() }
    function editProduct(item) {
        api.clearError(); notice = ""
        productDialog.creating = false
        productDialog.sku = item.sku
        productDialog.version = item.version
        skuField.text = item.sku
        priceField.text = String(item.price)
        activeBox.checked = item.active
        stackBox.checked = item.stackable
        kindField.currentIndex = ["theme", "skin", "effect", "item"].indexOf(item.kind)
        currencyField.currentIndex = item.currency === "gems" ? 1 : 0
        productDialog.initializeLocales(item.name, item.description || "", item.localized || {})
        productDialog.open()
    }
    function newProduct() {
        api.clearError(); notice = ""
        productDialog.creating = true; productDialog.sku = ""; productDialog.version = 0
        skuField.clear(); priceField.text = "1"
        activeBox.checked = false; stackBox.checked = false; kindField.currentIndex = 0; currencyField.currentIndex = 0
        productDialog.initializeLocales("", "", {})
        productDialog.open()
    }
    function arg(name) {
        const args = Qt.application.arguments
        for (let i = 0; i < args.length; ++i)
            if (args[i].startsWith("--" + name + "=")) return args[i].substring(name.length + 3)
        return ""
    }
    Component.onCompleted: if (arg("grab")) captureTimer.start()
    Timer {
        id: captureTimer; interval: 1800
        onTriggered: {
            const path = win.arg("grab")
            if (!shell.grabToImage(result => { result.saveToFile(path); Qt.quit() })) Qt.quit()
        }
    }

    Rectangle {
        id: shell
        anchors.fill: parent
        color: win.color
        RowLayout {
            anchors.fill: parent; spacing: 0
            Rectangle {
                Layout.fillHeight: true; Layout.preferredWidth: win.width < 1120 ? 180 : 220
                color: "#0d1929"
                Rectangle { anchors.right: parent.right; height: parent.height; width: 1; color: win.line }
                ColumnLayout {
                    anchors.fill: parent; anchors.margins: 20; spacing: 10
                    RowLayout {
                        spacing: 10; Layout.topMargin: 8
                        Item {
                            Layout.preferredWidth: 28; Layout.preferredHeight: 28
                            Repeater {
                                model: [{x:0,y:0},{x:14,y:0},{x:14,y:14},{x:14,y:28}]
                                Rectangle { required property var modelData; x:modelData.x; y:modelData.y; width:11; height:11; radius:3; color:"#7ccaff" }
                            }
                        }
                        ColumnLayout {
                            spacing: 2
                            Text { text: "TETRIS"; color: win.ink; font.pixelSize: 19; font.bold: true; font.letterSpacing: 2 }
                            Text { text: "營運平台"; color: win.muted; font.pixelSize: 12 }
                        }
                    }
                    Text { text: "WORKSPACE"; color: "#5d7390"; font.pixelSize: 10; font.letterSpacing: 1.5; Layout.topMargin: 40; Layout.bottomMargin: 8 }
                    Repeater {
                        model: win.titles
                        Button {
                            required property int index
                            required property string modelData
                            Layout.fillWidth: true; implicitHeight: 46
                            hoverEnabled: true
                            enabled: !api.busy
                            onClicked: { win.page = index; win.loadPage() }
                            contentItem: Text { text: modelData; textFormat: Text.PlainText; color: win.page === index ? "#c4e8ff" : win.muted; font.pixelSize: 14; leftPadding: 16; verticalAlignment: Text.AlignVCenter }
                            background: Rectangle {
                                radius: 7; color: win.page === index ? "#1a3651" : parent.hovered ? "#14273c" : "transparent"
                                border.width: parent.activeFocus ? 2 : 0; border.color: "#7ccaff"
                                Rectangle { visible: win.page === index; width: 3; height: 20; radius: 2; anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter; color: "#7ccaff" }
                            }
                        }
                    }
                    Item { Layout.fillHeight: true }
                    Rectangle { Layout.fillWidth: true; height: 1; color: win.line }
                    Text { Layout.fillWidth: true; text: "管理員密鑰只在本次工作階段使用"; color: "#6d829e"; font.pixelSize: 11; wrapMode: Text.WordWrap; lineHeight: 1.5; Layout.topMargin: 12 }
                    AdminButton { text: api.authenticated ? "登出並清除資料" : "連線設定"; Layout.fillWidth: true; Layout.topMargin: 8; onClicked: api.authenticated ? win.signOut() : loginDialog.open() }
                    Text { text: "Tetris 營運管理"; color: "#4d6580"; font.pixelSize: 10; Layout.topMargin: 8 }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true; Layout.fillHeight: true; spacing: 0
                Rectangle {
                    Layout.fillWidth: true; Layout.preferredHeight: 74; color: "#101c2c"
                    RowLayout {
                        anchors.fill: parent; anchors.leftMargin: 28; anchors.rightMargin: 28; spacing: 12
                        Rectangle { width: 7; height: 7; radius: 4; color: api.busy ? "#f3cb77" : api.error ? "#ff98a8" : api.authenticated ? "#62d9b1" : "#61748c" }
                        ColumnLayout {
                            spacing: 3; Layout.fillWidth: true
                            Text { text: api.status; textFormat: Text.PlainText; color: win.ink; font.pixelSize: 13 }
                            Text { text: api.baseUrl; textFormat: Text.PlainText; color: win.muted; font.pixelSize: 11; elide: Text.ElideRight; Layout.fillWidth: true }
                        }
                        BusyIndicator { running: api.busy; visible: running; implicitWidth: 28; implicitHeight: 28 }
                        AdminButton { text: "連線設定"; enabled: !api.busy; onClicked: loginDialog.open() }
                    }
                    Rectangle { anchors.bottom: parent.bottom; height: 1; width: parent.width; color: win.line }
                }
                ColumnLayout {
                    Layout.fillWidth: true; Layout.fillHeight: true; Layout.margins: 28; spacing: 18
                    RowLayout {
                        Layout.fillWidth: true
                        ColumnLayout {
                            Layout.fillWidth: true; spacing: 6
                            Text { text: win.titles[win.page]; color: win.ink; font.pixelSize: 27; font.bold: true }
                            Text { text: win.subtitles[win.page]; color: win.muted; font.pixelSize: 12; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                        }
                        AdminButton { text: "重新整理"; enabled: api.authenticated && !api.busy && win.page !== 4 && (win.page !== 0 || !api.overviewBusy); onClicked: win.loadPage() }
                        AdminButton { text: "＋ 新增商品"; primary: true; visible: win.page === 1; enabled: api.authenticated && !api.busy && !api.mutationUncertain; onClicked: win.newProduct() }
                    }
                    Rectangle {
                        visible: !!api.error || !!win.notice
                        Layout.fillWidth: true; implicitHeight: messageLayout.implicitHeight + 24
                        radius: 8; color: api.error ? "#301f2b" : "#142d2c"; border.color: api.error ? "#6c3d4b" : "#2b6257"
                        ColumnLayout {
                            id: messageLayout; anchors.fill: parent; anchors.margins: 12; spacing: 5
                            Text { text: api.error || win.notice; textFormat: Text.PlainText; color: api.error ? "#ffc0cb" : "#9ce3c8"; font.pixelSize: 12; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                            Text { visible: !!api.error && !!api.requestId; text: "Request ID  " + api.requestId; textFormat: Text.PlainText; color: "#b39ba5"; font.pixelSize: 10; Layout.fillWidth: true; elide: Text.ElideRight }
                        }
                    }
                    StackLayout {
                        Layout.fillWidth: true; Layout.fillHeight: true; currentIndex: win.page

                        // Independent overview data never replaces operator forms or datasets.
                        ScrollView {
                            id: overviewScroll
                            clip: true
                            ColumnLayout {
                                width: overviewScroll.availableWidth; spacing: 20
                                Rectangle {
                                    Layout.fillWidth: true; implicitHeight: presenceStatus.implicitHeight + 36
                                    radius: 10; color: api.overviewFresh ? "#142d2c" : "#202a3b"
                                    border.color: api.overviewFresh ? "#2b6257" : "#3b4d68"
                                    RowLayout {
                                        id: presenceStatus
                                        anchors.fill: parent; anchors.margins: 18; spacing: 14
                                        Rectangle { width: 9; height: 9; radius: 5; color: api.overviewFresh ? "#62d9b1" : "#e4b76e" }
                                        ColumnLayout {
                                            Layout.fillWidth: true; spacing: 5
                                            Text { text: api.overviewStatus; color: api.overviewFresh ? "#a5e6cd" : "#e0c897"; font.pixelSize: 14; font.bold: true; textFormat: Text.PlainText }
                                            Text { text: api.overviewObservedAt ? "資料觀測時間  " + win.dateText(api.overviewObservedAt) : "尚未取得有效觀測時間"; color: win.muted; font.pixelSize: 11; textFormat: Text.PlainText; Layout.fillWidth: true; wrapMode: Text.WordWrap }
                                        }
                                        BusyIndicator { implicitWidth: 30; implicitHeight: 30; running: api.overviewBusy; visible: running }
                                    }
                                }
                                Rectangle {
                                    Layout.fillWidth: true; implicitHeight: 168; radius: 12
                                    gradient: Gradient { GradientStop { position: 0; color: "#193b56" } GradientStop { position: 1; color: "#122439" } }
                                    border.color: "#355d7a"
                                    ColumnLayout {
                                        anchors.fill: parent; anchors.margins: 24; spacing: 7
                                        Text { text: "目前上線玩家"; color: "#b3d0e7"; font.pixelSize: 14 }
                                        Text { text: win.counter("onlinePlayers"); color: api.overviewFresh ? "#d8f1ff" : "#8197ae"; font.pixelSize: 52; font.bold: true; font.family: "Segoe UI" }
                                        Text { text: api.overviewFresh ? "已驗證玩家 ID 去重後的人數" : "資料未知，未將未回報或逾時當作 0 人"; color: "#86a7c3"; font.pixelSize: 12; Layout.fillWidth: true; wrapMode: Text.WordWrap }
                                    }
                                }
                                GridLayout {
                                    Layout.fillWidth: true; columns: overviewScroll.availableWidth >= 850 ? 4 : 2
                                    columnSpacing: 14; rowSpacing: 14
                                    Repeater {
                                        model: [{label:"大廳玩家",field:"lobbyPlayers",detail:"已驗證，未排隊或對戰"},
                                            {label:"配對中",field:"queuedPlayers",detail:"等待系統配對"},
                                            {label:"對戰中",field:"playingPlayers",detail:"位於進行中的對局"},
                                            {label:"實體連線",field:"connections",detail:"連線數，與玩家去重人數不同"}]
                                        Rectangle {
                                            required property var modelData
                                            Layout.fillWidth: true; Layout.preferredHeight: 138
                                            radius: 9; color: "#122238"; border.color: win.line
                                            ColumnLayout {
                                                anchors.fill: parent; anchors.margins: 18; spacing: 7
                                                Text { text: modelData.label; color: win.muted; font.pixelSize: 12 }
                                                Text { text: win.counter(modelData.field); color: api.overviewFresh ? win.ink : "#6f829b"; font.pixelSize: 30; font.bold: true; font.family: "Segoe UI" }
                                                Text { text: modelData.detail; color: "#6f86a2"; font.pixelSize: 10; Layout.fillWidth: true; wrapMode: Text.WordWrap }
                                            }
                                        }
                                    }
                                }
                                Rectangle {
                                    Layout.fillWidth: true; implicitHeight: definition.implicitHeight + 36
                                    radius: 9; color: win.panel; border.color: win.line
                                    ColumnLayout {
                                        id: definition; anchors.fill: parent; anchors.margins: 18; spacing: 10
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Text { text: "統計口徑與資料狀態"; color: win.ink; font.pixelSize: 13; font.bold: true; Layout.fillWidth: true }
                                            Text { text: "回報伺服器  " + win.counter("reportingServers"); color: win.muted; font.pixelSize: 11 }
                                        }
                                        Text { text: "來源：遊戲伺服器心跳。上線人數只計入已通過驗證的玩家 ID，跨回報去重；實體連線可能包含未驗證或重複連線，不能直接視為玩家數。"; color: win.muted; font.pixelSize: 12; lineHeight: 1.4; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                                        Text { text: "登入後每 5 秒讀取，資料有效時間 30 秒。無伺服器回報、請求失敗或資料逾時時，數字顯示為未知（—），不顯示舊數字作為即時資料。"; color: "#758da8"; font.pixelSize: 11; lineHeight: 1.4; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                                        Text { visible: !!api.overviewError; text: api.overviewError; color: "#f0c18a"; textFormat: Text.PlainText; font.pixelSize: 11; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                                        Text { visible: !!api.overviewError && !!api.overviewRequestId; text: "Request ID  " + api.overviewRequestId; color: "#8a9db5"; textFormat: Text.PlainText; font.pixelSize: 10; elide: Text.ElideRight; Layout.fillWidth: true }
                                    }
                                }
                            }
                        }

                        // Catalog: local filters only; rows come exclusively from authenticated API.
                        ColumnLayout {
                            spacing: 12
                            RowLayout {
                                Layout.fillWidth: true; spacing: 12
                                TextField { id: search; Layout.fillWidth: true; placeholderText: "搜尋商品名稱或 SKU"; selectByMouse: true; maximumLength: 120; color: win.ink; implicitHeight: 42; background: Rectangle { color: win.panel; radius: 7; border.color: search.activeFocus ? "#7ccaff" : win.line } }
                                ComboBox { id: filter; model: ["全部狀態", "上架中", "已下架"]; implicitWidth: 125; implicitHeight: 42 }
                                Text { text: win.filteredCatalog.length + " 項商品"; color: win.muted; font.pixelSize: 12 }
                            }
                            Rectangle {
                                Layout.fillWidth: true; Layout.fillHeight: true; radius: 10; color: win.panel; border.color: win.line
                                ColumnLayout {
                                    anchors.fill: parent; anchors.margins: 1; spacing: 0
                                    Rectangle {
                                        Layout.fillWidth: true; height: 40; color: "#142338"
                                        RowLayout {
                                            anchors.fill: parent; anchors.leftMargin: 18; anchors.rightMargin: 18; spacing: 12
                                            Text { text: "商品 / SKU"; color: win.muted; Layout.fillWidth: true; font.pixelSize: 11 }
                                            Text { text: "類型"; color: win.muted; Layout.preferredWidth: 85; font.pixelSize: 11 }
                                            Text { text: "價格"; color: win.muted; Layout.preferredWidth: 110; font.pixelSize: 11 }
                                            Text { text: "狀態 / 版本"; color: win.muted; Layout.preferredWidth: 95; font.pixelSize: 11 }
                                            Item { Layout.preferredWidth: 70 }
                                        }
                                    }
                                    Item {
                                        Layout.fillWidth: true; Layout.fillHeight: true
                                        EmptyState { anchors.fill: parent; visible: win.filteredCatalog.length === 0 && !api.busy; heading: api.authenticated ? "沒有符合條件的商品" : "連線後管理商品目錄"; detail: api.authenticated ? "調整搜尋條件，或新增商品。" : "請先連線，以載入商品與上架狀態。" }
                                        ListView {
                                            id: productList; anchors.fill: parent; clip: true; model: win.filteredCatalog
                                            ScrollBar.vertical: ScrollBar {}
                                            delegate: Rectangle {
                                                required property var modelData
                                                required property int index
                                                width: productList.width; height: 80; color: index % 2 === 0 ? "transparent" : "#122034"
                                                Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: win.line }
                                                RowLayout {
                                                    anchors.fill: parent; anchors.leftMargin: 18; anchors.rightMargin: 18; spacing: 12
                                                    ColumnLayout {
                                                        Layout.fillWidth: true; spacing: 5
                                                        Text { text: modelData.name; textFormat: Text.PlainText; color: win.ink; font.pixelSize: 14; font.bold: true; elide: Text.ElideRight; Layout.fillWidth: true }
                                                        Text { text: modelData.sku + "   ·   " + (modelData.missingTranslationCount ? "缺 " + modelData.missingTranslationCount + " 語翻譯" : "8 語內容齊備"); textFormat: Text.PlainText; color: modelData.missingTranslationCount ? "#c8ad7c" : win.muted; font.pixelSize: 11; elide: Text.ElideRight; Layout.fillWidth: true }
                                                    }
                                                    Text { text: win.category(modelData.kind); textFormat: Text.PlainText; color: "#aebed4"; Layout.preferredWidth: 85; font.pixelSize: 12 }
                                                    ColumnLayout {
                                                        Layout.preferredWidth: 110; spacing: 4
                                                        Text { text: modelData.price.toLocaleString(Qt.locale(), 'f', 0); color: win.ink; font.pixelSize: 14 }
                                                        Text { text: win.currency(modelData.currency); color: win.muted; font.pixelSize: 10 }
                                                    }
                                                    ColumnLayout {
                                                        Layout.preferredWidth: 95; spacing: 4
                                                        Text { text: modelData.active ? "● 上架中" : "○ 已下架"; color: modelData.active ? "#80d9b7" : win.muted; font.pixelSize: 11 }
                                                        Text { text: "v" + modelData.version; color: "#657f9d"; font.pixelSize: 10 }
                                                    }
                                                    AdminButton { text: "編輯"; compact: true; Layout.preferredWidth: 70; implicitWidth: 70; enabled: !api.busy && !api.mutationUncertain; onClicked: win.editProduct(modelData) }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                            Text { text: api.mutationUncertain ? "結果待確認：先重新整理目錄並核對商品版本，再進行下一次變更。" : "商品更新採版本檢查，避免覆寫其他管理員的變更。"; color: api.mutationUncertain ? "#f3cb77" : "#7086a2"; font.pixelSize: 11; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                        }

                        // Orders.
                        ColumnLayout {
                            spacing: 12
                            Rectangle {
                                Layout.fillWidth: true; Layout.fillHeight: true; radius: 10; color: win.panel; border.color: win.line
                                ListView {
                                    id: ordersList; anchors.fill: parent; anchors.margins: 1; model: api.orders; clip: true
                                    ScrollBar.vertical: ScrollBar {}
                                    header: Rectangle { width: ordersList.width; height: 42; color: "#142338"; Text { anchors.left: parent.left; anchors.leftMargin: 18; anchors.verticalCenter: parent.verticalCenter; text: "交易內容與識別資訊"; color: win.muted; font.pixelSize: 11 } }
                                    delegate: Rectangle {
                                        required property var modelData
                                        required property int index
                                        width: ordersList.width; height: 113; color: index % 2 ? "#122034" : "transparent"
                                        Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: win.line }
                                        ColumnLayout {
                                            anchors.fill: parent; anchors.margins: 18; spacing: 7
                                            RowLayout {
                                                Layout.fillWidth: true
                                                Text { text: win.value(modelData.sku) + "  × " + win.value(modelData.qty); textFormat: Text.PlainText; color: win.ink; font.pixelSize: 14; font.bold: true; Layout.fillWidth: true; elide: Text.ElideRight }
                                                Text { text: win.value(modelData.unitPrice) + " " + win.currency(modelData.currency) + " / 件"; textFormat: Text.PlainText; color: "#b6cce6"; font.pixelSize: 12 }
                                            }
                                            Text { text: "玩家  " + win.value(modelData.playerId) + "     ·     " + win.dateText(modelData.createdAt); textFormat: Text.PlainText; color: win.muted; font.pixelSize: 11; Layout.fillWidth: true; elide: Text.ElideRight }
                                            Text { text: "購買 ID  " + win.value(modelData.purchaseId); textFormat: Text.PlainText; color: "#718ba9"; font.pixelSize: 11; Layout.fillWidth: true; elide: Text.ElideRight }
                                        }
                                    }
                                }
                                EmptyState { anchors.fill: parent; visible: api.orders.length === 0 && !api.busy; heading: api.authenticated ? "本頁沒有訂單" : "尚未載入訂單"; detail: "訂單只讀；不提供刪單、補幣或修改交易的快捷操作。" }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Text { text: "第 " + (Math.floor(api.ordersOffset / 50) + 1) + " 頁 · 每頁 50 筆"; color: win.muted; font.pixelSize: 12; Layout.fillWidth: true }
                                AdminButton { text: "上一頁"; enabled: api.authenticated && !api.busy && api.ordersOffset > 0; onClicked: api.loadOrders(Math.max(0, api.ordersOffset - 50)) }
                                AdminButton { text: "下一頁"; enabled: api.authenticated && !api.busy && api.ordersHasNext; onClicked: api.loadOrders(api.ordersOffset + 50) }
                            }
                        }

                        // Audit.
                        ColumnLayout {
                            spacing: 12
                            Rectangle {
                                Layout.fillWidth: true; Layout.fillHeight: true; radius: 10; color: win.panel; border.color: win.line
                                ListView {
                                    id: auditList; anchors.fill: parent; anchors.margins: 1; model: api.audit; clip: true
                                    ScrollBar.vertical: ScrollBar {}
                                    delegate: Rectangle {
                                        required property var modelData
                                        required property int index
                                        width: auditList.width; height: auditColumn.implicitHeight + 32; color: index % 2 ? "#122034" : "transparent"
                                        Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: win.line }
                                        ColumnLayout {
                                            id: auditColumn; anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 16; spacing: 7
                                            RowLayout {
                                                Layout.fillWidth: true
                                                Text { text: win.value(modelData.action); textFormat: Text.PlainText; color: "#a2d9fa"; font.pixelSize: 14; font.bold: true; Layout.fillWidth: true; elide: Text.ElideRight }
                                                Text { text: win.dateText(modelData.createdAt); textFormat: Text.PlainText; color: win.muted; font.pixelSize: 11 }
                                            }
                                            Text { text: "操作者  " + win.value(modelData.actor) + "     ·     目標  " + win.value(modelData.target); textFormat: Text.PlainText; color: win.muted; font.pixelSize: 11; Layout.fillWidth: true; elide: Text.ElideRight }
                                            Text { text: modelData.details ? JSON.stringify(modelData.details) : "—"; textFormat: Text.PlainText; color: "#718ba9"; font.pixelSize: 11; wrapMode: Text.WrapAnywhere; maximumLineCount: 4; elide: Text.ElideRight; Layout.fillWidth: true }
                                        }
                                    }
                                }
                                EmptyState { anchors.fill: parent; visible: api.audit.length === 0 && !api.busy; heading: "本頁沒有稽核紀錄"; detail: "管理操作完成後，伺服器的稽核紀錄會顯示於此。" }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Text { text: "第 " + (Math.floor(api.auditOffset / 50) + 1) + " 頁 · 每頁 50 筆"; color: win.muted; font.pixelSize: 12; Layout.fillWidth: true }
                                AdminButton { text: "上一頁"; enabled: api.authenticated && !api.busy && api.auditOffset > 0; onClicked: api.loadAudit(Math.max(0, api.auditOffset - 50)) }
                                AdminButton { text: "下一頁"; enabled: api.authenticated && !api.busy && api.auditHasNext; onClicked: api.loadAudit(api.auditOffset + 50) }
                            }
                        }

                        // Player lookup is read-only.
                        ColumnLayout {
                            spacing: 16
                            RowLayout {
                                Layout.fillWidth: true; spacing: 12
                                TextField { id: playerId; Layout.fillWidth: true; placeholderText: "玩家 UUID，例如 00000000-0000-4000-8000-000000000000"; maximumLength: 36; color: win.ink; selectByMouse: true; implicitHeight: 42; onAccepted: if (api.authenticated && !api.busy) api.lookupPlayer(text); background: Rectangle { color: win.panel; radius: 7; border.color: playerId.activeFocus ? "#7ccaff" : win.line } }
                                AdminButton { text: "查詢玩家"; primary: true; enabled: api.authenticated && !api.busy && playerId.text.length === 36; onClicked: api.lookupPlayer(playerId.text) }
                            }
                            Rectangle {
                                Layout.fillWidth: true; Layout.fillHeight: true; radius: 10; color: win.panel; border.color: win.line
                                EmptyState { anchors.fill: parent; visible: !api.playerProfile.id; heading: "以玩家 ID 查閱資料"; detail: "只讀顯示錢包與背包，不提供任意補幣或更改玩家資料。" }
                                ScrollView {
                                    id: profileScroll
                                    anchors.fill: parent; anchors.margins: 22; visible: !!api.playerProfile.id; clip: true
                                    ColumnLayout {
                                        width: profileScroll.availableWidth; spacing: 18
                                        Text { text: win.value(api.playerProfile.name); textFormat: Text.PlainText; color: win.ink; font.pixelSize: 24; font.bold: true }
                                        Text { text: win.value(api.playerProfile.id); textFormat: Text.PlainText; color: win.muted; font.pixelSize: 12 }
                                        RowLayout {
                                            Layout.fillWidth: true; spacing: 16
                                            Repeater {
                                                model: [{label:"遊戲幣（虛擬幣）",value:api.playerProfile.coins},{label:"寶石",value:api.playerProfile.gems},{label:"積分",value:api.playerProfile.mmr}]
                                                Rectangle {
                                                    required property var modelData
                                                    Layout.fillWidth: true; height: 92; radius: 8; color: "#162940"; border.color: win.line
                                                    Column { anchors.fill: parent; anchors.margins: 16; spacing: 8
                                                        Text { text: modelData.label; color: win.muted; font.pixelSize: 11 }
                                                        Text { text: win.value(modelData.value); textFormat: Text.PlainText; color: "#b7e4ff"; font.pixelSize: 24 }
                                                    }
                                                }
                                            }
                                        }
                                        Text { text: "背包內容"; color: win.ink; font.pixelSize: 15; font.bold: true }
                                        Repeater {
                                            model: api.playerProfile.inventory || []
                                            Rectangle {
                                                required property var modelData
                                                Layout.fillWidth: true; height: 44; radius: 5; color: "#14263b"
                                                RowLayout { anchors.fill: parent; anchors.margins: 12
                                                    Text { text: win.value(modelData.sku); textFormat: Text.PlainText; color: win.ink; Layout.fillWidth: true; elide: Text.ElideRight }
                                                    Text { text: "× " + win.value(modelData.qty); textFormat: Text.PlainText; color: win.muted }
                                                }
                                            }
                                        }
                                        Text { visible: !(api.playerProfile.inventory || []).length; text: "背包目前沒有商品。"; color: win.muted; font.pixelSize: 12 }
                                        Text { text: "裝備  " + JSON.stringify(api.playerProfile.equipped || {}); textFormat: Text.PlainText; color: win.muted; font.pixelSize: 12; wrapMode: Text.WrapAnywhere; Layout.fillWidth: true }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    Dialog {
        id: loginDialog
        title: "連線至營運服務"
        anchors.centerIn: parent
        width: Math.min(540, win.width - 60)
        modal: true
        closePolicy: Popup.CloseOnEscape
        padding: 24
        onOpened: { endpoint.text = api.baseUrl; secret.clear(); endpoint.forceActiveFocus() }
        onClosed: secret.clear()
        background: Rectangle { color: "#142237"; radius: 12; border.color: "#34506e" }
        header: Text { text: loginDialog.title; color: win.ink; font.pixelSize: 21; font.bold: true; padding: 24; bottomPadding: 4 }
        ColumnLayout {
            anchors.fill: parent; spacing: 12
            Text { text: "服務根網址"; color: win.muted; font.pixelSize: 12 }
            TextField { id: endpoint; Layout.fillWidth: true; text: "http://127.0.0.1:3000"; selectByMouse: true; maximumLength: 2048; color: win.ink; implicitHeight: 44 }
            Text { text: "管理員密鑰"; color: win.muted; font.pixelSize: 12; Layout.topMargin: 6 }
            TextField { id: secret; Layout.fillWidth: true; echoMode: TextInput.Password; maximumLength: 512; placeholderText: "ADMIN_API_KEY"; selectByMouse: true; color: win.ink; implicitHeight: 44; onAccepted: if (connectButton.enabled) connectButton.clicked() }
            Text { text: "請使用 HTTPS 安全連線。密鑰只在本次工作階段使用；本機開發服務可使用 HTTP。"; color: win.muted; font.pixelSize: 11; wrapMode: Text.WordWrap; Layout.fillWidth: true }
            RowLayout {
                Layout.fillWidth: true; Layout.topMargin: 12
                Item { Layout.fillWidth: true }
                AdminButton { text: "取消"; onClicked: loginDialog.close() }
                AdminButton { id: connectButton; text: "驗證並連線"; primary: true; enabled: !api.busy && secret.text.length >= 32; onClicked: { api.signIn(endpoint.text, secret.text); secret.clear(); loginDialog.close() } }
            }
        }
    }

    Dialog {
        id: productDialog
        property bool creating: false
        property string sku: ""
        property int version: 0
        property string editingLocale: "zh-TW"
        property bool localeLoading: false
        property var originalLocalized: ({})
        property var translationDrafts: ({})
        property var localizedDirtyPatch: ({})
        property string localizedError: ""
        readonly property var baseDraft: translationDrafts["zh-TW"] || ({name:"",description:""})
        readonly property bool markedForRemoval: editingLocale !== "zh-TW" && Object.prototype.hasOwnProperty.call(localizedDirtyPatch, editingLocale) && localizedDirtyPatch[editingLocale] === null
        readonly property bool missingCurrent: editingLocale !== "zh-TW" && (!translationDrafts[editingLocale] || !translationDrafts[editingLocale].name.trim())

        function copyTranslations(source) {
            const result = {}
            for (let i = 0; i < win.productLocaleCodes.length; ++i) {
                const locale = win.productLocaleCodes[i]
                const entry = source[locale]
                if (entry && typeof entry.name === "string" && typeof entry.description === "string")
                    result[locale] = {name:entry.name,description:entry.description}
            }
            return result
        }
        function copyPatch() {
            const result = {}
            for (let i = 1; i < win.productLocaleCodes.length; ++i) {
                const locale = win.productLocaleCodes[i]
                if (Object.prototype.hasOwnProperty.call(localizedDirtyPatch, locale)) {
                    const entry = localizedDirtyPatch[locale]
                    result[locale] = entry === null ? null : {name:entry.name,description:entry.description}
                }
            }
            return result
        }
        function initializeLocales(baseName, baseDescription, localized) {
            localeLoading = true
            const stored = copyTranslations(localized)
            stored["zh-TW"] = {name:baseName,description:baseDescription}
            originalLocalized = stored
            translationDrafts = copyTranslations(stored)
            localizedDirtyPatch = {}
            editingLocale = "zh-TW"; localePicker.currentIndex = 0
            nameField.text = baseName; descriptionField.text = baseDescription
            localizedError = ""; localeLoading = false
        }
        function recordLocaleDraft() {
            if (localeLoading) return
            const drafts = copyTranslations(translationDrafts)
            const entry = {name:nameField.text,description:descriptionField.text}
            // A deliberate deletion is a null patch, not an invalid empty translation.
            if (editingLocale !== "zh-TW" && Object.prototype.hasOwnProperty.call(localizedDirtyPatch, editingLocale)
                && localizedDirtyPatch[editingLocale] === null && !entry.name && !entry.description) {
                delete drafts[editingLocale]
                translationDrafts = drafts
                return
            }
            drafts[editingLocale] = entry
            translationDrafts = drafts
            localizedError = ""
            if (editingLocale === "zh-TW") return
            const patch = copyPatch()
            const stored = originalLocalized[editingLocale]
            if ((!stored && !entry.name && !entry.description)
                || (stored && stored.name === entry.name && stored.description === entry.description)) delete patch[editingLocale]
            else patch[editingLocale] = entry
            localizedDirtyPatch = patch
        }
        function switchLocale(index) {
            recordLocaleDraft()
            localeLoading = true
            editingLocale = win.productLocaleCodes[index]
            const draft = translationDrafts[editingLocale]
            nameField.text = draft ? draft.name : ""
            descriptionField.text = draft ? draft.description : ""
            localeLoading = false
        }
        function removeTranslation() {
            if (editingLocale === "zh-TW") return
            const drafts = copyTranslations(translationDrafts)
            const patch = copyPatch()
            delete drafts[editingLocale]
            if (!creating && originalLocalized[editingLocale]) patch[editingLocale] = null
            else delete patch[editingLocale]
            translationDrafts = drafts; localizedDirtyPatch = patch
            localeLoading = true; nameField.clear(); descriptionField.clear(); localeLoading = false
            localizedError = ""
        }
        function restoreTranslation() {
            if (editingLocale === "zh-TW") return
            const drafts = copyTranslations(translationDrafts)
            const patch = copyPatch()
            const stored = originalLocalized[editingLocale]
            if (stored) drafts[editingLocale] = {name:stored.name,description:stored.description}
            else delete drafts[editingLocale]
            delete patch[editingLocale]
            translationDrafts = drafts; localizedDirtyPatch = patch
            localeLoading = true
            nameField.text = stored ? stored.name : ""; descriptionField.text = stored ? stored.description : ""
            localeLoading = false; localizedError = ""
        }
        function submitProduct() {
            // Persist the currently visible draft, then submit one atomic body/version for all tabs.
            recordLocaleDraft()
            for (let i = 1; i < win.productLocaleCodes.length; ++i) {
                const locale = win.productLocaleCodes[i]
                const entry = localizedDirtyPatch[locale]
                if (entry && !entry.name.trim()) {
                    localizedError = win.productLocaleLabels[i] + " 的翻譯名稱不可為空。若要刪除既有翻譯，請按「移除本語翻譯」。"
                    return
                }
            }
            const base = translationDrafts["zh-TW"]
            if (creating) api.createProduct(skuField.text, base.name, kindField.currentText, Number(priceField.text), currencyField.currentText, stackBox.checked, base.description, activeBox.checked, localizedDirtyPatch)
            else api.updateProduct(sku, version, base.name, base.description, Number(priceField.text), activeBox.checked, localizedDirtyPatch)
        }
        title: creating ? "新增商品" : "編輯商品"
        anchors.centerIn: parent
        width: Math.min(640, win.width - 60)
        height: Math.min(690, win.height - 50)
        padding: 24; modal: true
        closePolicy: api.busy ? Popup.NoAutoClose : Popup.CloseOnEscape
        background: Rectangle { color: "#142237"; radius: 12; border.color: "#34506e" }
        header: Item {
            implicitHeight: productHeading.implicitHeight + 28
            Column {
                id: productHeading
                anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
                anchors.leftMargin: 24; anchors.rightMargin: 24; anchors.topMargin: 24
                spacing: 6
                Text { text: productDialog.title; color: win.ink; font.pixelSize: 21; font.bold: true }
                Text { text: productDialog.creating ? "SKU、幣別與商品類型建立後不可從本介面變更。" : "SKU  " + productDialog.sku + "  ·  目前版本 v" + productDialog.version; textFormat: Text.PlainText; color: win.muted; font.pixelSize: 11 }
            }
        }
        contentItem: ScrollView {
            clip: true
            ColumnLayout {
                width: productDialog.availableWidth; spacing: 12
                Text { text: "商品 SKU"; color: win.muted; font.pixelSize: 12 }
                TextField { id: skuField; Layout.fillWidth: true; maximumLength: 64; enabled: productDialog.creating && !api.busy; selectByMouse: true; color: win.ink; placeholderText: "item_example"; validator: RegularExpressionValidator { regularExpression: /^[A-Za-z0-9_.:-]{1,64}$/ } }
                Text { text: "商品內容語言"; color: win.muted; font.pixelSize: 12 }
                ComboBox { id: localePicker; objectName: "productLocalePicker"; Layout.fillWidth: true; model: win.productLocaleLabels; enabled: !api.busy; onActivated: index => productDialog.switchLocale(index) }
                Text {
                    text: productDialog.editingLocale === "zh-TW" ? "繁體中文為預設內容。其他語言可稍後補齊，不影響商品上架。"
                        : productDialog.markedForRemoval ? "本語翻譯已標記移除；按「確認更新」後才會刪除。"
                        : productDialog.missingCurrent ? "此語尚無完整翻譯；未填寫不影響商品上架。"
                        : "切換語言會保留未儲存內容；所有變更將一次提交。"
                    textFormat: Text.PlainText; color: productDialog.missingCurrent || productDialog.markedForRemoval ? "#d4b681" : win.muted
                    font.pixelSize: 11; wrapMode: Text.WordWrap; Layout.fillWidth: true
                }
                Text { text: (productDialog.editingLocale === "zh-TW" ? "商品名稱" : "翻譯名稱") + "（最多 96 字元）"; textFormat: Text.PlainText; color: win.muted; font.pixelSize: 12 }
                TextField { id: nameField; objectName: "productNameField"; Layout.fillWidth: true; maximumLength: 192; color: win.ink; enabled: !api.busy; selectByMouse: true; onTextChanged: productDialog.recordLocaleDraft() }
                RowLayout {
                    Layout.fillWidth: true; spacing: 14
                    ColumnLayout { Layout.fillWidth: true; spacing: 6
                        Text { text: "類型"; color: win.muted; font.pixelSize: 12 }
                        ComboBox { id: kindField; Layout.fillWidth: true; model: ["theme", "skin", "effect", "item"]; enabled: productDialog.creating && !api.busy; onCurrentTextChanged: if (productDialog.creating) stackBox.checked = currentText === "item" }
                    }
                    ColumnLayout { Layout.fillWidth: true; spacing: 6
                        Text { text: "幣別"; color: win.muted; font.pixelSize: 12 }
                        ComboBox { id: currencyField; Layout.fillWidth: true; model: ["coins", "gems"]; enabled: productDialog.creating && !api.busy }
                    }
                    ColumnLayout { Layout.fillWidth: true; spacing: 6
                        Text { text: "單價（整數）"; color: win.muted; font.pixelSize: 12 }
                        TextField { id: priceField; Layout.fillWidth: true; text: "1"; maximumLength: 8; enabled: !api.busy; color: win.ink; selectByMouse: true; validator: IntValidator { bottom: 1; top: 10000000 } }
                    }
                }
                Text { text: (productDialog.editingLocale === "zh-TW" ? "用途說明" : "翻譯說明") + "（最多 4096 字元）"; textFormat: Text.PlainText; color: win.muted; font.pixelSize: 12 }
                TextArea { id: descriptionField; objectName: "productDescriptionField"; Layout.fillWidth: true; Layout.preferredHeight: 100; textFormat: TextEdit.PlainText; wrapMode: TextEdit.Wrap; selectByMouse: true; enabled: !api.busy; color: win.ink; onTextChanged: { if (text.length > 8192) text = text.substring(0, 8192); productDialog.recordLocaleDraft() } }
                RowLayout {
                    visible: productDialog.editingLocale !== "zh-TW"; Layout.fillWidth: true; spacing: 10
                    AdminButton { text: "移除本語翻譯"; destructive: true; enabled: !api.busy; onClicked: productDialog.removeTranslation() }
                    AdminButton { text: "還原此語內容"; enabled: !api.busy; onClicked: productDialog.restoreTranslation() }
                }
                Text { visible: !!productDialog.localizedError; text: productDialog.localizedError; textFormat: Text.PlainText; color: "#ffb6c5"; font.pixelSize: 11; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                RowLayout {
                    Layout.fillWidth: true
                    CheckBox { id: activeBox; text: "上架販售"; enabled: !api.busy; palette.windowText: win.ink }
                    CheckBox { id: stackBox; text: "可堆疊（依商品類型）"; enabled: false; palette.windowText: win.ink }
                }
                Rectangle {
                    Layout.fillWidth: true; implicitHeight: confirmText.implicitHeight + 24
                    radius: 7; color: "#253043"; border.color: "#4e5e73"
                    Text { id: confirmText; anchors.fill: parent; anchors.margins: 12; text: "確認後將一次送出商品與各語言變更，影響後續購買價格與可見狀態。未修改語言保持原值。逾時不會自動重送；請重新整理核對版本。"; textFormat: Text.PlainText; color: "#d2c9ad"; font.pixelSize: 11; wrapMode: Text.WordWrap }
                }
                Text { visible: !!api.error; text: api.error; textFormat: Text.PlainText; color: "#ffb6c5"; font.pixelSize: 11; wrapMode: Text.WordWrap; Layout.fillWidth: true }
            }
        }
        footer: Item {
            implicitHeight: 78
            RowLayout {
                anchors.fill: parent; anchors.margins: 20; spacing: 12
                Text { text: api.busy ? "提交中…" : "變更會記錄於操作稽核"; color: win.muted; font.pixelSize: 11; Layout.fillWidth: true }
                AdminButton { text: "取消"; enabled: !api.busy; onClicked: productDialog.close() }
                AdminButton {
                    text: productDialog.creating ? "確認建立" : "確認更新"; primary: true
                    enabled: api.authenticated && !api.busy && !api.mutationUncertain && productDialog.baseDraft.name.trim().length > 0 && priceField.acceptableInput && skuField.acceptableInput
                    onClicked: productDialog.submitProduct()
                }
            }
        }
    }
}
