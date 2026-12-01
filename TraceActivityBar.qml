import QtQuick
import QtQuick.Layouts

// Information bar of the colour mode "activity at time (trace)" in TraceCores3D.qml and
// TraceCores2D.qml: cursor time and step, a hint on the state of the data, and the legend of
// the activity categories (labels and colours of the timeline).
Rectangle {
    id: bar

    property QtObject traceState: null
    // TraceSceneModel.state: "exact", "coarse" or "loading".
    property string sceneState: ""
    property bool grouped: false
    // When grouped: rank pairs in flight and how many of them are drawn.
    property int pairCount: 0
    property int shownPairs: 0
    // Hint for the coarse state ("" = no hint).
    property string coarseHint: qsTr("Choose a smaller step to see messages")

    Layout.fillWidth: true
    Layout.preferredHeight: activityBar.implicitHeight + 16
    Layout.minimumHeight: 50
    color: Qt.rgba(1, 1, 1, 0.05)
    border.color: "#aaaaaa"
    border.width: 1
    radius: 6

    function formatStep(ns) {
        if(ns >= 1e9) return qsTr("%1 s").arg(Number((ns / 1e9).toPrecision(3)))
        if(ns >= 1e6) return qsTr("%1 ms").arg(Number((ns / 1e6).toPrecision(3)))
        if(ns >= 1e3) return qsTr("%1 µs").arg(Number((ns / 1e3).toPrecision(3)))
        return qsTr("%1 ns").arg(Math.round(ns))
    }

    ColumnLayout {
        id: activityBar
        anchors.fill: parent
        anchors.margins: 8
        spacing: 4

        RowLayout {
            spacing: 16
            Text {
                text: bar.traceState
                      ? qsTr("Activity at t = %1 s (step %2)")
                            .arg((bar.traceState.cursorNs / 1e9).toFixed(6))
                            .arg(bar.formatStep(bar.traceState.stepNs))
                      : ""
                font.bold: true
                font.pixelSize: 14
                color: "white"
            }
            Text {
                text: bar.sceneState === "loading" ? qsTr("Loading details…")
                    : bar.sceneState === "coarse" ? bar.coarseHint
                    : bar.grouped && bar.pairCount > bar.shownPairs
                      ? qsTr("Showing the %1 busiest of %2 rank pairs – choose a smaller step")
                            .arg(bar.shownPairs).arg(bar.pairCount)
                    : bar.grouped ? qsTr("Messages grouped per rank pair – choose a smaller step")
                    : ""
                visible: text !== ""
                color: "#facc15"
                font.pixelSize: 13
            }
            Item { Layout.fillWidth: true }
        }

        Flow {
            Layout.fillWidth: true
            spacing: 14
            Repeater {
                model: [
                    { label: qsTr("Computation"), colour: "#c9ced3" },
                    { label: qsTr("P2P send"), colour: "#4caf50" },
                    { label: qsTr("P2P receive"), colour: "#d9534f" },
                    { label: qsTr("Collective"), colour: "#3b82f6" },
                    { label: qsTr("Other MPI"), colour: "#6b7280" },
                    { label: qsTr("Waiting (late sender)"), colour: "#e0b84a" },
                    { label: qsTr("Unknown / loading"), colour: "#e4e4e4" }
                ]
                delegate: Row {
                    required property var modelData
                    spacing: 4
                    Rectangle {
                        width: 18
                        height: 12
                        anchors.verticalCenter: parent.verticalCenter
                        color: modelData.colour
                        border.color: "#555555"
                        border.width: 1
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: modelData.label
                        color: "white"
                        font.pixelSize: 12
                    }
                }
            }
        }
    }
}
