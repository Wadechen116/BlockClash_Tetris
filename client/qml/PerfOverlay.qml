import QtQuick
import BlockClash

// Debug overlay (F3 or --perf): measured frame time p50/p99, input->simulation and input->screen (buffer swap) latency, first-use hitches.
Rectangle {
    width: col.implicitWidth + 20; height: col.implicitHeight + 16; radius: 8
    color: "#e0000000"; border.color: "#40ffffff"
    Column {
        id: col; x: 10; y: 8; spacing: 2
        Text { color: "#9fffb0"; font.family: "Consolas"; font.pixelSize: 12
            text: "frame p50 " + PerfStats.frameP50.toFixed(1) + " ms  p99 " + PerfStats.frameP99.toFixed(1) + " ms" }
        Text { color: "#9fffb0"; font.family: "Consolas"; font.pixelSize: 12
            text: "input→simulation p50 " + PerfStats.inputP50.toFixed(1) + " ms  p99 " + PerfStats.inputP99.toFixed(1) + " ms  (n=" + PerfStats.inputSamples + ")" }
        Text { color: "#9fffb0"; font.family: "Consolas"; font.pixelSize: 12
            text: "input→buffer swap (not display) p50 " + PerfStats.screenP50.toFixed(1) + " ms  p99 " + PerfStats.screenP99.toFixed(1) + " ms  (n=" + PerfStats.screenSamples + ")" }
        Repeater { model: PerfStats.hitches
            delegate: Text { required property string modelData; color: "#ffd38a"; font.pixelSize: 12; text: modelData } }
    }
}
