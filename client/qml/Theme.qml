pragma Singleton
import QtQuick

// Design tokens. Every screen reads colors / spacing / radii / elevation / type / motion from here.
QtObject {
    // Single source of truth for the displayed product name (provisional).
    readonly property string appName: "BlockClash"
    property bool reducedMotion: false

    // ---- color ----
    readonly property color bg: "#050819"
    readonly property color bgTop: "#0b1446"
    readonly property color panel: "#0e1538"
    readonly property color panelLight: "#1a2560"
    readonly property color glass: "#3a1a2a6e"          // translucent panel fill
    readonly property color glassBorder: "#5574a8ff"
    readonly property color glassHighlight: "#30ffffff"
    readonly property color card: "#c0121a48"
    readonly property color cardBorder: "#2c3a86"
    readonly property color neon: "#22e5ff"
    readonly property color neon2: "#ff3df0"
    readonly property color accent: "#ffd84a"
    readonly property color text: "#eef4ff"
    readonly property color textDim: "#a9b7de"
    readonly property color danger: "#ff4d6d"
    readonly property color good: "#3dff9a"
    readonly property color ally: "#3dff9a"
    readonly property color enemy: "#ff5fd2"

    // ---- spacing / radius / elevation ----
    readonly property int s1: 4
    readonly property int s2: 8
    readonly property int s3: 12
    readonly property int s4: 16
    readonly property int s5: 24
    readonly property int s6: 32
    readonly property int radius: 14
    readonly property int radiusSmall: 8
    readonly property int radiusLarge: 22
    readonly property var elevation: [0, 6, 14, 28]   // shadow blur per level

    // ---- type ----
    readonly property string font: Qt.application.font.family
    readonly property int fontCaption: 12
    readonly property int fontBody: 15
    readonly property int fontTitle: 22
    readonly property int fontHeadline: 34
    readonly property int fontDisplay: 60

    // ---- motion ----
    readonly property int fast: reducedMotion ? 0 : 120
    readonly property int normal: reducedMotion ? 0 : 220
    readonly property int slow: reducedMotion ? 0 : 420

    function effectColor(kind) {
        switch (kind) {
        case "gravity_up": return "#ff8a3d"
        case "gravity_down": return "#4da6ff"
        case "preview_hide": return "#b38cff"
        case "garbage_shield": return "#3dfff0"
        case "instant_garbage": return "#ff4d6d"
        case "hold_lock": return "#ffd84a"
        case "board_shake": return "#ff5fd2"
        case "asset_theme": return "#22e5ff"
        case "asset_skin": return "#ff3df0"
        case "asset_effect": return "#ffd84a"
        }
        return "#c9d4f2"
    }
    // Bundled asset registry (registryVersion 1) for catalog presentation IDs. IDs only, never URLs/paths;
    // unknown IDs or registry versions resolve to a generic icon.
    readonly property int assetRegistryVersion: 1
    readonly property var iconRegistry: ({
        "item_haste": "gravity_up", "item_slow": "gravity_down", "item_obscure": "preview_hide",
        "theme": "asset_theme", "skin": "asset_skin", "effect": "asset_effect", "item": "asset_item"
    })
    readonly property var materialRegistry: ({ "neon": "neon", "ocean": "crystal", "sunset": "pastel" })
    function iconFor(iconId, registryVersion) {
        if (registryVersion !== undefined && registryVersion > assetRegistryVersion) return "asset_item"
        return iconRegistry[iconId] || "asset_item"
    }
    function materialFor(materialId) { return materialRegistry[materialId] || "" }
    // effects a garbage shield can absorb
    function counterable(kind) { return kind === "instant_garbage" }
    function effectDescription(kind) {
        switch (kind) {
        case "gravity_up": return qsTr("下落速度加快")
        case "gravity_down": return qsTr("下落速度變慢")
        case "preview_hide": return qsTr("遮住「下一個」預覽")
        case "garbage_shield": return qsTr("抵擋送來的垃圾行")
        case "instant_garbage": return qsTr("立即產生垃圾行")
        case "hold_lock": return qsTr("暫時無法使用暫存")
        case "board_shake": return qsTr("盤面持續震動")
        }
        return ""
    }
    function effectLabel(kind) {
        switch (kind) {
        case "gravity_up": return qsTr("加速")
        case "gravity_down": return qsTr("減速")
        case "preview_hide": return qsTr("迷霧")
        case "garbage_shield": return qsTr("護盾")
        case "instant_garbage": return qsTr("重擊")
        case "hold_lock": return qsTr("封鎖")
        case "board_shake": return qsTr("震盪")
        }
        return kind
    }
}
