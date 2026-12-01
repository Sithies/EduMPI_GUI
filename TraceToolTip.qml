import QtQuick
import QtQuick.Controls

// Tooltip of the trace window with fixed colours (light text on an opaque dark box), readable
// whatever the system colours are. Placed like the attached ToolTip: centred above its parent.
ToolTip {
    id: tip
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: -height - 3
    padding: 6

    contentItem: Text {
        text: tip.text
        font: tip.font
        color: "white"
        wrapMode: Text.Wrap
    }
    background: Rectangle {
        color: "#2b2b2b"
        border.color: "#888888"
        border.width: 1
        radius: 4
    }
}
