import QtQuick
import QtQuick3D 6.8
import GUI_Cluster
import QtQuick3D.Helpers
import QtQuick.Layouts

// 3D view of the trace window. Same scene, camera and node cubes as Cores3D.qml. In the colour
// mode "activity at time (trace)" the rank cubes show what each rank does in the cursor window
// [t, t + step) of traceState (TraceSceneModel), with the messages in flight as arrows and the
// collectives as stars; the other colour modes work exactly like Cores3D.qml (data of the
// window from showTraceWindow). A click on a rank cube selects that rank (traceState.selectedRank,
// shared with the timeline). Uses trace-only types: loaded only when a timeline exists.
Rectangle {
    id: rectangle
    color: "#999999"

    property Cluster_Architecture listNodes: null
    property QtObject traceState: null
    property var p2pData: null
    property var collData: null
    property var positionMap: []
    property bool load: true

    readonly property bool activityMode: option === "activity at time (trace)"

    // Thickness of the arrows (scene units), as in Cores3D.qml.
    property real arrowMinWidth: 0.25
    property real arrowMaxWidth: 1.6
    property real arrowMinFraction: 0.0
    property real nodeCubeScale: 1.2
    property real rankCubeHalfSize: {
        if(!listNodes || listNodes.count === 0) return 0
        var perSide = Math.ceil(Math.pow(listNodes.nodeAt(0).count, 1/3))
        return 50 * (nodeCubeScale / perSide * (1 - 0.45)) * nodeCubeScale
    }
    property real arrowLateralOffset: 4.5
    property real arrowDirectionOffset: 2.0
    property int arrowCountFull: 64
    property real arrowMaxCubeFraction: 0.12
    function arrowWidth(volume, maxVolume, count) {
        var density = count > arrowCountFull ? Math.sqrt(arrowCountFull / count) : 1.0
        var maxW = arrowMaxWidth
        if (rankCubeHalfSize > 0) maxW = Math.min(maxW, arrowMaxCubeFraction * rankCubeHalfSize)
        maxW *= density
        var minW = Math.min(arrowMinWidth, maxW) * density
        if (maxVolume <= 0) return minW
        var f = Math.sqrt(volume / maxVolume)
        return minW + (maxW - minW) * f
    }

    property bool p2p_lines: p2p_send_lines
    property bool c_lines: coll_lines

    onListNodesChanged: {
        updateCheckTimer.start()
        if(listNodes){
            p2pData =  listNodes.detailedP2P
            collData = listNodes.detailedColl
        }
    }

    // *** State at the cursor (activity mode) ***
    readonly property real traceLengthNs: listNodes && listNodes.timeline ? listNodes.timeline.traceLengthNs : 0
    TraceSceneModel {
        id: scene
        model: rectangle.listNodes ? rectangle.listNodes.timeline : null
        fromNs: rectangle.traceState ? rectangle.traceState.cursorNs : 0
        // Cursor window as the time bar cuts it: [t, min(t + step, trace length)).
        toNs: {
            if(!rectangle.traceState) return 0
            var end = rectangle.traceState.cursorNs + rectangle.traceState.stepNs
            return rectangle.traceLengthNs > 0 ? Math.min(end, rectangle.traceLengthNs) : end
        }
        selectedRank: rectangle.traceState ? rectangle.traceState.selectedRank : -1
        selectedMessage: rectangle.traceState ? rectangle.traceState.selectedMessage : null
        onSceneChanged: if(rectangle.activityMode) rectangle.requestTraceRedraw()
    }
    onActivityModeChanged: requestTraceRedraw()

    // Ranks drawn 1.25x larger by TraceRanksInstances (kEmphasisScale); their number cubes grow
    // with them so the number stays visible.
    readonly property var emphasisSet: {
        var set = {}
        var list = rectangle.activityMode ? scene.emphasisRanks : []
        for(var i = 0; i < list.length; i++)
            set[list[i]] = true
        return set
    }

    // Redraw at most once per 16 ms with the latest scene and positions. A throttle, not a
    // debounce: during playback the scene changes every step and the timer must still fire.
    Timer {
        id: traceRedraw
        interval: 16
        onTriggered: rectangle.redrawTrace()
    }
    function requestTraceRedraw() {
        if(!traceRedraw.running)
            traceRedraw.start()
    }

    function redrawTrace() {
        customGeoNormal.clearLines()
        customGeoDimmed.clearLines()
        customGeoHighlight.clearLines()
        customGeoStars.clearLines()
        if(activityMode){
            var arrows = scene.arrows
            var maxBytes = 0
            for(var i = 0; i < arrows.length; i++)
                maxBytes = Math.max(maxBytes, Number(arrows[i].bytes))
            for(var j = 0; j < arrows.length; j++){
                var a = arrows[j]
                var from = positionMap[a.sender]
                var to = positionMap[a.receiver]
                if(from === undefined || to === undefined || a.sender === a.receiver)
                    continue
                var w = arrowWidth(Number(a.bytes), maxBytes, arrows.length)
                if(a.highlight)
                    customGeoHighlight.addLine(from, to, 2 * w)
                else if(a.related)
                    customGeoNormal.addLine(from, to, w)
                else
                    customGeoDimmed.addLine(from, to, w)
            }
            var stars = scene.stars
            var links = 0
            for(var s = 0; s < stars.length; s++)
                links += stars[s].members.length - 1
            var starWidth = arrowWidth(0.25, 1.0, links)
            for(var k = 0; k < stars.length; k++){
                var centre = positionMap[stars[k].center]
                if(centre === undefined) continue
                var members = stars[k].members
                for(var m = 0; m < members.length; m++){
                    var p = positionMap[members[m]]
                    if(members[m] !== stars[k].center && p !== undefined)
                        customGeoStars.addLine(centre, p, starWidth)
                }
            }
        }
        customGeoNormal.newFrame()
        customGeoDimmed.newFrame()
        customGeoHighlight.newFrame()
        customGeoStars.newFrame()
    }

    // A click on a rank cube replaces the selection: the rank only, no message (a message picked
    // in the timeline would keep its sender and receiver emphasised).
    function toggleRank(rank) {
        // Selects only in the activity mode; the summary modes keep the behaviour of Cores3D/2D.
        if(!activityMode || !traceState || rank === undefined || rank < 0) return
        traceState.selectedMessage = null
        traceState.selectedRank = traceState.selectedRank === rank ? -1 : rank
        // "Selected bar" of Trace Options: what the selected rank does at t (cleared on deselect
        // or while that time is not loaded).
        var bar = traceState.selectedRank >= 0 ? scene.barAt(rank) : null
        traceState.lastBar = bar && bar.function !== undefined ? bar : null
    }

    // Activity mode: the message arrows follow the P2P arrow switches of the Views section.
    readonly property bool messageArrows: p2p_send_lines || p2p_recv_lines

    // *** Communicators (summary modes, as Cores3D.qml) ***
    property string commFilter: comm.filter
    CommunicatorState {
        id: comm
        p2pData: rectangle.p2pData
        collData: rectangle.collData
        filter: selected_comm
        onListChanged: communicatorList = comm.list
    }
    property var selectedRanks: comm.selectedRanks
    property bool selectedActive: comm.selectedActive

    onCommFilterChanged: {
        redrawP2P()
        redrawColl()
    }

    function redrawP2P() {
            if(!p2pData) return
            customGeoSend.clearLines()
            customGeoRecv.clearLines()
            var sendPairs = {}
            var recvPairs = {}
            var maxSend = 0
            var maxRecv = 0
            for(var row=0; row< p2pData.rowCount(); row++){
                var type = p2pData.simple_data(row, "function")
                var proc = p2pData.simple_data(row, "processrank")
                var partner = p2pData.simple_data(row, "partnerrank")
                var sendSize = Number(p2pData.simple_data(row, "send_size"))
                var recvSize = Number(p2pData.simple_data(row, "recv_size"))
                if(positionMap[proc] === undefined || positionMap[partner] === undefined){
                    continue
                }
                if(commFilter !== "" && p2pData.simple_data(row, "communicator") !== commFilter){
                    continue
                }
                var key = proc + "," + partner
                if(type.includes("end") && sendSize > 0){
                    if(sendPairs[key] === undefined) sendPairs[key] = {proc: proc, partner: partner, bytes: 0}
                    sendPairs[key].bytes += sendSize
                    maxSend = Math.max(maxSend, sendPairs[key].bytes)
                }
                if(type.includes("ecv") && recvSize > 0){
                    if(recvPairs[key] === undefined) recvPairs[key] = {proc: proc, partner: partner, bytes: 0}
                    recvPairs[key].bytes += recvSize
                    maxRecv = Math.max(maxRecv, recvPairs[key].bytes)
                }
            }
            var nSend = Object.keys(sendPairs).length
            var nRecv = Object.keys(recvPairs).length
            for(var sk in sendPairs){
                var sp = sendPairs[sk]
                if(sp.bytes < arrowMinFraction * maxSend) continue
                customGeoSend.addLine(positionMap[sp.proc], positionMap[sp.partner], arrowWidth(sp.bytes, maxSend, nSend))
            }
            for(var rk in recvPairs){
                var rp = recvPairs[rk]
                if(rp.bytes < arrowMinFraction * maxRecv) continue
                customGeoRecv.addLine(positionMap[rp.proc], positionMap[rp.partner], arrowWidth(rp.bytes, maxRecv, nRecv))
            }
            customGeoSend.newFrame()
            customGeoRecv.newFrame()
    }

    Connections {
        target: p2pData
        function onNewDataInsertion() {
            redrawP2P()
        }
    }

    function redrawColl() {
            if(!collData) return
            customGeoColl.clearLines()
            var nColl = 0
            for(var cr=0; cr< collData.rowCount(); cr++){
                if(commFilter !== "" && collData.simple_data(cr, "communicator") !== commFilter) continue
                var cp = collData.simple_data(cr, "coll_partnerranks")
                if(cp === "" || cp === undefined) continue
                if(!(cp instanceof Array)) cp = Object.values(cp)
                nColl += cp.length
            }
            var collWidth = arrowWidth(0.25, 1.0, nColl)
            for(var row=0; row< collData.rowCount(); row++){
                var type = collData.simple_data(row, "function")
                var proc = collData.simple_data(row, "processrank")
                var partner = collData.simple_data(row, "coll_partnerranks")
                if(type.includes("Barrier")){
                    continue;
                }
                if(commFilter !== "" && collData.simple_data(row, "communicator") !== commFilter){
                    continue;
                }
                if(partner !== ""){
                    if (!(partner instanceof Array)) {
                        partner = Object.values(partner);
                    }
                    for(var par of partner){
                        var procPosition = positionMap[proc]
                        var partnerPosition = positionMap[par]
                        if(procPosition !== undefined && partnerPosition !== undefined) {
                            customGeoColl.addLine(procPosition, partnerPosition, collWidth)
                        }
                    }
                }
            }
            customGeoColl.newFrame()
    }

    Connections {
        target: collData
        function onNewDataInsertion() {
            redrawColl()
            comm.update()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 5
        spacing: 8

        // Summary modes: the bar of Cores3D.qml.
        Detailed_Information_Bar {
            visible: !rectangle.activityMode && listNodes && listNodes.count > 0
            heading: getHeadingForOption()
            avgValue: getAvgValueForOption()
            maxValue: getMaxValueForOption()
            colorStops: getColorStopsForOption()
            tooltipText: getTooltipForOption()
            z: 1000
        }

        // Activity mode: time, state of the data and the legend of the categories.
        TraceActivityBar {
            visible: rectangle.activityMode
            traceState: rectangle.traceState
            // Read only in the activity mode: the scene is computed when it is read.
            sceneState: rectangle.activityMode ? scene.state : ""
            grouped: rectangle.activityMode && scene.grouped
            pairCount: rectangle.activityMode ? scene.pairCount : 0
            shownPairs: rectangle.activityMode && scene.grouped ? scene.arrows.length : 0
            z: 1000
        }

        View3D {
            id: viewport
            Layout.fillWidth: true
            Layout.fillHeight: true
            camera: cameraNode
            environment: SceneEnvironment {
                backgroundMode: SceneEnvironment.Color
                clearColor: "white"
                property bool enableEffects: false
            }

            PerspectiveCamera {
                id: cameraNode
                z: 600
                eulerRotation: Qt.vector3d(0,0,0)

                property vector3d initialPosition: Qt.vector3d(0, 0, 600)
                property vector3d target: Qt.vector3d(0,25,0)
                property real distance: 600
                property real angleX: 0
                property real angleY: 0

                function updatePosition() {
                    cameraNode.x = cameraNode.target.x + cameraNode.distance * Math.sin(cameraNode.angleY) * Math.cos(cameraNode.angleX)
                    cameraNode.y = cameraNode.target.y + cameraNode.distance * Math.sin(cameraNode.angleX)
                    cameraNode.z = cameraNode.target.z + cameraNode.distance * Math.cos(cameraNode.angleY) * Math.cos(cameraNode.angleX)
                    cameraNode.lookAt(cameraNode.target)
                }

                function zoom(distance){
                    cameraNode.distance += distance
                    if (cameraNode.distance >= 700) {
                        cameraNode.distance = 700
                        cameraNode.position = cameraNode.initialPosition
                        cameraNode.angleX = 0
                        cameraNode.angleY = 0
                        cameraNode.lookAt(cameraNode.target)
                    } else {
                        cameraNode.updatePosition()
                    }
                }
            }

            WheelHandler{
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                onWheel: event=>{
                    if(event.angleDelta.y>0){
                        cameraNode.zoom(-10)
                    }
                    else {
                        cameraNode.zoom(10);
                    }
                }
            }

            MouseArea{
                anchors.fill: parent
                propagateComposedEvents: true
                property bool rotating: false
                property real lastX: 0
                property real lastY: 0

                onPressed: event => {
                    rotating = true
                    lastX = event.x
                    lastY = event.y
                }
                onReleased: event => {
                    rotating = false
                }

                onPositionChanged: event => {
                    if (rotating) {
                        var deltaX = event.x - lastX
                        var deltaY = event.y - lastY
                        lastX = event.x
                        lastY = event.y

                        cameraNode.angleY -= deltaX * 0.01
                        cameraNode.angleX -= deltaY * 0.01
                        cameraNode.angleX = Math.max(Math.min(cameraNode.angleX, Math.PI / 2), -Math.PI / 2)

                        cameraNode.updatePosition()
                    }
                }

                onClicked: event=>{
                    // Nearest rank cube under the pointer (the glass node cube is hit first).
                    var hits = viewport.pickAll(event.x, event.y)
                    var nodeHit = null
                    var rankHit = null
                    for(var i = 0; i < hits.length; i++){
                        var obj = hits[i].objectHit
                        if(!obj) continue
                        if(rankHit === null && obj.rankId !== undefined) rankHit = obj
                        if(nodeHit === null && obj.outerCubeId !== undefined) nodeHit = obj
                    }
                    if(rankHit !== null){
                        rectangle.toggleRank(rankHit.rankId)
                        nodeHit = rankHit.nodeCube
                    }
                    if(nodeHit){
                        nodeHit.isPicked = !nodeHit.isPicked;
                        var objectPosition = nodeHit.position;
                        var cameraPosition = Qt.vector3d(objectPosition.x, objectPosition.y, objectPosition.z+170);
                        cameraNode.position = cameraPosition;
                        cameraNode.lookAt(objectPosition);
                    }
                }
            }

            Repeater3D{
                id: outerCubeRepeater
                model: listNodes.count
                delegate: Model {
                    id: outerCube
                    property int outerCubeId: index
                    source: "#Cube"
                    scale: Qt.vector3d(1.2, 1.2, 1.2)
                    position: Qt.vector3d(
                                  ((index % 2) * 600 - 300),
                                  ((Math.floor(index / 2) % 4)) * 150 - 200,
                                  (Math.floor(index / 8) * -300)
                                  )
                    pickable: true
                    property bool isPicked: false
                    materials: [
                        PrincipledMaterial {
                            lineWidth: 1
                            opacity: 0.1
                        }
                    ]

                    property int outerCubeIndex: model.index

                    Node {
                        id: cubes

                        Model {
                            id: innerCube
                            source: "#Cube"
                            depthBias: 0.01

                            instancing: rectangle.activityMode ? traceInstances : instanceDatas

                            Ranks_Instances {
                                id: instanceDatas
                                p2p_show: p2p
                                coll_show: collective
                                combobox: option
                                highlightRanks: rectangle.selectedRanks
                                highlightActive: rectangle.selectedActive
                                nodes: listNodes
                                send_datasize: listNodes.nodeAt(outerCube.outerCubeIndex).rankAt(0).p2p_send_datasize;
                                instanceCount: listNodes.nodeAt(outerCube.outerCubeIndex).count
                                instanceRanks: listNodes.nodeAt(outerCube.outerCubeIndex)
                                outerCubeLength: 100
                                innerCubeCount: instanceCount
                                innerCubeSpacing: 0.45
                                rowsColumns: Math.ceil(Math.pow(innerCubeCount, 1/3));
                                innerCubeScale: outerCube.scale.x / rowsColumns * (1 - innerCubeSpacing)
                            }

                            TraceRanksInstances {
                                id: traceInstances
                                instanceCount: listNodes.nodeAt(outerCube.outerCubeIndex).count
                                instanceRanks: listNodes.nodeAt(outerCube.outerCubeIndex)
                                outerCubeLength: 100
                                innerCubeCount: instanceCount
                                innerCubeSpacing: 0.45
                                rowsColumns: Math.ceil(Math.pow(innerCubeCount, 1/3));
                                innerCubeScale: outerCube.scale.x / rowsColumns * (1 - innerCubeSpacing)
                                // Read only in the activity mode (computed when read).
                                categories: rectangle.activityMode ? scene.categories : []
                                emphasisRanks: rectangle.activityMode ? scene.emphasisRanks : []
                                relatedRanks: rectangle.activityMode ? scene.relatedRanks : []
                                selectedRank: rectangle.traceState ? rectangle.traceState.selectedRank : -1
                            }

                            materials: [
                                DefaultMaterial{
                                    depthDrawMode: Material.AlwaysDepthDraw
                                    opacity: (coll_lines || p2p_send_lines || p2p_recv_lines) ? 0.6 : 1.0
                                }
                            ]
                        }
                    }
                    Repeater3D {
                        id: innerCubeNumbers
                        visible: true
                        model: listNodes.nodeAt(outerCubeId).count
                        delegate: Model {
                            // Picked by a click: the rank and the node cube it belongs to.
                            property int rankId: listNodes.nodeAt(outerCubeId).rankAt(index).getId()
                            property var nodeCube: outerCube
                            pickable: true
                            property double sc: outerCube.scale.x / Math.ceil(Math.pow(listNodes.nodeAt(outerCubeId).count, 1/3)) * (1 - 0.45) + 0.001
                            property double em: rectangle.activityMode && rectangle.emphasisSet[rankId] ? 1.25 : 1.0
                            source: "#Cube"
                            position: listNodes.nodeAt(outerCubeId).rankAt(index).position
                            scale: Qt.vector3d(sc * em, sc * em, sc * em)
                            materials: [
                                DefaultMaterial{
                                    depthDrawMode: (coll_lines || p2p_send_lines || p2p_recv_lines) ?
                                                       Material.OpaqueOnlyDepthDraw : Material.AlwaysDepthDraw
                                    diffuseMap: Texture {
                                        sourceItem: Rectangle {
                                            width: 200 / instanceDatas.rowsColumns
                                            height: 200 / instanceDatas.rowsColumns
                                            color: "transparent"

                                            Text {
                                                anchors.left: parent.left
                                                anchors.bottom: parent.bottom
                                                text: "" + listNodes.nodeAt(outerCubeId).rankAt(index).getId()
                                                color: "black"
                                                font.pixelSize: 20
                                            }
                                        }
                                    }
                                }
                            ]
                            onPositionChanged: {
                                if(rectangle.load){
                                    if(position != Qt.vector3d(0.0, 0.0, 0.0)){
                                        var id = listNodes.nodeAt(outerCubeId).rankAt(index).getId()
                                        // position of the rank cube in the scene (see Cores3D.qml)
                                        var globalPos = outerCube.position.plus(position.times(outerCube.scale.x));
                                        positionMap[id] = globalPos
                                        rectangle.requestTraceRedraw()
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // Summary modes: arrows of the window's data (Cores3D.qml).
            Model {
                id: lineModelSend
                geometry: CustomLineGeometry{
                    id: customGeoSend
                    cubeHalfSize: rectangle.rankCubeHalfSize
                    lateralOffset: rectangle.arrowLateralOffset
                    directionOffset: rectangle.arrowDirectionOffset
                }
                visible: p2p_send_lines && !rectangle.activityMode
                materials: DefaultMaterial {
                    diffuseColor: "#00D500"
                    emissiveFactor: Qt.vector3d(0.1, 0.5, 0.1)
                    lineWidth: 1.0
                    cullMode: Material.NoCulling
                }
            }
            Model {
                id: lineModelRecv
                geometry: CustomLineGeometry{
                    id: customGeoRecv
                    cubeHalfSize: rectangle.rankCubeHalfSize
                    lateralOffset: -rectangle.arrowLateralOffset
                    directionOffset: rectangle.arrowDirectionOffset
                }
                visible: p2p_recv_lines && !rectangle.activityMode
                materials: DefaultMaterial {
                    diffuseColor: "red"
                    emissiveFactor: Qt.vector3d(0.1, 0.1, 0.1)
                    lineWidth: 2.0
                    cullMode: Material.NoCulling
                }
            }
            Model {
                id: lineModelColl
                geometry: CustomLineGeometry{
                    id: customGeoColl
                    cubeHalfSize: rectangle.rankCubeHalfSize
                    lateralOffset: 0
                    directionOffset: rectangle.arrowDirectionOffset
                }
                visible: coll_lines && !rectangle.activityMode
                materials: DefaultMaterial {
                    depthDrawMode: Material.AlwaysDepthDraw
                    diffuseColor: "black"
                    emissiveFactor: Qt.vector3d(0.05, 0.05, 0.05)
                    lineWidth: 1.2
                    cullMode: Material.NoCulling
                }
            }

            // Activity mode: messages in flight (related / dimmed / selected) and collectives.
            Model {
                geometry: CustomLineGeometry{
                    id: customGeoNormal
                    cubeHalfSize: rectangle.rankCubeHalfSize
                    lateralOffset: 0
                    directionOffset: rectangle.arrowDirectionOffset
                }
                visible: rectangle.activityMode && rectangle.messageArrows
                materials: DefaultMaterial {
                    diffuseColor: "#1f2937"
                    lineWidth: 1.0
                    cullMode: Material.NoCulling
                }
            }
            Model {
                geometry: CustomLineGeometry{
                    id: customGeoDimmed
                    cubeHalfSize: rectangle.rankCubeHalfSize
                    lateralOffset: 0
                    directionOffset: rectangle.arrowDirectionOffset
                }
                visible: rectangle.activityMode && rectangle.messageArrows
                materials: DefaultMaterial {
                    diffuseColor: "#c0c4ca"
                    lineWidth: 1.0
                    cullMode: Material.NoCulling
                }
            }
            Model {
                geometry: CustomLineGeometry{
                    id: customGeoHighlight
                    cubeHalfSize: rectangle.rankCubeHalfSize
                    lateralOffset: 0
                    directionOffset: rectangle.arrowDirectionOffset
                }
                visible: rectangle.activityMode && rectangle.messageArrows
                materials: DefaultMaterial {
                    diffuseColor: "#facc15"
                    emissiveFactor: Qt.vector3d(0.3, 0.25, 0.0)
                    lineWidth: 2.0
                    cullMode: Material.NoCulling
                }
            }
            Model {
                geometry: CustomLineGeometry{
                    id: customGeoStars
                    cubeHalfSize: rectangle.rankCubeHalfSize
                    lateralOffset: 0
                    directionOffset: 0
                }
                visible: rectangle.activityMode && coll_lines
                materials: DefaultMaterial {
                    depthDrawMode: Material.AlwaysDepthDraw
                    diffuseColor: "#3b82f6"
                    lineWidth: 1.2
                    cullMode: Material.NoCulling
                }
            }

            DirectionalLight {
                eulerRotation: Qt.vector3d(250, -30, 0);
                brightness: 0.8
                ambientColor: "#7f7f7f"
            }
        }
    }

    Timer {
       id: updateCheckTimer
       interval: 10
       repeat: false
       onTriggered: {
            if(rectangle.parent.reload){
               rectangle.parent.map = positionMap
               rectangle.parent.reload = false
            } else {
                rectangle.parent.reload = false
                positionMap = rectangle.parent.map
            }
            rectangle.requestTraceRedraw()
       }
   }

    // *** Information bar of the summary modes (Cores3D.qml) ***
    function getHeadingForOption() {
        if (!listNodes || listNodes.count === 0) return "Loading 3D View..."

        switch(option) {
            case "send/recv ratio (per proc)": return "3D Cluster Overview: Send/Recv Ratio per Process"
            case "max send ratio (across all procs)": return "3D Cluster Overview: Max Send Ratio (All Processes)"
            case "max recv ratio (across all procs)": return "3D Cluster Overview: Max Recv Ratio (All Processes)"
            case "wait for late sender (per proc)": return "3D Cluster Overview: Wait for Late Sender"
            case "wait for late recver (per proc)": return "3D Cluster Overview: Wait for Late Receiver"
            default: return "3D Process Communication View"
        }
    }

    function getColorStopsForOption() {
        switch(option) {
            case "send/recv ratio (per proc)":
                return ["#00ff00", "#ff0000"]
            case "max send ratio (across all procs)":
                return ["#ffffff", "#00ff00"]
            case "max recv ratio (across all procs)":
                return ["#ffffff", "#ff0000"]
            case "wait for late sender (per proc)":
                return ["#ffffff", "#0000ff"]
            case "wait for late recver (per proc)":
                return ["#ffffff", "#0000ff"]
            default:
                return ["#ffffff", "#000000"]
        }
    }

    function getAvgValueForOption() {
        if (!listNodes || listNodes.count === 0) return 0

        switch(option) {
            case "send/recv ratio (per proc)": return 50000
            case "max send ratio (across all procs)": return 25000
            case "max recv ratio (across all procs)": return 25000
            default: return 0
        }
    }

    function getMaxValueForOption() {
        if (!listNodes || listNodes.count === 0) return 100

        switch(option) {
            case "send/recv ratio (per proc)": return 100000
            case "max send ratio (across all procs)":
                if(p2p && collective) return Number(listNodes.coll_send_max) + Number(listNodes.p2p_send_max)
                else if(p2p) return Number(listNodes.p2p_send_max)
                else if(collective) return Number(listNodes.coll_send_max)
                return 0
            case "max recv ratio (across all procs)":
                if(p2p && collective) return Number(listNodes.coll_recv_max) + Number(listNodes.p2p_recv_max)
                else if(p2p) return Number(listNodes.p2p_recv_max)
                else if(collective) return Number(listNodes.coll_recv_max)
                return 0
            default: return 100
        }
    }

    function getTooltipForOption() {
        switch(option) {
        case "send/recv ratio (per proc)":
            return "3D Cluster view: Outer cubes = Nodes, inner cubes = Processes\nRatio between sent and received data per process.\n- Green = more sent data\n- Red = more received data\n- Brown/Ochre = Sent and received data are approximately equal\n- White = No MPI communication."
        case "max send ratio (across all procs)":
            return "3D Cluster view: Maximum send ratio across all processes.\n- White = No data\n- Green = Highest amount of sent data"
        case "max recv ratio (across all procs)":
            return "3D Cluster view: Maximum receive ratio across all processes.\n- White = No data\n- Red = Highest amount of received data"
        case "wait for late sender (per proc)":
            return "3D Cluster view: Wait time for late senders per process.\n- White = No wait time\n- Blue = High wait time"
        case "wait for late recver (per proc)":
            return "3D Cluster view: Wait time for late receivers per process.\n- White = No wait time\n- Blue = High wait time"
        default:
            return "3D Process Communication Visualization\n- Mouse wheel = Zoom\n- Drag = Rotate view\n- Click on cube = Focus on process"
        }
    }

   Component.onDestruction: {
       cameraNode.destroy()
       viewport.destroy()
   }
}
