import QtQuick
import QtQuick.Controls
import QtQuick.Window
import GUI_Cluster 1.0
import Sidebar 1.0
import "."

// Trace window: same layout and window properties as MPI_Run_Analysis.qml (Bottom_Bar,
// the sidebar and the views read them by name), fed from an OTF2 trace instead of the
// database. Sidebar_Trace adds the Trace Timeline and Trace Graph views and the Trace Options.
Window {
    id: run_analysis_win
    width: 1440
    height: 810
    visible: true
    title: qsTr("EduMPI – Trace")

    onClosing: {
        ascreen.clear();
        if(nodesList){
            bottom_main.close = true
            nodesList.destroy();
        }
    }

    Component.onCompleted: {
        nodesList.setOption(0)
        if(!nodesList.startTraceSource(tracePath)){
            showError(qsTr("Trace support is not available in this build."))
            // The opener calls show() right after createObject(); close afterwards.
            Qt.callLater(run_analysis_win.close)
        }
    }

    property string tracePath: ""
    property real traceDuration: 0
    property string traceHeader: loadProgress < 0 ? qsTr("Trace: loading %1").arg(tracePath)
                                                  : qsTr("Trace: loading %1 · %2 %").arg(tracePath).arg(loadProgress)
    // Share of the trace read by the initial load (-1 = not reported yet); the header and the
    // progress bar below the busy indicator show it until the views are built.
    property int loadProgress: -1
    // "Window: … s" after "Show window in 3D/2D/Matrix"; cleared when the bottom bar moves.
    property string traceWindowNote: ""

    // State of the Trace Timeline and Trace Graph views shared by TraceTimeline.qml,
    // TraceGraph.qml, TraceOverviewBar.qml and Sidebar/Trace_Options.qml (plain QML, no
    // trace-only types).
    property QtObject traceState: QtObject {
        property real viewStartNs: 0
        property real viewEndNs: 0
        property int selectedRank: -1
        property bool showArrows: true
        property bool allArrows: false
        property bool highlightWait: true
        property bool showPhases: true
        property string phaseLevel: "outer"
        property var lastBar: null
        // Trace Graph: shown below the timeline, display options, last clicked edge.
        property bool graphBelowTimeline: false
        property bool graphP2P: true
        property bool graphCollectives: true
        property bool graphDirected: true
        property string graphWeight: "bytes"     // "bytes", "messages" or "wait"
        property string graphLevel: "auto"       // "auto", "ranks" or "nodes"
        property string graphCommunicators: "auto" // "auto", "separate" or "merged"
        property string graphLayout: "auto"      // "auto", "circle", "grid", "stress", "spectral", "spectral circle"
        property int graphMaxEdges: 20000        // edges drawn (heaviest strong, rest pale), 0 = all
        property var lastEdge: null
        // Link clicked in the Trace Graph (sender, receiver): highlighted in the timeline.
        property int graphLinkFrom: -1
        property int graphLinkTo: -1
        // Trace Graph colours and edge filter.
        property string graphEdgeColor: "wait"   // "wait", "volume", "size", "locality", "change"
        property string graphNodeColor: "wait"   // "wait", "compute", "ratio" or "arrival"
        property string graphEdgeFilter: "all"   // "all", "waiting", "between", "inside"
        // Shared time cursor of the trace views (ns from trace start) and the step the time bar
        // moves it by; the timeline tints [cursorNs, cursorNs + stepNs).
        property real cursorNs: 0
        property real stepNs: 10000000 // 10 ms
        property bool playing: false
        property int stepsPerSecond: 5
        // Message of the last clicked P2P call: null or {sender, receiver, sendNs}.
        property var selectedMessage: null
        property string name: ""
        // Loaded file or folder as a local path (the file dialog yields file:// URLs).
        readonly property string path: decodeURIComponent(run_analysis_win.tracePath.replace(/^file:\/\//, ""))
        property int ranks: 0
        property real durationSeconds: 0
        property int unmatched: 0
        // Memory budget of the load (Cluster_Architecture::traceMemoryInfo); budgetMB 0 = not known yet.
        property real budgetMB: 0
        property string budgetSource: ""
        property real availableMB: 0
        property bool completeInMemory: false
        // Overview bar moved the window: the timeline sets both ends at once.
        signal viewRequested(real startNs, real endNs)
    }

    property bool p2p: true
    property bool collective: true
    property string selected_screen: "Cores3D"
    // Trace Timeline / Trace Graph: the overview bar replaces the bottom bar.
    readonly property bool traceView: selected_screen === "TraceTimeline" || selected_screen === "TraceGraph"
    property string option: "send/recv ratio (per proc)"
    property color gradient1: "green"
    property color gradient2: "red"
    property string gradient_text1: "Send"
    property string gradient_text2: "Recv"

    //Properties for timeline
    property bool enable_timeline
    property int startTime: 0
    property int endTime: 0
    property string loaderText: ""
    property bool visualization: true

    property bool enable_start: true
    property bool build_numbers: false

    property bool p2p_send_lines: false
    property bool p2p_recv_lines: false
    property bool coll_lines: false

    // communicators of the selected second (filled by Cores3D) and the one selected in the
    // sidebar, as in main.qml / MPI_Run_Analysis.qml. The trace rows carry no communicator
    // name yet, so the list stays empty here.
    property var communicatorList: []
    property string selected_comm: ""

    function showError(message){
        var component = Qt.createComponent("/Error.qml");
        if(component.status === Component.Ready){
            var window = component.createObject(root, {"message": message});
            window.x = run_analysis_win.x + (run_analysis_win.width - window.width) / 2;
            window.y = run_analysis_win.y + (run_analysis_win.height - window.height) / 2;
            window.show();
        } else if (component.status === Component.Error) {
            console.error("Failed to load component:", component.errorString());
        }
    }

    Item {
        id: run_analysis_win_Item
        anchors.fill: parent
        property int endTime: run_analysis_win.endTime
        property string option: run_analysis_win.option
        property string selected_screen: run_analysis_win.selected_screen

        property string functions: ""

        function flash() {
            opacityAnimation.start();
        }

        // Transparenz-Animation
        NumberAnimation {
            id: opacityAnimation
            target: run_analysis_win_Item
            property: "opacity"
            from: 1.0
            to: 0.1
            duration: 400 // Dauer des Aufblitzens (ms)
            onStopped: run_analysis_win_Item.opacity = 1.0 // Zurück zur Original-Transparenz
        }


        Cluster_Architecture{
            id: nodesList

            onComponentsBuilt: {
                busyindicator.running = false
                busyindicator.visible = false
                // A view the user picked while loading is already on the stack: replace it
                // instead of pushing a second one (a hidden page would keep its connections).
                var pages = {TraceTimeline: "/TraceTimeline.qml", TraceGraph: "/TraceGraph.qml",
                             Cores2D: "/Cores2D.qml", CoresMatrix: "/CoresCommunicationMatrix.qml"}
                var page = pages[run_analysis_win.selected_screen] || "/Cores3D.qml"
                var props = run_analysis_win.traceView
                        ? {listNodes: nodesList, traceState: run_analysis_win.traceState}
                        : {listNodes: nodesList}
                if(ascreen.depth > 0){
                    ascreen.replace(page, props)
                } else {
                    ascreen.push(page, props)
                }
            }
            onTraceMemoryInfo: (budgetMB, source, availableMB, complete)=>{
                          run_analysis_win.traceState.budgetMB = budgetMB
                          run_analysis_win.traceState.budgetSource = source
                          run_analysis_win.traceState.availableMB = availableMB
                          run_analysis_win.traceState.completeInMemory = complete
                      }
            onTraceLoadProgress: (percent)=>{
                          run_analysis_win.loadProgress = percent
                      }
            onTraceInfoReady: (name, ranks, durationSeconds, unmatched)=>{
                          run_analysis_win.traceDuration = durationSeconds
                          run_analysis_win.traceState.name = name
                          run_analysis_win.traceState.ranks = ranks
                          run_analysis_win.traceState.durationSeconds = durationSeconds
                          run_analysis_win.traceState.unmatched = unmatched
                          var header = qsTr("Trace: %1 · %2 ranks · %3 s").arg(name).arg(ranks).arg(durationSeconds.toFixed(1))
                          if(unmatched > 0){
                              header += qsTr(" · %1 unmatched messages").arg(unmatched)
                          }
                          run_analysis_win.traceHeader = header
                          run_analysis_win.title = qsTr("EduMPI – Trace %1").arg(name)
                      }
            onDataIn: (timestamp, qTimestamp, start)=>{
                          run_analysis_win.startTime = timestamp;
                          run_analysis_win.endTime = timestamp + Math.ceil(run_analysis_win.traceDuration);
                          run_analysis_win.enable_timeline = true;
                          nodesList.showConditionAt(0,0)
                      }
            onTraceWindowShown: (fromSeconds, toSeconds, exact)=>{
                          var note = qsTr("Window: %1 – %2 s").arg(fromSeconds.toFixed(3)).arg(toSeconds.toFixed(3))
                          if(!exact){
                              note += qsTr(" (whole seconds)")
                          }
                          run_analysis_win.traceWindowNote = note
                      }
            onTraceLoadFailed: (message)=>{
                          run_analysis_win.showError(message)
                          run_analysis_win.close()
                      }
        }

        Rectangle{
            id: slurmnotifier
            width: parent.width
            height: 30
            anchors {
                top: parent.top
            }
            color: "#4d4d4d"
            Text {
                text: run_analysis_win.traceWindowNote === "" ? run_analysis_win.traceHeader
                      : run_analysis_win.traceHeader + " · " + run_analysis_win.traceWindowNote
                verticalAlignment: Text.AlignVCenter
                leftPadding: 5
                width: parent.width
                height: parent.height
                elide: Text.ElideRight
                color: "#00FF00"
            }
        }

        StackView{
            id: ascreen
            property var map: []
            property int twoD_columns: 10
            property int matrix_zoom: 100
            property int threeD_depth: 2
            property bool reload: true

            anchors {
                left: parent.left
                right: options_analysis.left
                top: slurmnotifier.bottom
                bottom: trace_time_bar_loader.active ? trace_time_bar_loader.top : bottom_main.top
            }
            width: run_analysis_win.width - options_analysis.width
        }

        // Details of the trace are being read (time bar / timeline): a quiet turning circle over
        // the middle of the view, without blocking it; shown after a short delay (no flicker).
        Rectangle {
            id: detail_loading
            readonly property var tl: nodesList ? nodesList.timeline : null
            readonly property bool loading: tl !== null && tl.loadingDetail
            property bool shown: false
            onLoadingChanged: {
                if (loading) {
                    detail_loading_delay.restart()
                } else {
                    detail_loading_delay.stop()
                    shown = false
                }
            }
            Timer { id: detail_loading_delay; interval: 200; onTriggered: detail_loading.shown = detail_loading.loading }
            visible: shown && !busyindicator.visible
            anchors.centerIn: ascreen
            z: 5
            width: detail_loading_row.implicitWidth + 28
            height: 44
            radius: 22
            color: "#b3111827"
            Row {
                id: detail_loading_row
                anchors.centerIn: parent
                spacing: 10
                Item {
                    width: 22
                    height: 22
                    anchors.verticalCenter: parent.verticalCenter
                    Canvas {
                        id: detail_loading_arc
                        anchors.fill: parent
                        onPaint: {
                            var c = getContext("2d")
                            c.reset()
                            c.lineWidth = 3
                            c.strokeStyle = "#00FF00"
                            c.lineCap = "round"
                            c.beginPath()
                            c.arc(width / 2, height / 2, width / 2 - 3, 0, Math.PI * 1.5)
                            c.stroke()
                        }
                        RotationAnimator on rotation {
                            running: detail_loading.visible
                            from: 0
                            to: 360
                            duration: 900
                            loops: Animation.Infinite
                        }
                    }
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    color: "white"
                    text: qsTr("Loading trace details … %1 %")
                          .arg(detail_loading.tl ? detail_loading.tl.detailProgress : 0)
                }
            }
        }

        Custom_BusyIndicator{
            id: busyindicator
            anchors.centerIn: ascreen
            prop_height: 40
            prop_width: 40
            prop_color: "#00FF00"
            running: true
        }

        // Load progress below the busy indicator: reading the events, then building the views
        // (aggregation, matrices) after 100 %.
        Column {
            id: loadProgressPanel
            visible: busyindicator.visible && run_analysis_win.loadProgress >= 0
            anchors.horizontalCenter: ascreen.horizontalCenter
            anchors.top: busyindicator.bottom
            anchors.topMargin: 16
            spacing: 6

            Rectangle {
                width: 260
                height: 6
                radius: 3
                color: "#4d4d4d"
                Rectangle {
                    width: parent.width * Math.max(0, run_analysis_win.loadProgress) / 100
                    height: parent.height
                    radius: parent.radius
                    color: "#00FF00"
                }
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                color: "#4d4d4d" // the view area is white while loading
                text: run_analysis_win.loadProgress < 100
                      ? qsTr("Reading trace… %1 %").arg(run_analysis_win.loadProgress)
                      : qsTr("Preparing views…")
            }
        }

        Sidebar_Trace{
            id: options_analysis
            anchors.right: parent.right
            height: parent.height - (trace_time_bar_loader.active ? trace_time_bar_loader.height : bottom_main.height)
            anchors.top: parent.top
        }
        Bottom_Bar{
            id: bottom_main
            live: false
            anchors.bottom: parent.bottom
            // Replaced by the trace time bar wherever the window has a timeline (trace builds);
            // kept (hidden) for its place in the layout and for builds without one.
            visible: !trace_time_bar_loader.active
        }
        // The hidden bar must not keep replacing the 3D/2D/Matrix data in the background.
        Connections {
            target: trace_time_bar_loader
            function onActiveChanged(){
                if(trace_time_bar_loader.active){
                    bottom_main.pausePlayback()
                }
            }
        }
        Connections {
            target: nodesList
            // Data of another period is requested (Bottom_Bar: playback tick, timeline click,
            // step buttons, option change): the header's "Window: …" no longer applies.
            // showTraceWindow (the only source of the note) emits neither signal.
            function onSignalToUpdateData(){ run_analysis_win.traceWindowNote = "" }
            function onSignalToShowTimestampData(){ run_analysis_win.traceWindowNote = "" }
        }
        // Time bar (TraceTimeBar.qml): moves traceState.cursorNs for all views. Its types exist
        // only in trace builds: loaded from a separate file and only when there is a timeline.
        Loader {
            id: trace_time_bar_loader
            anchors.left: parent.left
            anchors.bottom: parent.bottom
            width: bottom_main.width
            // The bar sets its own height (resizable by its top edge).
            height: item ? item.barHeight : bottom_main.height
            active: nodesList !== null && nodesList.timeline !== null
            visible: active
            source: "/TraceTimeBar.qml"
            onLoaded: {
                item.model = Qt.binding(function(){ return nodesList ? nodesList.timeline : null })
                item.traceState = run_analysis_win.traceState
                // Without the timeline view nobody else loads detail for the cursor window.
                // (The Trace Timeline and the Trace Graph load the detail of their view.)
                item.loadCursorDetail = Qt.binding(function(){ return !run_analysis_win.traceView })
            }
        }
        // 3D/2D/Matrix of the database views follow the cursor window (whole seconds where it
        // is not loaded in detail), coalesced: at most one window per showTraceWindow answer.
        Timer {
            id: cursor_window_push
            interval: 80
            property real fromNs: 0
            property real toNs: 0
            onTriggered: {
                if(run_analysis_win.traceView){
                    return
                }
                nodesList.showTraceWindow(fromNs / 1e9, toNs / 1e9)
            }
        }
        Connections {
            target: trace_time_bar_loader.item ? trace_time_bar_loader.item.controller : null
            function onCursorWindowChanged(fromNs, toNs){
                cursor_window_push.fromNs = fromNs
                cursor_window_push.toNs = toNs
                if(!cursor_window_push.running){
                    cursor_window_push.start()
                }
            }
        }
    }

}
