// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

import QtQuick
import QtQuick3D

Item {
    id: view
    // Greater than zero and possibly less than one: you can also zoom out.
    property real zoom: 1
    property real yaw: -35
    property real pitch: 22
    property real panX: 0
    property real panY: 0
    readonly property real unit: 100 // radius of the model in the scene

    function reset() { zoom = 1; yaw = -35; pitch = 22; panX = 0; panY = 0 }
    function zoomBy(factor) { zoom = Math.max(0.3, Math.min(30, zoom * factor)) }

    Connections {
        target: mesh
        function onChanged() { view.reset() }
    }

    View3D {
        id: scene
        objectName: "meshScene"
        anchors.fill: parent
        camera: camera
        environment: SceneEnvironment {
            backgroundMode: SceneEnvironment.Transparent
            antialiasingMode: SceneEnvironment.MSAA
            antialiasingQuality: SceneEnvironment.High
        }
        PerspectiveCamera {
            id: camera
            // Zooming narrows the angle instead of getting closer: you never enter the model.
            readonly property real base: Math.tan(15 * Math.PI / 180) * Math.max(1, scene.height / Math.max(1, scene.width))
            fieldOfView: 2 * Math.atan(base / view.zoom) * 180 / Math.PI
            z: view.unit / Math.sin(15 * Math.PI / 180) * 1.02
            clipNear: z - view.unit * 1.5
            clipFar: z + view.unit * 1.5
            // Lights fixed relative to the viewer.
            DirectionalLight { eulerRotation: Qt.vector3d(-35, -35, 0); brightness: 0.95; ambientColor: Qt.rgba(0.22, 0.22, 0.24, 1) }
            DirectionalLight { eulerRotation: Qt.vector3d(15, 50, 0); brightness: 0.35 }
        }
        Node {
            x: view.panX
            y: view.panY
            eulerRotation.x: view.pitch
            Node {
                eulerRotation.y: view.yaw
                Model {
                    readonly property real factor: view.unit / mesh.radius
                    visible: mesh.active
                    geometry: mesh
                    scale: Qt.vector3d(factor, factor, factor)
                    position: Qt.vector3d(-mesh.center.x * factor, -mesh.center.y * factor, -mesh.center.z * factor)
                    materials: PrincipledMaterial {
                        baseColor: "#b9bbc0"
                        roughness: 0.6
                        metalness: 0
                        cullMode: Material.NoCulling // many models have reversed faces
                    }
                }
            }
        }
    }

    HoverHandler { cursorShape: turn.active || pan.active ? Qt.ClosedHandCursor : Qt.OpenHandCursor }
    TapHandler { onDoubleTapped: view.reset() }
    DragHandler {
        id: turn
        target: null
        acceptedModifiers: Qt.NoModifier
        onTranslationChanged: delta => {
            view.yaw += delta.x * 0.45
            view.pitch = Math.max(-90, Math.min(90, view.pitch + delta.y * 0.45))
        }
    }
    component Pan: DragHandler {
        target: null
        onTranslationChanged: delta => {
            const scale = 2 * camera.z * camera.base / view.zoom / view.height
            view.panX = Math.max(-view.unit, Math.min(view.unit, view.panX + delta.x * scale))
            view.panY = Math.max(-view.unit, Math.min(view.unit, view.panY - delta.y * scale))
        }
    }
    Pan { id: pan; acceptedModifiers: Qt.ShiftModifier }
    Pan { acceptedButtons: Qt.MiddleButton }
    WheelHandler {
        acceptedDevices: PointerDevice.AllDevices // on Wayland the wheel arrives as a touchpad
        target: null
        onWheel: event => view.zoomBy(Math.pow(1.2, event.angleDelta.y / 120))
    }
}
