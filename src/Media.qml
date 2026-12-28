// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

import QtQuick
import QtQuick.Controls as Controls
import QtMultimedia

// Loaded only at the first audio or video.
Item {
    id: root
    SystemPalette { id: palette }

    function clock(ms) {
        const s = Math.floor(ms / 1000)
        const two = n => (n < 10 ? "0" : "") + n
        return (s >= 3600 ? Math.floor(s / 3600) + ":" + two(Math.floor(s / 60) % 60) : Math.floor(s / 60)) + ":" + two(s % 60)
    }

    Rectangle {
        anchors { fill: videoOutput }
        visible: media.hasVideo
        color: "black"
    }
    VideoOutput {
        id: videoOutput
        objectName: "videoOutput"
        anchors { top: parent.top; left: parent.left; right: parent.right; bottom: bar.top }
        visible: media.hasVideo
        Component.onCompleted: media.setVideoOutput(videoOutput)
    }

    Column {
        anchors.horizontalCenter: parent.horizontalCenter
        y: Math.max(12, (bar.y - height) / 2)
        width: parent.width - 48
        visible: !media.hasVideo
        spacing: 12
        Image {
            objectName: "cover"
            anchors.horizontalCenter: parent.horizontalCenter
            width: Math.min(parent.width, Math.max(96, bar.y - 90))
            height: width
            fillMode: Image.PreserveAspectFit
            source: media.coverVersion > 0 ? "image://cover/" + media.coverVersion : fileIcon ? "image://icon/" + fileIcon : ""
            sourceSize: media.coverVersion > 0 ? undefined : Qt.size(256, 256)
        }
        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: media.title || fileName
            textFormat: Text.PlainText
            elide: Text.ElideRight
            font { bold: true; pointSize: Application.font.pointSize * 1.3 }
            color: palette.windowText
        }
        Text {
            width: parent.width
            visible: media.artist !== ""
            horizontalAlignment: Text.AlignHCenter
            text: media.artist
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: palette.windowText
            opacity: 0.65
        }
    }

    Item {
        id: bar
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom; leftMargin: 14; rightMargin: 14 }
        height: 48

        component IconButton: Item {
            property string iconName
            signal clicked
            width: 32
            height: 32
            anchors.verticalCenter: parent.verticalCenter
            Image {
                anchors.centerIn: parent
                width: 22
                height: 22
                sourceSize: Qt.size(22 * Screen.devicePixelRatio, 22 * Screen.devicePixelRatio)
                source: "image://icon/" + parent.iconName + "@" + palette.windowText
                opacity: area.containsMouse ? 1 : 0.8
            }
            MouseArea { id: area; anchors.fill: parent; hoverEnabled: true; onClicked: parent.clicked() }
        }

        IconButton {
            id: playButton
            objectName: "playButton"
            anchors.left: parent.left
            iconName: media.playing ? "media-playback-pause" : "media-playback-start"
            onClicked: media.toggle()
        }
        Text {
            id: elapsed
            anchors { left: playButton.right; leftMargin: 6; verticalCenter: parent.verticalCenter }
            text: root.clock(media.position)
            color: palette.windowText
        }
        Controls.Slider {
            objectName: "seekSlider"
            anchors { left: elapsed.right; right: total.left; leftMargin: 8; rightMargin: 8; verticalCenter: parent.verticalCenter }
            focusPolicy: Qt.NoFocus
            from: 0
            to: Math.max(1, media.duration)
            value: media.position
            onMoved: media.seek(value)
        }
        Text {
            id: total
            anchors { right: muteButton.left; rightMargin: 6; verticalCenter: parent.verticalCenter }
            text: root.clock(media.duration)
            color: palette.windowText
        }
        IconButton {
            id: muteButton
            objectName: "muteButton"
            anchors.right: volume.left
            iconName: media.muted || media.volume === 0 ? "audio-volume-muted" : "audio-volume-high"
            onClicked: media.muted = !media.muted
        }
        Controls.Slider {
            id: volume
            objectName: "volumeSlider"
            anchors { right: parent.right; verticalCenter: parent.verticalCenter }
            width: 80
            focusPolicy: Qt.NoFocus
            value: media.muted ? 0 : media.volume
            onMoved: media.volume = value
        }
    }
}
