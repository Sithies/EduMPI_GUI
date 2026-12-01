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
    readonly property bool loading: model ? model.loadingDetail : false

    // Height the user dragged the bar to (top edge), remembered across runs.
    readonly property int minBarHeight: 120
    readonly property int maxBarHeight: 420
    property int barHeight: minBarHeight
    Component.onCompleted: barHeight = Math.max(minBarHeight, Math.min(maxBarHeight, ctl.savedBarHeight(minBarHeight)))
    // Strip heights: the run strip takes a third of the room below the controls.
    readonly property real stripRoom: Math.max(40, barHeight - 26 - 12 - 14)
    readonly property real runHeight: Math.max(16, Math.round(stripRoom * 0.32))

    // Magnifier: steps shown, centred on the cursor window, plus the user's pan offset (look
    // before / after without moving t). Back to centred on steps, jumps, playback and when t
    // leaves the shown range.
    property int lupeSteps: 40
    // Start of the magnifier while the user has moved it (-1: centred on t, follows t).
    property real lupePinnedFrom: -1
    readonly property bool lupeCentered: lupePinnedFrom < 0
    readonly property real lupeSpan: Math.max(1000, Math.max(1, stepNs) * lupeSteps)

    function clampLupeFrom(from) {
        var len = lengthNs
        return Math.round(len > 0 && lupeSpan < len ? Math.max(0, Math.min(from, len - lupeSpan)) : 0)
    }
    function lupeRange() {
        var from
        if (lupePinnedFrom >= 0) {
            from = clampLupeFrom(lupePinnedFrom)
        } else {
            var len = lengthNs, step = Math.max(1, stepNs)
            var t = Math.min(cursorNs, Math.max(0, len - 1))
            // The cursor window [t, t + step) in the middle.
            from = clampLupeFrom(t + Math.min(step, Math.max(1, len - t)) / 2 - lupeSpan / 2)
        }
        return {from: from, to: from + lupeSpan}
    }
    function panLupe(deltaNs) {
        lupePinnedFrom = clampLupeFrom(lupe.fromNs + deltaNs)
    }
    function centerLupe() { lupePinnedFrom = -1 }
    function centerAll() {
        centerLupe()
        run_strip.centerOn(cursorNs)
    }

    readonly property var stepChoices: [
        {ns: 1e9, label: "1 s"}, {ns: 1e8, label: "100 ms"}, {ns: 1e7, label: "10 ms"},
        {ns: 1e6, label: "1 ms"}, {ns: 1e5, label: "100 µs"}, {ns: 1e4, label: "10 µs"},
        {ns: 1e3, label: "1 µs"}
    ]

    function unitLabel(ns) {
        var a = Math.abs(ns)
        if (a >= 3600e9) return (ns / 3600e9).toFixed(1) + " h"
        if (a >= 120e9) return Math.round(ns / 60e9) + " min"
        if (a >= 1e9) return (ns / 1e9).toFixed(a >= 1e10 ? 1 : 2) + " s"
        if (a >= 1e6) return (ns / 1e6).toFixed(a >= 1e7 ? 0 : 1) + " ms"
        if (a >= 1e3) return (ns / 1e3).toFixed(a >= 1e4 ? 0 : 1) + " µs"
        return Math.round(ns) + " ns"
    }
    // Range a – b in the unit of b, with as many decimals as the span needs
    // (e.g. "0 – 60 s", "40.90 – 41.00 ms").
    function formatRange(a, b) {
        var unit = 1e9, name = "s"
        if (b < 1e6) { unit = 1e3; name = "µs" }
        else if (b < 1e9) { unit = 1e6; name = "ms" }
        var span = Math.max(1e-9, (b - a) / unit)
        var d = Math.max(0, Math.min(9, 1 - Math.floor(Math.log10(span))))
        return (a / unit).toFixed(d) + "–" + (b / unit).toFixed(d) + " " + name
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
        // Load the magnifier's part before t too.
        lookBeforeNs: time_bar.lupeSpan / 2
        eventRank: rank_only_box.checked && time_bar.traceState ? time_bar.traceState.selectedRank : -1
    }

    Connections {
        target: ctl
        function onNavigated() { time_bar.centerLupe() }
    }
    // t moved elsewhere (timeline click, run strip) out of the shifted magnifier: centre again.
    onCursorNsChanged: {
        if (!lupeCentered && (cursorNs < lupe.fromNs || cursorNs >= lupe.toNs))
            centerLupe()
    }
    onStepNsChanged: centerLupe()

    // Space / arrows / Home / End anywhere in the window (text fields keep their own keys).
    Shortcut { sequence: "Space"; onActivated: ctl.togglePlay() }
    Shortcut { sequence: "Right"; onActivated: ctl.stepForward() }
    Shortcut { sequence: "Left"; onActivated: ctl.stepBack() }
    Shortcut { sequence: "Shift+Right"; onActivated: ctl.nextEvent() }
    Shortcut { sequence: "Shift+Left"; onActivated: ctl.previousEvent() }
    Shortcut { sequence: "Home"; onActivated: ctl.toStart() }
    Shortcut { sequence: "End"; onActivated: ctl.toEnd() }

    // Turning arc (loading).
    component Spinner: Item {
        id: spin
        property int size: 14
        property color color: "#00FF00"
        width: size
        height: size
        Canvas {
            id: arc
            anchors.fill: parent
            onPaint: {
                var c = getContext("2d")
                c.reset()
                c.lineWidth = Math.max(1.5, spin.size / 7)
                c.strokeStyle = spin.color
                c.lineCap = "round"
                c.beginPath()
                c.arc(width / 2, height / 2, width / 2 - c.lineWidth, 0, Math.PI * 1.5)
                c.stroke()
            }
            RotationAnimator on rotation {
                running: spin.visible
                from: 0
                to: 360
                duration: 900
                loops: Animation.Infinite
            }
        }
    }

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
        TraceToolTip {
            visible: btn_mouse.containsMouse && btn.tip !== ""
            delay: 500
            text: btn.tip
        }
    }


    component Tag: Rectangle {
        property alias text: tag_text.text
        width: tag_text.implicitWidth + 6
        height: Math.min(14, parent.height)
        radius: 3
        color: "#cc111827"
        Text {
            id: tag_text
            anchors.centerIn: parent
            color: "white"
            font.pixelSize: 9
        }
    }

    // Edge marks of a strip showing [fromNs, toNs) of the run: where it goes on, a fading edge
    // with ◀ / ▶ and how much lies beyond; where the run starts / ends, a hard line with
    // "Start" / "End" (endX = x of the end, beyond it the strip is grey).
    component EdgeMarks: Item {
        id: marks
        property real fromNs: 0
        property real toNs: 0
        property real endX: width
        readonly property bool moreLeft: fromNs > 0
        readonly property bool moreRight: toNs < time_bar.lengthNs
        clip: true

        Rectangle {
            visible: marks.moreLeft
            width: 22
            height: parent.height
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0; color: "#cc4d4d4d" }
                GradientStop { position: 1; color: "#004d4d4d" }
            }
        }
        Rectangle {
            visible: marks.moreRight
            x: parent.width - width
            width: 22
            height: parent.height
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0; color: "#004d4d4d" }
                GradientStop { position: 1; color: "#cc4d4d4d" }
            }
        }
        Rectangle { visible: !marks.moreLeft; x: 0; width: 2; height: parent.height; color: "#111827" }
        Rectangle {
            visible: !marks.moreRight
            x: Math.min(parent.width - 2, marks.endX - 1)
            width: 2
            height: parent.height
            color: "#111827"
        }
        Tag {
            x: marks.moreLeft ? 2 : 4
            anchors.verticalCenter: parent.verticalCenter
            text: marks.moreLeft ? "◀ " + time_bar.unitLabel(marks.fromNs) : qsTr("Start")
        }
        Tag {
            x: marks.moreRight ? parent.width - width - 2 : Math.max(4, Math.min(parent.width, marks.endX) - width - 4)
            anchors.verticalCenter: parent.verticalCenter
            text: marks.moreRight ? "+" + time_bar.unitLabel(time_bar.lengthNs - marks.toNs) + " ▶" : qsTr("End")
        }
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
                       + "<b>Zoom overview</b> the run strip can be zoomed (wheel) and panned (drag); the hairline above "
                       + "it shows which part of the run you see.<br>"
                       + "<b>⟲ t</b> centers the magnifier (and the zoomed overview) on t again.<br>"
                       + "<b>t = …</b> click and type a time in seconds, Enter.<br>"
                       + "<b>Loading</b> a turning circle (over the view and in the magnifier) while details of the trace "
                       + "are read; until then the veiled parts show the overview resolution.<br><br>"
                       + "<b>Whole run</b> (upper strip) the frame is the timeline's view – drag it to move the view; "
                       + "click elsewhere to move t. The <span style='color:#f59e0b'>orange frame</span> is the part "
                       + "the lower strip magnifies (the funnel connects both).<br>"
                       + "<b>Zoom around t</b> (lower strip) per column how many ranks are in which state "
                       + "(green send, red receive, yellow wait, blue collective, grey compute), the selected rank on top, "
                       + "thin lines every step; t sits in the middle. Click: t to the nearest event · drag the red line: move t · "
                       + "drag elsewhere or swipe sideways / Shift+wheel: look before / after without moving t "
                       + "(\u201c⟲ t\u201d in the top row or any step brings t back to the middle) · wheel: zoom. "
                       + "\u201ccoarse\u201d: details not loaded yet.<br>"
                       + "<b>Edges</b> a fading edge with ◀ / ▶ and a time: the run goes on that far; a hard line "
                       + "with Start / End: the run starts or ends there (grey behind it).<br>"
                       + "<b>Size</b> drag the top edge of the bar to make it taller (remembered); double-click: default.<br>"
                       + "<b>Timeline</b> click a bar: t to its start · drag the red line or its knob: move t.<br><br>"
                       + "<b>Keys</b> Space play/pause · ←/→ step · Shift+←/→ event · Home/End.<br>"
                       + "While playing, \u201cLoading details…\u201d means playback waits for the data of the next window.")

        }
    }

    // Grab handle on the top edge: drag up / down to make the bar (and both strips) taller.
    Rectangle {
        id: resize_handle
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 6
        z: 3
        color: resize_mouse.containsMouse || resize_mouse.pressed ? "#00FF00" : "#3a3a3a"
        opacity: resize_mouse.containsMouse || resize_mouse.pressed ? 0.8 : 1
        Rectangle { anchors.centerIn: parent; width: 36; height: 2; radius: 1; color: "#9ca3af" }
        MouseArea {
            id: resize_mouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.SizeVerCursor
            preventStealing: true
            property real pressY: 0
            property int pressHeight: 0
            onPressed: (mouse) => { pressY = mapToItem(null, 0, mouse.y).y; pressHeight = time_bar.barHeight }
            onPositionChanged: (mouse) => {
                if (!pressed)
                    return
                var dy = mapToItem(null, 0, mouse.y).y - pressY
                time_bar.barHeight = Math.max(time_bar.minBarHeight, Math.min(time_bar.maxBarHeight, pressHeight - dy))
            }
            onReleased: ctl.saveBarHeight(time_bar.barHeight)
            onDoubleClicked: { time_bar.barHeight = time_bar.minBarHeight; ctl.saveBarHeight(time_bar.barHeight) }
        }
        TraceToolTip {
            visible: resize_mouse.containsMouse && !resize_mouse.pressed
            delay: 500
            text: qsTr("Drag to resize the time bar · double-click: default height")
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: 6
        anchors.rightMargin: 6
        anchors.topMargin: 8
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
                TraceToolTip {
                    visible: step_label_hover.hovered
                    delay: 300
                    text: qsTr("Window length: the views show [t, t + step); › moves t by one step")
                }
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
                TraceToolTip {
                    visible: step_box.hovered
                    delay: 500
                    text: qsTr("Length of the window [t, t + step) the views show")
                }
            }
            Text {
                text: qsTr("Speed")
                color: "white"
                Layout.leftMargin: 8
                HoverHandler { id: speed_label_hover }
                TraceToolTip {
                    visible: speed_label_hover.hovered
                    delay: 300
                    text: qsTr("Playback: steps per real second (not seconds of the trace)")
                }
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
                TraceToolTip {
                    visible: speed_box.hovered
                    delay: 500
                    text: qsTr("Steps per second while playing: %1 × %2 = %3 of the trace per real second")
                            .arg(speed_box.value).arg(time_bar.unitLabel(time_bar.stepNs))
                            .arg(time_bar.unitLabel(speed_box.value * time_bar.stepNs))
                }
            }
            Text {
                text: qsTr("steps/s")
                color: "white"
            }
            Text {
                // What playback covers per real second, e.g. "= 50 ms/s".
                text: "(" + time_bar.unitLabel(speed_box.value * time_bar.stepNs) + qsTr("/s of trace)")
                color: "#9ca3af"
                font.pixelSize: 11
            }

            CheckBox {
                id: rank_only_box
                enabled: time_bar.traceState && time_bar.traceState.selectedRank >= 0
                text: enabled ? qsTr("Rank %1 only").arg(time_bar.traceState.selectedRank) : qsTr("Rank only")
                TraceToolTip {
                    visible: rank_only_box.hovered
                    delay: 500
                    text: qsTr("Event jumps use only the events of the rank selected in the timeline")
                }
                checked: false
                palette.windowText: "white"
                Layout.leftMargin: 6
            }
            CheckBox {
                id: follow_box
                text: qsTr("View follows")
                checked: true
                palette.windowText: "white"
                TraceToolTip {
                    visible: follow_box.hovered
                    delay: 500
                    text: qsTr("The timeline view turns the page when the window leaves it")
                }
            }
            CheckBox {
                id: zoom_box
                text: qsTr("Zoom overview")
                checked: false
                palette.windowText: "white"
                TraceToolTip {
                    visible: zoom_box.hovered
                    delay: 500
                    text: qsTr("Wheel over the run strip zooms it, dragging pans it; off: the whole run")
                }
            }
            BarButton {
                label: qsTr("⟲ t")
                tip: qsTr("Center on t: magnifier (and the zoomed overview) back to t")
                accent: !time_bar.lupeCentered
                onClicked: time_bar.centerAll()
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
                Layout.preferredWidth: 150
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
                TraceToolTip {
                    visible: t_hover.hovered && !t_input.activeFocus
                    delay: 500
                    text: qsTr("Window %1 – %2 · click to type a time in seconds")
                            .arg(time_bar.formatSeconds(time_bar.cursorNs))
                            .arg(time_bar.formatSeconds(Math.min(time_bar.lengthNs, time_bar.cursorNs + time_bar.stepNs)))
                }
            }
            BarButton {
                id: info_button
                label: "i"
                tip: qsTr("How the time bar works")
                accent: help_popup.opened
                onClicked: help_popup.opened ? help_popup.close() : help_popup.open()
            }
        }

        // Strips: whole run, funnel, magnifier (ranges at their edges).
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // Whole run (or its zoomed part).
            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: time_bar.runHeight + (zoom_box.checked ? 5 : 0)

                // Zoomed: hairline over the whole run with the shown part and t.
                Item {
                    id: mini_line
                    visible: zoom_box.checked
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    height: 4
                    Rectangle { anchors.verticalCenter: parent.verticalCenter; width: parent.width; height: 1; color: "#9ca3af" }
                    Rectangle {
                        readonly property real len: Math.max(1, time_bar.lengthNs)
                        x: run_strip.rangeFromNs / len * parent.width
                        width: Math.max(3, (run_strip.rangeToNs - run_strip.rangeFromNs) / len * parent.width)
                        height: parent.height
                        color: "#e5e7eb"
                    }
                    Rectangle {
                        x: time_bar.cursorNs / Math.max(1, time_bar.lengthNs) * parent.width - 1
                        width: 2
                        height: parent.height
                        color: "#ff0000"
                    }
                }

                TraceRunStripItem {
                    id: run_strip
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: time_bar.runHeight
                    model: time_bar.model
                    zoomable: zoom_box.checked
                    viewStartNs: time_bar.traceState ? time_bar.traceState.viewStartNs : 0
                    viewEndNs: time_bar.traceState ? time_bar.traceState.viewEndNs : 0
                    cursorNs: time_bar.cursorNs
                    cursorWidthNs: time_bar.stepNs
                    lupeFromNs: lupe.fromNs
                    lupeToNs: lupe.toNs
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
                    TraceToolTip {
                        visible: run_strip.hoverNs >= 0
                        text: time_bar.formatSeconds(run_strip.hoverNs)
                                + (run_strip.zoomable ? qsTr(" · click: t here · drag: pan · wheel: zoom · drag the frame: move the view")
                                : qsTr(" · click: t here · drag the frame: move the view"))
                        delay: 300
                    }

                    EdgeMarks {
                        anchors.fill: parent
                        fromNs: run_strip.rangeFromNs
                        toNs: run_strip.rangeToNs
                        endX: run_strip.width
                    }
                }
            }

            // Funnel from the magnifier's frame in the run strip to the magnifier.
            Canvas {
                id: funnel
                Layout.fillWidth: true
                Layout.preferredHeight: 12
                property real x0: run_strip.lupeX0()
                property real x1: run_strip.lupeX1()
                onX0Changed: requestPaint()
                onX1Changed: requestPaint()
                onWidthChanged: requestPaint()
                Connections {
                    target: run_strip
                    function onLupeChanged() { funnel.x0 = run_strip.lupeX0(); funnel.x1 = run_strip.lupeX1() }
                    function onRangeChanged() { funnel.x0 = run_strip.lupeX0(); funnel.x1 = run_strip.lupeX1() }
                    function onWidthChanged() { funnel.x0 = run_strip.lupeX0(); funnel.x1 = run_strip.lupeX1() }
                }
                onPaint: {
                    var c = getContext("2d")
                    c.reset()
                    var a = Math.max(-width, Math.min(2 * width, x0)), b = Math.max(-width, Math.min(2 * width, x1))
                    c.fillStyle = "rgba(245, 158, 11, 0.35)"
                    c.strokeStyle = "#f59e0b"
                    c.lineWidth = 1
                    c.beginPath()
                    c.moveTo(a, 0); c.lineTo(b, 0); c.lineTo(width, height); c.lineTo(0, height); c.closePath()
                    c.fill()
                    c.beginPath()
                    c.moveTo(a, 0); c.lineTo(0, height)
                    c.moveTo(b, 0); c.lineTo(width, height)
                    c.stroke()
                }
            }

            // Magnifier around t.
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 24

                TraceLupeItem {
                    id: lupe
                    anchors.fill: parent
                    // Centred on the cursor window, shifted by the pan offset (t unchanged).
                    readonly property var range: time_bar.lupeRange()
                    model: time_bar.model
                    fromNs: range.from
                    toNs: range.to
                    cursorNs: time_bar.cursorNs
                    cursorWidthNs: time_bar.stepNs
                    selectedRank: time_bar.traceState ? time_bar.traceState.selectedRank : -1
                    onSeekRequested: (ns) => ctl.seek(ns)
                    onPanRequested: (deltaNs) => time_bar.panLupe(deltaNs)
                    onZoomRequested: (steps) => {
                        // Moved away from t: zoom around the middle of what is shown.
                        var mid = (lupe.fromNs + lupe.toNs) / 2
                        var n = time_bar.lupeSteps
                        for (var i = 0; i < Math.abs(steps); ++i)
                            n = steps > 0 ? Math.round(n / 1.5) : Math.round(n * 1.5)
                        time_bar.lupeSteps = Math.max(8, Math.min(2000, n))
                        if (!time_bar.lupeCentered)
                            time_bar.lupePinnedFrom = time_bar.clampLupeFrom(mid - time_bar.lupeSpan / 2)
                    }
                }
                EdgeMarks {
                    anchors.fill: parent
                    fromNs: lupe.fromNs
                    toNs: Math.min(lupe.toNs, time_bar.lengthNs)
                    endX: lupe.toNs > lupe.fromNs
                          ? (Math.min(lupe.toNs, time_bar.lengthNs) - lupe.fromNs) / (lupe.toNs - lupe.fromNs) * lupe.width
                          : lupe.width
                }
                // Not all of it exact: a small spinner while details load, else a quiet note.
                Rectangle {
                    visible: !lupe.exact && time_bar.lengthNs > 0
                    anchors.top: parent.top
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.topMargin: 2
                    width: lupe_load_row.implicitWidth + 10
                    height: 16
                    radius: 8
                    color: "#cc111827"
                    Row {
                        id: lupe_load_row
                        anchors.centerIn: parent
                        spacing: 4
                        Spinner {
                            visible: time_bar.loading
                            size: 11
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: time_bar.loading ? qsTr("loading details… %1 %").arg(time_bar.model.detailProgress)
                                                   : qsTr("veiled part: overview resolution")
                            color: "white"
                            font.pixelSize: 9
                        }
                    }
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
            }
        }
    }
}
