import QtQuick
import BlockClash

// Shader backdrop (compiled .qsb, runs on Vulkan/Metal/D3D/GL). Time is frozen with reduced motion.
ShaderEffect {
    id: fx
    property real time: 0
    property real danger: 0
    property real aspect: width / Math.max(1, height)
    fragmentShader: "qrc:/shaders/background.frag.qsb"
    NumberAnimation on time { from: 0; to: 1000; duration: 1000000; loops: Animation.Infinite; running: !Theme.reducedMotion }
    Behavior on danger { NumberAnimation { duration: 600 } }
}
