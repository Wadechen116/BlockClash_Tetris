import QtQuick
import QtQuick.Particles
import QtQuick.Controls
import QtCore
import BlockClash

ApplicationWindow {
    id: win
    width: 1100; height: 760
    minimumWidth: 320; minimumHeight: 480
    visible: true
    title: Theme.appName
    color: Theme.bg

    // --mobile=1: desktop captures of the phone layout only
    readonly property bool mobile: Qt.platform.os === "android" || Qt.platform.os === "ios" || argValue("mobile") !== ""
    readonly property bool portrait: height > width
    property bool showTouch: mobile || prefs.forceTouch || argValue("forcetouch") !== ""
    // colorblind mode overrides any equipped shop theme
    readonly property string boardTheme: prefs.colorblind ? "colorblind" : (net.profile.theme && Theme.materialFor(net.profile.theme) ? Theme.materialFor(net.profile.theme) : prefs.theme)

    Settings {
        id: prefs; category: "ui"
        property bool forceTouch: false
        property string theme: "neon"
        property int cpuDifficulty: 1
        property bool colorblind: false
        property bool tutorialSeen: false
        property bool reducedMotion: false
        // touch layout (persisted): scale 0.7..1.3, vertical offset px, opacity, hard-drop guard
        property real touchScale: 1.0
        property int touchOffset: 0
        property real touchOpacity: 0.9
        property int hardDropGuard: 1      // 0 off, 1 short hold, 2 swipe down
        property int hardDropHoldMs: 120
        property bool lowEffects: false
    }
    property bool perfVisible: argValue("perf") !== "" || Qt.application.arguments.indexOf("--perf") >= 0

    Binding { target: Theme; property: "reducedMotion"; value: prefs.reducedMotion || prefs.lowEffects }
    KeyInput { id: keys }
    NetClient { id: net }
    Feedback { id: fx }          // haptics
    AudioManager { id: audio; intensity: game.running ? Math.min(1, Math.max(0, (game.me.stackHeight - 6) / 10)) : 0; dangerLoop: game.dangerLoop }
    P2PSession { id: p2p; localName: net.playerName }
    NestClient { id: nest; net: net; p2p: p2p }
    P2PTicketFlow { id: p2pFlow; net: net; p2p: p2p; nest: nest }
    GameSession {
        id: game; keys: keys; net: net; p2p: p2p
        // started can fire from the window's Component.onCompleted (CLI --autostart) before the
        // StackView has created initialItem; then defer instead of silently staying on the menu.
        property int goGameRetries: 0
        function goGame() {
            if (!stack.currentItem) {
                if (goGameRetries++ < 100) Qt.callLater(goGame)
                else console.warn("goGame: StackView never became ready")
                return
            }
            goGameRetries = 0
            if (stack.currentItem.objectName !== "game") stack.replace(null, gameScreen)
        }
        onFinished: { stack.push(resultsScreen); audio.duck(1500) }
        onSettlementReady: (payload) => nest.settle(payload)
        onSound: (name) => audio.play(name)
        onStarted: { goGame(); audio.playGameMusic() }
        onHaptic: (ms) => fx.vibrate(ms)
    }

    Connections {
        target: net
        function onErrorOccurred(code, message) { toast.show(message) }
        function onRateLimited() { toast.show(qsTr("操作太頻繁，請稍候")) }
        function onLoadoutUnavailable(msg) { loadoutRetry.visible = true }
        function onSessionReplaced() { toast.show(qsTr("此帳號已在其他裝置登入，本機已中斷連線")); if (game.mode === GameSession.Online) win.goMenu() }
        function onItemRejected(reason) {
            const m = { cooldown: qsTr("道具冷卻中"), no_uses_left: qsTr("道具已用完"), no_such_slot: qsTr("沒有這個道具欄位"),
                        bad_target: qsTr("目標無效"), not_alive: qsTr("已出局，無法使用道具"), stale_frame: qsTr("網路延遲過大，道具未生效") }
            toast.show(m[reason] || qsTr("道具使用被拒絕")); audio.play("ui.error")
        }
    }

    StackView {
        id: stack
        anchors.fill: parent
        initialItem: menuScreen
        background: Backdrop { danger: game.running && game.me.danger ? 1 : 0 }
        // smooth screen transitions (instant with reduced motion)
        pushEnter: Transition { ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.normal; easing.type: Easing.OutCubic }
            NumberAnimation { property: "x"; from: 40; to: 0; duration: Theme.normal; easing.type: Easing.OutCubic } } }
        pushExit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Theme.normal } }
        popEnter: Transition { ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.normal; easing.type: Easing.OutCubic }
            NumberAnimation { property: "x"; from: -40; to: 0; duration: Theme.normal; easing.type: Easing.OutCubic } } }
        popExit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Theme.normal } }
        replaceEnter: Transition { ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.slow; easing.type: Easing.OutCubic }
            NumberAnimation { property: "scale"; from: 1.04; to: 1; duration: Theme.slow; easing.type: Easing.OutCubic } } }
        replaceExit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Theme.normal } }
    }

    Component { id: menuScreen; MenuScreen {} }
    Component { id: gameScreen; GameScreen {} }
    Component { id: queueScreen; QueueScreen {} }
    Component { id: shopScreen; ShopScreen {} }
    Component { id: p2pScreen; P2PScreen {} }
    Component { id: settingsScreen; SettingsScreen {} }
    Component { id: resultsScreen; ResultsScreen {} }
    Component { id: tutorialScreen; TutorialScreen {} }

    // Smoke-test hooks: --autostart=solo|cpu, --screen=queue|shop|p2p|settings|tutorial, --grab=<file.png>, --portrait
    function argValue(name) {
        const a = Qt.application.arguments
        for (let i = 0; i < a.length; ++i) if (a[i].startsWith("--" + name + "=")) return a[i].substring(name.length + 3)
        return a.indexOf("--" + name) >= 0 ? "1" : ""
    }
    Component.onCompleted: {
        if (argValue("portrait")) { width = 400; height = 780 }
        // screenshot capture larger than the desktop: frameless windows are not clamped to the screen size
        if (argValue("grab")) { flags = Qt.FramelessWindowHint | Qt.Window | Qt.WindowDoesNotAcceptFocus | Qt.WindowTransparentForInput; x = 0; y = 0 }   // captures ignore real keyboard/mouse
        const sz = argValue("size")
        if (sz.indexOf("x") > 0) { width = parseInt(sz.split("x")[0]); height = parseInt(sz.split("x")[1]) }
        const demo = argValue("demo")
        const auto = argValue("autostart"), scr = argValue("screen")
        if (auto === "solo") game.startSolo()
        else if (auto === "cpu") game.startVsCpu(3)
        else if (demo) game.startDemo(parseInt(demo) || 1)
        if (argValue("autopilot") !== "" || Qt.application.arguments.indexOf("--autopilot") >= 0) game.setAutoPilot(true)
        if (auto === "sprint") game.startSprint()
        else if (auto === "ultra") game.startUltra()
        else if (scr) open(scr)
        if (argValue("p2pflow")) p2pFlow.previewForScreenshot(argValue("p2pflow"))   // grab only: choose|failed
        else if (!prefs.tutorialSeen && !argValue("grab")) open("tutorial")
        if (!auto && !demo) audio.playMenuMusic()
        if (argValue("grab")) grabTimer.start()
        if (argValue("quitafter")) quitTimer.start()
    }
    Timer {
        id: grabTimer; interval: Math.round(parseFloat(win.argValue("grabafter")) * 1000) || 2500
        // grab at device pixels (e.g. 393x851 logical @2.748 = 1080x2340)
        onTriggered: if (!stack.grabToImage(r => { r.saveToFile(win.argValue("grab")); Qt.quit() },
                                            win.argValue("grabsize").indexOf("x") > 0
                                                ? Qt.size(parseInt(win.argValue("grabsize").split("x")[0]), parseInt(win.argValue("grabsize").split("x")[1]))
                                                : Qt.size(Math.round(stack.width * Screen.devicePixelRatio), Math.round(stack.height * Screen.devicePixelRatio)))) Qt.quit()
    }
    Timer { id: quitTimer; interval: parseInt(win.argValue("quitafter")) * 1000 || 5000; onTriggered: Qt.quit() }

    function goMenu() { game.quit(); stack.replace(null, menuScreen); audio.playMenuMusic() }
    function open(name, props) {
        const map = { queue: queueScreen, shop: shopScreen, p2p: p2pScreen, settings: settingsScreen, tutorial: tutorialScreen }
        if (map[name]) stack.push(map[name], props || {})
    }

    Rectangle {
        id: toast
        property alias text: toastText.text
        function show(t) { text = t; opacity = 1; toastTimer.restart() }
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom; anchors.bottomMargin: 30
        width: Math.min(parent.width - 40, toastText.implicitWidth + 40); height: 44
        radius: 22; color: "#e0101838"; border.color: Theme.neon2
        opacity: 0; visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 200 } }
        Text { id: toastText; anchors.centerIn: parent; color: Theme.text; font.pixelSize: 15; wrapMode: Text.Wrap; width: parent.width - 20; horizontalAlignment: Text.AlignHCenter }
        Timer { id: toastTimer; interval: 3000; onTriggered: toast.opacity = 0 }
    }
    PerfOverlay { visible: win.perfVisible; x: 8; y: win.height - height - 8; z: 1000 }

    // warm-up: instantiate particle system / canvas icons once at startup (almost transparent, 1.5 s)
    // so the first in-game line clear does not pay pipeline/creation cost; first real uses are still logged.
    Loader {
        id: warm; active: true; z: -1; width: 4; height: 4; opacity: 0.01
        sourceComponent: Item {
            ParticleSystem { id: wps }
            Emitter { system: wps; emitRate: 30; lifeSpan: 200; size: 2 }
            ItemParticle { system: wps; delegate: Rectangle { width: 2; height: 2 } }
            EffectIcon { width: 4; height: 4; kind: "garbage_shield" }
        }
        Timer { running: true; interval: 1500; onTriggered: warm.active = false }
    }
    // loadout_unavailable (retryable): offer one-click requeue with the same settings
    ConfirmDialog {
        id: loadoutRetry; z: 900
        title: qsTr("無法建立道具配置")
        message: qsTr("伺服器暫時無法準備你的道具，配對已取消。要重新排隊嗎？")
        confirmText: qsTr("重新排隊")
        onConfirmed: net.requeue()
    }
}
