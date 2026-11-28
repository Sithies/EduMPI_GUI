import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import GUI_Cluster 1.0

// Time bar of the trace window (instead of Bottom_Bar): moves the shared time cursor t of
// traceState (window [t, t + step), cut off at the trace end) for all trace views.
// - controls: start / previous event / step back / play / step forward / next event / end,
//   step 1 s … 1 µs, steps per second, events of the selected rank only, view follows t;
// - whole run: overview with the timeline's view (drag the frame to move it) and t (click or
//   drag elsewhere to move t);
// - magnifier around t: per column how many ranks are in which state, the step grid and the
//   selected rank's row on top; click (snapped to the nearest event) or drag to move t, wheel
//   to zoom.
// Keys: Space play/pause, ←/→ step, Shift+←/→ event, Home/End.
// Uses trace-only types: loaded by Trace_Analysis.qml only when the window has a timeline.
Rectangle {
    id: time_bar
    color: "#4d4d4d"

    property var model: null
    property QtObject traceState: null
    // No timeline view is shown: the bar loads the detail of the cursor window itself.
    property bool loadCursorDetail: false
    readonly property alias controller: ctl

    readonly property real lengthNs: model ? model.traceLengthNs : 0
    readonly property real cursorNs: traceState ? traceState.cursorNs : 0
    readonly property real stepNs: traceState ? traceState.stepNs : 1e7
    readonly property bool playing: traceState ? traceState.playing : false

    // Magnifier: steps shown before and after t.
    property int lupeSteps: 40
    readonly property int lupeBefore: Math.round(lupeSteps / 4)

    readonly property var stepChoices: [
        {ns: 1e9, label: "1 s"}, {ns: 1e8, label: "100 ms"}, {ns: 1e7, label: "10 ms"},
        {ns: 1e6, label: "1 ms"}, {ns: 1e5, label: "100 µs"}, {ns: 1e4, label: "10 µs"},
        {ns: 1e3, label: "1 µs"}
    ]

    function unitLabel(ns) {
        var a = Math.abs(ns)
        if (a >= 1e9) return (ns / 1e9).toFixed(a >= 1e10 ? 1 : 2) + " s"
        if (a >= 1e6) return (ns / 1e6).toFixed(a >= 1e7 ? 0 : 1) + " ms"
        if (a >= 1e3) return (ns / 1e3).toFixed(a >= 1e4 ? 0 : 1) + " µs"
        return Math.round(ns) + " ns"
    }
    // Seconds with as many decimals as the step resolves, grouped by three.
    function formatSeconds(ns) {
        var decimals = Math.max(0, Math.min(9, 9 - Math.floor(Math.log10(Math.max(1, stepNs)))))
        var s = (ns / 1e9).toFixed(decimals)
        var dot = s.indexOf(".")
        if (dot < 0)
            return s + " s"
        var frac = s.substring(dot + 1).replace(/(\d{3})(?=\d)/g, "$1 ")
        return s.substring(0, dot) + "." + frac + " s"
    }

    TraceCursorController {
        id: ctl
        state: time_bar.traceState
        model: time_bar.model
        loadCursorDetail: time_bar.loadCursorDetail
        followView: follow_box.checked
        eventRank: rank_only_box.checked && time_bar.traceState ? time_bar.traceState.selectedRank : -1
    }

    // Space / arrows / Home / End anywhere in the window (text fields keep their own keys).
    Shortcut { sequence: "Space"; onActivated: ctl.togglePlay() }
    Shortcut { sequence: "Right"; onActivated: ctl.stepForward() }
    Shortcut { sequence: "Left"; onActivated: ctl.stepBack() }
    Shortcut { sequence: "Shift+Right"; onActivated: ctl.nextEvent() }
    Shortcut { sequence: "Shift+Left"; onActivated: ctl.previousEvent() }
    Shortcut { sequence: "Home"; onActivated: ctl.toStart() }
    Shortcut { sequence: "End"; onActivated: ctl.toEnd() }

    component BarButton: Rectangle {
        id: btn
        property string label: ""
        property string tip: ""
        property bool accent: false
        signal clicked()
        implicitWidth: Math.max(30, btn_text.implicitWidth + 14)
        implicitHeight: 24
        radius: 4
        opacity: enabled ? 1 : 0.35
        color: btn_mouse.pressed ? "#2b2b2b" : (btn_mouse.containsMouse ? "#666666" : (accent ? "#2f5d2f" : "#3a3a3a"))
        border.color: accent ? "#00FF00" : "#5c5c5c"
        Text {
            id: btn_text
            anchors.centerIn: parent
            text: btn.label
            color: "#00FF00"
            font.pixelSize: 14
        }
        MouseArea {
            id: btn_mouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: btn.clicked()
        }
        ToolTip.visible: btn_mouse.containsMouse && tip !== ""
        ToolTip.delay: 500
        ToolTip.text: tip
    }


    // Explanation of the time bar, opened with the i button (above the bar).
    Popup {
        id: help_popup
        parent: time_bar
        width: Math.min(640, time_bar.width - 12)
        x: time_bar.width - width - 6
        y: -height - 6
        padding: 14
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
        background: Rectangle { color: "#2b2b2b"; radius: 6; border.color: "#00FF00" }
        contentItem: Text {
            width: help_popup.availableWidth
            wrapMode: Text.Wrap
            color: "white"
            textFormat: Text.RichText
            font.pixelSize: 13
            text: qsTr("<b style='color:#00FF00'>Time bar</b> – sets the time <b>t</b> all trace views show "
                       + "(red line). They show the window <b>[t, t + step)</b> (green), cut off at the end of the trace.<br><br>"
                       + "<b>⏮ ◆‹ ‹ ▶ › ›◆ ⏭</b> start · previous event · step back · play · step forward · next event · last window. "
                       + "An event is the start or end of an MPI call; the end of a receive is the arrival of its message.<br>"
                       + "<b>Step</b> length of the window and of one step (1 s … 1 µs).<br>"
                       + "<b>Speed</b> steps per real second while playing – not seconds of the trace. "
                       + "Example: step 10 ms, speed 5 → 50 ms of the trace per second.<br>"
                       + "<b>Events of rank N</b> jumps only to events of the rank selected in the timeline.<br>"
                       + "<b>View follows</b> the timeline turns the page when the window leaves it.<br>"
                       + "<b>t = …</b> click and type a time in seconds, Enter.<br><br>"
                       + "<b>Thin strip</b> the whole run; the frame is the timeline's view – drag it to move the view, "
                       + "click or drag elsewhere to move t.<br>"
                       + "<b>Wide strip</b> magnifier around t: per column how many ranks are in which state "
                       + "(green send, red receive, yellow wait, blue collective, grey compute), the selected rank on top, "
                       + "thin lines every step. Click: t to the nearest event · drag: move t · wheel: zoom. "
                       + "\u201ccoarse\u201d: details not loaded yet.<br>"
                       + "<b>Timeline</b> click a bar: t to its start · drag the red line or its knob: move t.<br><br>"
                       + "<b>Keys</b> Space play/pause · ←/→ step · Shift+←/→ event · Home/End.<br>"
                       + "While playing, \u201cLoading details…\u201d means playback waits for the data of the next window.")
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: 6
        anchors.rightMargin: 6
        anchors.topMargin: 3
        anchors.bottomMargin: 4
        spacing: 3

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 26
            spacing: 4

            BarButton { label: "⏮"; tip: qsTr("To the start (Home)"); enabled: !ctl.atStart; onClicked: ctl.toStart() }
            BarButton { label: "◆‹"; tip: qsTr("Previous event (Shift+←)"); enabled: !ctl.atStart; onClicked: ctl.previousEvent() }
            BarButton { label: "‹"; tip: qsTr("Step back (←)"); enabled: !ctl.atStart; onClicked: ctl.stepBack() }
            BarButton {
                label: time_bar.playing ? "❚❚" : "▶"
                accent: time_bar.playing
                tip: time_bar.playing ? qsTr("Pause (Space)") : qsTr("Play (Space)")
                implicitWidth: 40
                onClicked: ctl.togglePlay()
            }
            BarButton { label: "›"; tip: qsTr("Step forward (→)"); enabled: !ctl.atEnd; onClicked: ctl.stepForward() }
            BarButton { label: "›◆"; tip: qsTr("Next event (Shift+→): start or end of an MPI call, also a message's arrival"); enabled: !ctl.atEnd; onClicked: ctl.nextEvent() }
            BarButton { label: "⏭"; tip: qsTr("To the last window (End)"); enabled: !ctl.atEnd; onClicked: ctl.toEnd() }

            Text {
                text: qsTr("Step")
                color: "white"
                Layout.leftMargin: 8
                HoverHandler { id: step_label_hover }
                ToolTip.visible: step_label_hover.hovered
                ToolTip.delay: 300
                ToolTip.text: qsTr("Window length: the views show [t, t + step); › moves t by one step")
            }
            ComboBox {
                id: step_box
                Layout.preferredWidth: 92
                Layout.preferredHeight: 24
                model: time_bar.stepChoices.map(function(c){ return c.label })
                currentIndex: {
                    for (var i = 0; i < time_bar.stepChoices.length; ++i)
                        if (time_bar.stepChoices[i].ns === time_bar.stepNs)
                            return i
                    return -1
                }
                displayText: currentIndex >= 0 ? currentText : time_bar.unitLabel(time_bar.stepNs)
                onActivated: (index) => {
                    if (time_bar.traceState)
                        time_bar.traceState.stepNs = time_bar.stepChoices[index].ns
                }
                ToolTip.visible: hovered
                ToolTip.delay: 500
                ToolTip.text: qsTr("Length of the window [t, t + step) the views show")
            }
            Text {
                text: qsTr("Speed")
                color: "white"
                Layout.leftMargin: 8
                HoverHandler { id: speed_label_hover }
                ToolTip.visible: speed_label_hover.hovered
                ToolTip.delay: 300
                ToolTip.text: qsTr("Playback: steps per real second (not seconds of the trace)")
            }
            SpinBox {
                id: speed_box
                Layout.preferredWidth: 96
                Layout.preferredHeight: 24
                from: 1
                to: 60
                editable: true
                value: time_bar.traceState ? time_bar.traceState.stepsPerSecond : 5
                onValueModified: if (time_bar.traceState) time_bar.traceState.stepsPerSecond = value
                ToolTip.visible: hovered
                ToolTip.delay: 500
                ToolTip.text: qsTr("Steps per second while playing: %1 × %2 = %3 of the trace per real second")
                              .arg(value).arg(time_bar.unitLabel(time_bar.stepNs))
                              .arg(time_bar.unitLabel(value * time_bar.stepNs))
            }
            Text {
                text: qsTr("steps/s")
                color: "white"
            }
            Text {
                // What playback covers per real second, e.g. "= 50 ms/s".
                text: "= " + time_bar.unitLabel(speed_box.value * time_bar.stepNs) + qsTr(" per s")
                color: "#9ca3af"
                font.pixelSize: 11
            }

            CheckBox {
                id: rank_only_box
                enabled: time_bar.traceState && time_bar.traceState.selectedRank >= 0
                text: enabled ? qsTr("Events of rank %1").arg(time_bar.traceState.selectedRank) : qsTr("Events of selected rank")
                checked: false
                palette.windowText: "white"
                Layout.leftMargin: 6
            }
            CheckBox {
                id: follow_box
                text: qsTr("View follows")
                checked: true
                palette.windowText: "white"
                ToolTip.visible: hovered
                ToolTip.delay: 500
                ToolTip.text: qsTr("The timeline view turns the page when the window leaves it")
            }

            Item { Layout.fillWidth: true }

            // Waiting for data / coarse data.
            Text {
                id: status_text
                color: "#ffd166"
                visible: text !== ""
                elide: Text.ElideRight
                Layout.maximumWidth: 260
                text: {
                    ctl.waiting; ctl.atEnd // re-evaluate on cursor moves / waits
                    if (ctl.waiting)
                        return time_bar.model && time_bar.model.loadingDetail
                                ? qsTr("Loading details… %1 %").arg(time_bar.model.detailProgress)
                                : qsTr("Loading details…")
                    if (time_bar.model && time_bar.model.detailOverBudget && ctl.coarse())
                        return qsTr("Too dense to load: overview only")
                    return ""
                }
            }

            // t, editable: click, type seconds and press Enter (Esc cancels).
            Rectangle {
                Layout.preferredWidth: 178
                Layout.preferredHeight: 24
                radius: 3
                color: "#333333"
                border.color: t_input.activeFocus ? "#00FF00" : "#5c5c5c"
                TextInput {
                    id: t_input
                    anchors.fill: parent
                    anchors.leftMargin: 6
                    anchors.rightMargin: 6
                    verticalAlignment: TextInput.AlignVCenter
                    horizontalAlignment: TextInput.AlignRight
                    clip: true
                    color: "#00FF00"
                    selectionColor: "#2f5d2f"
                    font.family: "Menlo"
                    font.pixelSize: 12
                    selectByMouse: true
                    // Shown only while editing; the label below shows t otherwise.
                    opacity: activeFocus ? 1 : 0
                    onActiveFocusChanged: if (activeFocus) { text = (time_bar.cursorNs / 1e9).toString(); selectAll() }
                    onAccepted: {
                        var s = parseFloat(text.replace(",", ".").replace(/[^0-9.eE+-]/g, ""))
                        if (!isNaN(s))
                            ctl.seek(Math.round(s * 1e9))
                        focus = false
                    }
                    Keys.onEscapePressed: focus = false
                }
                Text {
                    visible: !t_input.activeFocus
                    anchors.fill: parent
                    anchors.leftMargin: 6
                    anchors.rightMargin: 6
                    verticalAlignment: Text.AlignVCenter
                    horizontalAlignment: Text.AlignRight
                    elide: Text.ElideLeft
                    color: "#00FF00"
                    font.family: "Menlo"
                    font.pixelSize: 12
                    text: "t = " + time_bar.formatSeconds(time_bar.cursorNs)
                }
                HoverHandler { id: t_hover; cursorShape: Qt.IBeamCursor }
                ToolTip.visible: t_hover.hovered && !t_input.activeFocus
                ToolTip.delay: 500
                ToolTip.text: qsTr("Window %1 – %2 · click to type a time in seconds")
                              .arg(time_bar.formatSeconds(time_bar.cursorNs))
                              .arg(time_bar.formatSeconds(Math.min(time_bar.lengthNs, time_bar.cursorNs + time_bar.stepNs)))
            }
            BarButton {
                id: info_button
                label: "i"
                tip: qsTr("How the time bar works")
                accent: help_popup.opened
                onClicked: help_popup.opened ? help_popup.close() : help_popup.open()
            }
        }

        // Whole run.
        TraceRunStripItem {
            id: run_strip
            Layout.fillWidth: true
            Layout.preferredHeight: 16
            model: time_bar.model
            viewStartNs: time_bar.traceState ? time_bar.traceState.viewStartNs : 0
            viewEndNs: time_bar.traceState ? time_bar.traceState.viewEndNs : 0
            cursorNs: time_bar.cursorNs
            cursorWidthNs: time_bar.stepNs
            onSeekRequested: (ns) => ctl.seek(ns)
            onViewMoved: (startNs, endNs) => {
                if (!time_bar.traceState)
                    return
                if (time_bar.loadCursorDetail) {
                    time_bar.traceState.viewStartNs = startNs
                    time_bar.traceState.viewEndNs = endNs
                }
                time_bar.traceState.viewRequested(startNs, endNs)
            }
            ToolTip.visible: hoverNs >= 0
            ToolTip.text: time_bar.formatSeconds(hoverNs) + qsTr(" · click: t here · drag the frame: move the view")
            ToolTip.delay: 300
        }

        // Magnifier around t.
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            TraceLupeItem {
                id: lupe
                anchors.fill: parent
                readonly property var range: {
                    var len = time_bar.lengthNs, step = Math.max(1, time_bar.stepNs)
                    var span = Math.max(1000, step * time_bar.lupeSteps)
                    var from = Math.max(0, Math.min(time_bar.cursorNs, Math.max(0, len - 1)) - step * time_bar.lupeBefore)
                    if (len > 0 && span < len)
                        from = Math.min(from, len - span)
                    else
                        from = 0
                    return {from: Math.round(from), to: Math.round(from + span)}
                }
                model: time_bar.model
                fromNs: range.from
                toNs: range.to
                cursorNs: time_bar.cursorNs
                cursorWidthNs: time_bar.stepNs
                selectedRank: time_bar.traceState ? time_bar.traceState.selectedRank : -1
                onSeekRequested: (ns) => ctl.seek(ns)
                onZoomRequested: (steps) => {
                    var n = time_bar.lupeSteps
                    for (var i = 0; i < Math.abs(steps); ++i)
                        n = steps > 0 ? Math.round(n / 1.5) : Math.round(n * 1.5)
                    time_bar.lupeSteps = Math.max(8, Math.min(2000, n))
                }
            }
            // Range labels and data quality over the magnifier's corners.
            Text {
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                anchors.margins: 2
                color: "#111827"
                font.pixelSize: 10
                text: time_bar.formatSeconds(lupe.fromNs)
            }
            Text {
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.margins: 2
                color: "#111827"
                font.pixelSize: 10
                text: (lupe.exact ? "" : qsTr("coarse · ")) + time_bar.formatSeconds(lupe.toNs)
            }
            Text {
                visible: lupe.hoverNs >= 0
                x: Math.min(parent.width - width - 2, Math.max(2, lupe.xOf(lupe.hoverNs) + 4))
                anchors.top: parent.top
                anchors.topMargin: 1
                color: "#111827"
                font.pixelSize: 10
                text: time_bar.formatSeconds(lupe.hoverNs)
            }
            ToolTip.visible: false
        }
    }
}
