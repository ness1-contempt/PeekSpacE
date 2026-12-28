// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

import QtQuick
import QtQuick.Controls as Controls

Rectangle {
    id: root
    SystemPalette { id: palette }
    color: palette.window
    radius: 12
    border.width: 1
    border.color: Qt.alpha(palette.windowText, 0.2)

    function scrollPage(direction) {
        if (comicPages > 0) {
            // When zoomed in, scroll the page; at the bottom, turn it.
            const before = imageView.contentY
            if (zoom > 1)
                scrollBy(imageView, 0, direction * imageView.height * 0.9)
            if (Math.abs(imageView.contentY - before) < 1)
                peek.turnPage(direction)
            return
        }
        const view = pdfView.visible ? pdfView : imageView.visible ? imageView : infoView.visible ? infoView : fontView.visible ? fontView : archiveView.visible ? archiveView : flick
        scrollBy(view, 0, direction * view.height * 0.9)
    }

    // 1 = content fitted to the window. Applies to images and PDFs.
    property real zoom: 1
    // Follows zoom with a short delay: PDFs are redrawn only when it settles.
    property real renderZoom: 1
    onZoomChanged: renderTimer.restart()
    Timer { id: renderTimer; interval: 120; onTriggered: { root.renderZoom = root.zoom; root.renderWidth = pdfView.width } }
    // Width used to draw PDFs while resizing by hand; 0 = the current one.
    property real renderWidth: 0
    // True after the user has resized the window; C++ resets it for every file.
    property bool userSized: false

    function scrollBy(view, dx, dy) {
        const top = view.originY - view.topMargin
        const bottom = view.originY + view.contentHeight + view.bottomMargin - view.height
        view.contentX = clamp(view.contentX + dx, 0, Math.max(0, view.contentWidth - view.width))
        view.contentY = clamp(view.contentY + dy, top, Math.max(top, bottom))
    }
    function clamp(v, lo, hi) { return Math.max(lo, Math.min(hi, v)) }
    // (px, py): point of the view that must stay still under the pointer.
    function zoomBy(factor, px, py) {
        const pdf = pdfView.visible
        if (!pdf && !imageView.visible)
            return
        let next = clamp(zoom * factor, 1, pdf ? 5 : 8)
        if (factor < 1 && next < 1.02) // not when zooming in: touchpads send tiny steps
            next = 1
        if (next === zoom)
            return
        const view = pdf ? pdfView : imageView
        view.cancelFlick()
        const fx = (view.contentX + px) / view.contentWidth
        if (pdf) {
            let i = view.indexAt(view.contentX + px, view.contentY + py)
            if (i < 0) // between two pages
                i = view.page
            const before = view.itemAtIndex(i)
            const fy = before ? (view.contentY + py - before.y) / before.height : 0
            zoom = next
            view.forceLayout()
            const after = view.itemAtIndex(i)
            if (after) {
                const y = after.y + fy * after.height - py
                view.contentY = y
                view.forceLayout()
                view.returnToBounds()
            }
        } else {
            const fy = (view.contentY + py) / view.contentHeight
            zoom = next
            view.contentY = clamp(fy * view.contentHeight - py, 0, view.contentHeight - view.height)
        }
        view.contentX = clamp(fx * view.contentWidth - px, 0, view.contentWidth - view.width)
    }
    function zoomKey(direction) {
        if (mesh.active) {
            if (direction === 0)
                meshView.item.reset()
            else
                meshView.item.zoomBy(direction > 0 ? 1.25 : 0.8)
            return
        }
        const view = pdfView.visible ? pdfView : imageView
        zoomBy(direction === 0 ? 1 / zoom : direction > 0 ? 1.25 : 0.8, view.width / 2, view.height / 2)
    }
    function resetZoom() {
        zoom = 1
        renderTimer.stop()
        renderZoom = 1
        renderWidth = 0
        imageView.contentX = 0
        imageView.contentY = 0
        pdfView.contentX = 0
    }

    // Short notice in place of the information at the top.
    property string notice: ""
    Timer { id: noticeTimer; interval: 3500; onTriggered: root.notice = "" }
    function showNotice(text, sticky) {
        notice = text
        if (text !== "" && !sticky)
            noticeTimer.restart()
        else
            noticeTimer.stop()
    }
    function startEntryDrag(url) {
        if (!bodyDrag.active)
            return
        dragSource.entryUrl = url
        dragSource.ready = true
    }

    readonly property bool menuOpen: textMenu.visible
    function closeMenu() { textMenu.close() }
    function scrollToTop() { flick.contentY = 0 }

    TapHandler {
        acceptedButtons: Qt.RightButton
        gesturePolicy: TapHandler.WithinBounds
        onPressedChanged: if (pressed) textMenu.popup(root, point.position.x, point.position.y)
    }

    // Drags the file to other applications. Never "move": only copy or link.
    Item {
        id: dragSource
        objectName: "dragSource"
        // File taken from an archive list; empty = the file being shown is dragged.
        property string entryUrl: ""
        property bool ready: false
        function begin(active) {
            if (active) {
                entryUrl = ""
                peek.keepInner()
            }
            ready = active
        }
        Drag.active: ready
        Drag.dragType: Drag.Automatic
        // A link to a temporary copy would break: copy only.
        Drag.supportedActions: innerFile || entryUrl !== "" ? Qt.CopyAction : Qt.CopyAction | Qt.LinkAction
        Drag.proposedAction: Qt.CopyAction
        Drag.mimeData: { "text/uri-list": (entryUrl || fileUrl) + "\r\n" }
        Drag.imageSource: entryUrl !== "" ? "image://icon/" + bodyDrag.entryIcon : fileIcon ? "image://icon/" + fileIcon : ""
        Drag.imageSourceSize: Qt.size(64, 64)
    }

    Item {
        id: textDrag
        Drag.dragType: Drag.Automatic
        Drag.supportedActions: Qt.CopyAction
        Drag.imageSource: "image://icon/edit-select-text"
        Drag.imageSourceSize: Qt.size(32, 32)
    }

    Item {
        id: header
        width: parent.width
        height: 44
        Rectangle {
            objectName: "backButton"
            visible: innerFile
            anchors { left: parent.left; leftMargin: 8; verticalCenter: parent.verticalCenter }
            width: 28
            height: 28
            radius: 6
            color: backHover.hovered ? Qt.alpha(palette.highlight, 0.25) : "transparent"
            Image {
                anchors.centerIn: parent
                width: 18
                height: 18
                sourceSize: Qt.size(18 * Screen.devicePixelRatio, 18 * Screen.devicePixelRatio)
                source: innerFile ? "image://icon/go-previous@" + palette.windowText : ""
            }
            HoverHandler { id: backHover; cursorShape: Qt.PointingHandCursor }
            TapHandler { onTapped: peek.goBack() }
        }
        Image {
            id: icon
            anchors { left: parent.left; leftMargin: innerFile ? 44 : 12; verticalCenter: parent.verticalCenter }
            width: 24
            height: 24
            sourceSize: Qt.size(24, 24)
            source: fileIcon ? "image://icon/" + fileIcon : ""
            HoverHandler { cursorShape: Qt.OpenHandCursor }
            DragHandler { id: iconDrag; target: null; onActiveChanged: dragSource.begin(active) }
        }
        Text {
            id: title
            anchors { left: icon.right; leftMargin: 8; verticalCenter: parent.verticalCenter }
            width: Math.min(implicitWidth, parent.width * 0.5)
            text: fileName
            textFormat: Text.PlainText
            elide: Text.ElideMiddle
            font.bold: true
            color: palette.windowText
        }
        Text {
            anchors { right: parent.right; rightMargin: 16; verticalCenter: parent.verticalCenter }
            width: Math.min(implicitWidth, parent.width - title.x - title.width - 36)
            text: root.notice !== "" ? root.notice : (root.zoom > 1 ? i18n("zoom %1%", Math.round(root.zoom * 100)) + " · " : "") + fileInfo
                  + (pdfPages > 0 ? " · " + (sheets ? i18n("sheet %1 of %2", pdfView.page + 1, pdfPages) : i18n("page %1 of %2", pdfView.page + 1, pdfPages)) : "")
                  + (comicPages > 0 ? (fileInfo !== "" ? " · " : "") + i18n("page %1 of %2", comicPage + 1, comicPages) : "")
                  + (archiveShown ? " · " + archive.summary : "")
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: palette.windowText
            opacity: 0.65
        }
        DragHandler { target: null; onActiveChanged: if (active) root.Window.window.startSystemMove() }
    }

    Flickable {
        id: imageView
        objectName: "imageView"
        anchors { top: header.bottom; left: parent.left; right: parent.right; bottom: parent.bottom; margins: 1 }
        visible: imageSource != ""
        clip: true
        contentWidth: width * root.zoom
        contentHeight: height * root.zoom
        boundsBehavior: Flickable.StopAtBounds
        interactive: root.zoom > 1
        onWidthChanged: if (root.zoom > 1) root.scrollBy(imageView, 0, 0)
        onHeightChanged: if (root.zoom > 1) root.scrollBy(imageView, 0, 0)
        Component.onCompleted: peek.wheelOnly(this) // wheel only: dragging is handled by bodyDrag and panDrag
        Image {
            width: imageView.contentWidth
            height: imageView.contentHeight
            source: imageSource
            asynchronous: true
            retainWhileLoading: true
            autoTransform: true
            fillMode: Image.PreserveAspectFit
            // More detail only when needed: large photos take a lot of memory.
            // SVGs must be requested with the right proportions: Qt makes the short side cover the
            // requested size, and a wide, short one would exceed the memory limit. Above 4096 shadows are lost.
            sourceSize: {
                const zoomed = root.renderZoom > 1
                if (vectorSize.width > 0 && vectorSize.height > 0) {
                    const scale = (zoomed ? 4096 : 2560) / Math.max(vectorSize.width, vectorSize.height)
                    return Qt.size(Math.max(1, Math.round(vectorSize.width * scale)), Math.max(1, Math.round(vectorSize.height * scale)))
                }
                return zoomed ? Qt.size(6144, 6144) : Qt.size(2560, 2560)
            }
            Text {
                objectName: "brokenPage"
                visible: comicPages > 0 && parent.status === Image.Error
                anchors.centerIn: parent
                width: parent.width - 40
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                text: i18n("Page %1 is damaged", comicPage + 1)
                color: palette.windowText
            }
        }
    }

    ListView {
        id: pdfView
        objectName: "pdfView"
        property int page: 0
        function updatePage() {
            if (restoring)
                return
            const i = indexAt(contentX + width / 2, contentY + height / 2)
            if (i >= 0) // -1 in the space between two pages
                page = i
            // Point at the top of the view, to be found again when the width changes.
            const top = indexAt(contentX + width / 2, contentY + spacing + 1)
            const item = top >= 0 && !atYBeginning ? itemAtIndex(top) : null
            anchorIndex = item ? top : -1
            anchorFraction = item ? (contentY - item.y) / item.height : 0
        }
        property int anchorIndex: -1
        property real anchorFraction: 0
        property bool restoring: false
        property real lastWidth: 0
        onWidthChanged: {
            if (root.userSized && count > 0) {
                if (root.renderWidth === 0)
                    root.renderWidth = lastWidth
                renderTimer.restart()
                restoring = true
                Qt.callLater(restoreAnchor)
            }
            lastWidth = width
        }
        function restoreAnchor() {
            forceLayout()
            const item = anchorIndex >= 0 ? itemAtIndex(anchorIndex) : null
            if (item)
                contentY = item.y + anchorFraction * item.height
            else
                positionViewAtBeginning()
            root.scrollBy(pdfView, 0, 0)
            restoring = false
            updatePage()
        }
        anchors { top: header.bottom; left: parent.left; right: parent.right; bottom: parent.bottom; margins: 1; bottomMargin: 12 }
        visible: pdfPages > 0
        clip: true
        model: pdfPages
        onModelChanged: { page = 0; positionViewAtBeginning() }
        onContentYChanged: updatePage()
        topMargin: 12
        bottomMargin: 12
        spacing: 12
        cacheBuffer: Math.max(0, height)
        boundsBehavior: Flickable.StopAtBounds
        contentWidth: width * root.zoom
        flickableDirection: Flickable.HorizontalAndVerticalFlick
        Component.onCompleted: peek.wheelOnly(this) // wheel only: dragging is handled by bodyDrag and panDrag
        Controls.ScrollBar.vertical: Controls.ScrollBar {}
        delegate: Item { // ListView forces x = 0: the margin is inside
            id: pageItem
            required property int index
            Component.onCompleted: pdfText.requestPage(index)
            width: pdfView.contentWidth
            height: (width - 24) * peek.pageRatio(index)
            readonly property alias page: pageRect
            Rectangle {
                id: pageRect
                anchors { fill: parent; leftMargin: 12; rightMargin: 12 }
                color: "white"
                border.width: 1
                border.color: Qt.alpha(palette.windowText, 0.2)
                // Real pixels of the page. Very tall pages are drawn in strips, only those near the view.
                readonly property int pixelWidth: Math.max(1, Math.round(((root.renderWidth || pdfView.width) * root.renderZoom - 26) * Screen.devicePixelRatio))
                readonly property int pixelHeight: Math.max(1, Math.round(pixelWidth * peek.pageRatio(pageItem.index)))
                readonly property int tileHeight: 2048 // as in peekspaceplugin.cpp
                readonly property bool tiled: pixelHeight > 8192
                Repeater {
                    model: pageItem.page.tiled ? Math.ceil(pageItem.page.pixelHeight / pageItem.page.tileHeight) : 1
                    Image {
                        required property int index
                        readonly property real ratio: (pageItem.page.width - 2) / pageItem.page.pixelWidth
                        readonly property real stripTop: pageItem.y + y
                        readonly property bool near: !pageItem.page.tiled || (stripTop < pdfView.contentY + pdfView.height * 2 && stripTop + height > pdfView.contentY - pdfView.height)
                        x: 1
                        y: 1 + (pageItem.page.tiled ? index * pageItem.page.tileHeight * ratio : 0)
                        width: pageItem.page.width - 2
                        height: pageItem.page.tiled ? Math.min(pageItem.page.tileHeight, pageItem.page.pixelHeight - index * pageItem.page.tileHeight) * ratio : pageItem.page.height - 2
                        cache: false
                        retainWhileLoading: true
                        source: near ? "image://pdf/" + pdfVersion + "/" + pageItem.index + "/" + (pageItem.page.tiled ? index : -1) : ""
                        sourceSize.width: pageItem.page.pixelWidth
                    }
                }
                Repeater { // selected text
                    model: pdfText.version >= 0 ? pdfText.selectionRects(pageItem.index) : []
                    Rectangle {
                        required property var modelData
                        x: modelData.x * parent.width
                        y: modelData.y * parent.height
                        width: modelData.width * parent.width
                        height: modelData.height * parent.height
                        color: palette.highlight
                        opacity: 0.35
                    }
                }
            }
        }
    }

    // Folders and files without a preview: icon and information from Properties.
    readonly property int infoHeight: infoColumn.height + 48
    // Ideal height, laying out now instead of at the next frame.
    function measureInfo() {
        for (let i = 0; i < infoRepeater.count; i++)
            infoRepeater.itemAt(i).forceLayout()
        infoTable.forceLayout()
        infoColumn.forceLayout()
        return infoColumn.height + 48
    }
    Flickable {
        id: infoView
        objectName: "infoView"
        anchors { top: header.bottom; left: parent.left; right: parent.right; bottom: parent.bottom; margins: 1 }
        visible: infoRows.length > 0
        clip: true
        contentWidth: width
        contentHeight: Math.max(height, root.infoHeight)
        boundsBehavior: Flickable.StopAtBounds
        Component.onCompleted: peek.wheelOnly(this)
        Column {
            id: infoColumn
            objectName: "infoColumn"
            anchors.horizontalCenter: parent.horizontalCenter
            y: Math.max(24, (infoView.height - height) / 2)
            width: root.userSized ? Math.min(500, infoView.width - 32) : 500
            spacing: 14
            Image {
                anchors.horizontalCenter: parent.horizontalCenter
                width: 128
                height: 128
                sourceSize: Qt.size(128 * Screen.devicePixelRatio, 128 * Screen.devicePixelRatio)
                source: fileIcon ? "image://icon/" + fileIcon : ""
            }
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                text: fileName
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                maximumLineCount: 3
                elide: Text.ElideRight
                font { bold: true; pointSize: Application.font.pointSize * 1.3 }
                color: palette.windowText
            }
            Text {
                width: parent.width
                visible: message !== ""
                horizontalAlignment: Text.AlignHCenter
                text: message
                color: palette.windowText
            }
            Column {
                id: infoTable
                width: parent.width
                spacing: 6
                Repeater {
                    id: infoRepeater
                    model: infoRows
                    Row {
                        required property var modelData
                        width: infoColumn.width
                        spacing: 12
                        Text {
                            width: infoColumn.width * 0.32
                            horizontalAlignment: Text.AlignRight
                            text: modelData.label + ":"
                            color: palette.windowText
                            opacity: 0.65
                        }
                        Text {
                            width: infoColumn.width * 0.68 - 12
                            text: modelData.value
                            textFormat: Text.PlainText
                            wrapMode: Text.Wrap
                            maximumLineCount: 3
                            elide: Text.ElideRight
                            color: palette.windowText
                        }
                    }
                }
            }
        }
    }

    Rectangle {
        anchors.fill: fontView
        visible: fontView.visible
        color: palette.base
    }
    Flickable {
        id: fontView
        objectName: "fontView"
        anchors { top: header.bottom; left: parent.left; right: parent.right; bottom: parent.bottom; margins: 1; bottomMargin: 12 }
        visible: fontVersion > 0
        clip: true
        contentWidth: width
        contentHeight: sheet.height
        boundsBehavior: Flickable.StopAtBounds
        Component.onCompleted: peek.wheelOnly(this)
        Controls.ScrollBar.vertical: Controls.ScrollBar {}
        // While resizing by hand the specimen is redrawn only when it settles.
        property int sheetWidth: width
        onWidthChanged: if (root.userSized) sheetTimer.restart(); else sheetWidth = width
        onVisibleChanged: { contentY = 0; sheetWidth = width }
        Timer { id: sheetTimer; interval: 100; onTriggered: { fontView.sheetWidth = fontView.width; root.scrollBy(fontView, 0, 0) } }
        Image {
            id: sheet
            objectName: "fontSheet"
            cache: false
            source: fontVersion > 0 ? "image://font/" + fontVersion + "/" + fontView.sheetWidth + "/" + Screen.devicePixelRatio : ""
            onSourceChanged: fontView.contentY = 0
            width: implicitWidth / Screen.devicePixelRatio
            height: implicitHeight / Screen.devicePixelRatio
        }
    }

    Loader {
        id: mediaView
        objectName: "mediaView"
        anchors { top: header.bottom; left: parent.left; right: parent.right; bottom: parent.bottom; leftMargin: 1; rightMargin: 1 }
        visible: media.active
        active: false // stays loaded after the first audio or video
        source: "Media.qml"
        Connections {
            target: media
            function onChanged() { if (media.active) mediaView.active = true }
        }
    }

    Rectangle {
        anchors.fill: archiveView
        visible: archiveView.visible
        color: palette.base
    }
    ListView {
        id: archiveView
        objectName: "archiveView"
        anchors { top: header.bottom; left: parent.left; right: parent.right; bottom: parent.bottom; margins: 1; bottomMargin: 12 }
        visible: archiveShown
        clip: true
        model: archive
        boundsBehavior: Flickable.StopAtBounds
        Component.onCompleted: peek.wheelOnly(this) // wheel only: dragging drags the archive
        reuseItems: true
        Controls.ScrollBar.vertical: Controls.ScrollBar {}
        // While the list grows the view stays where it is.
        property real keptY: 0
        Connections {
            target: archive
            function onModelAboutToBeReset() { archiveView.keptY = archiveView.contentY }
            function onModelReset() {
                archiveView.forceLayout()
                archiveView.contentY = root.clamp(archiveView.keptY, 0, Math.max(0, archiveView.contentHeight - archiveView.height))
            }
        }
        delegate: Rectangle {
            id: entry
            required property int index
            required property string name
            required property string iconName
            required property int depth
            required property bool dir
            required property bool open
            required property string size
            required property string date
            required property bool locked
            width: archiveView.width
            height: 28
            color: archive.currentRow === index ? Qt.alpha(palette.highlight, 0.35) : entryHover.hovered ? Qt.alpha(palette.highlight, 0.18) : index % 2 ? Qt.alpha(palette.text, 0.035) : "transparent"
            HoverHandler { id: entryHover; cursorShape: entry.dir ? Qt.PointingHandCursor : Qt.ArrowCursor }
            TapHandler { enabled: entry.dir; onTapped: archive.toggle(entry.index) }
            TapHandler { enabled: !entry.dir; onDoubleTapped: peek.openEntry(entry.index) }
            Text {
                id: arrow
                x: 8 + Math.min(entry.depth, 12) * 18
                width: 16
                anchors.verticalCenter: parent.verticalCenter
                horizontalAlignment: Text.AlignHCenter
                text: entry.dir ? "›" : ""
                rotation: entry.open ? 90 : 0
                font.pixelSize: 18
                color: palette.text
                opacity: 0.6
            }
            Image {
                id: entryIcon
                anchors { left: arrow.right; leftMargin: 4; verticalCenter: parent.verticalCenter }
                width: 18
                height: 18
                sourceSize: Qt.size(18 * Screen.devicePixelRatio, 18 * Screen.devicePixelRatio)
                source: "image://icon/" + entry.iconName
            }
            Text {
                anchors { left: entryIcon.right; leftMargin: 7; right: lock.left; rightMargin: 8; verticalCenter: parent.verticalCenter }
                text: entry.name
                textFormat: Text.PlainText
                elide: Text.ElideMiddle
                color: palette.text
            }
            Image {
                id: lock
                anchors { right: sizeText.left; verticalCenter: parent.verticalCenter }
                visible: entry.locked
                width: entry.locked ? 16 : 0
                height: 16
                sourceSize: Qt.size(16 * Screen.devicePixelRatio, 16 * Screen.devicePixelRatio)
                source: entry.locked ? "image://icon/object-locked@" + palette.text : ""
            }
            Text {
                id: sizeText
                anchors { right: dateText.left; verticalCenter: parent.verticalCenter }
                width: 100
                horizontalAlignment: Text.AlignRight
                text: entry.size
                color: palette.text
                opacity: 0.65
            }
            Text {
                id: dateText
                anchors { right: parent.right; rightMargin: 20; verticalCenter: parent.verticalCenter }
                width: 90
                horizontalAlignment: Text.AlignRight
                text: entry.date
                color: palette.text
                opacity: 0.65
            }
        }
    }

    Loader {
        id: meshView
        objectName: "meshView"
        anchors { top: header.bottom; left: parent.left; right: parent.right; bottom: parent.bottom; margins: 1 }
        visible: mesh.active
        active: false // Qt Quick 3D is loaded only at the first model
        source: "Mesh.qml"
        Connections {
            target: mesh
            function onChanged() { if (mesh.active) meshView.active = true }
        }
    }

    Item {
        anchors { top: header.bottom; left: parent.left; right: parent.right; bottom: parent.bottom; rightMargin: pdfView.visible || fontView.visible || archiveView.visible ? 16 : 0; bottomMargin: media.active ? 48 : 0 }
        TapHandler { enabled: media.active; onTapped: media.toggle() }
        visible: !flick.visible
        // At normal size the mouse drags the file; zoomed in, it moves the content (without inertia).
        DragHandler {
            id: bodyDrag
            property string entryIcon: ""
            property bool waiting: false // the file is being extracted
            target: null
            enabled: root.zoom === 1 && !pdfMouse.busy && !mesh.active
            onActiveChanged: {
                if (active && archiveShown) {
                    // From a row that file or folder is dragged; from empty space, the whole archive.
                    const point = archiveView.mapFromItem(parent, centroid.pressPosition.x, centroid.pressPosition.y)
                    const row = archiveView.indexAt(20, point.y + archiveView.contentY)
                    if (row >= 0 && peek.isEntry(row)) {
                        entryIcon = archiveView.itemAtIndex(row).iconName
                        waiting = peek.dragEntry(row)
                        return
                    }
                } else if (!active && waiting) {
                    waiting = false
                    if (!dragSource.ready)
                        peek.cancelEntry() // released before the file was ready
                }
                dragSource.begin(active)
            }
        }
        DragHandler {
            id: panDrag
            target: null
            enabled: root.zoom > 1 && !pdfMouse.busy
            cursorShape: Qt.ClosedHandCursor
            onTranslationChanged: delta => root.scrollBy(pdfView.visible ? pdfView : imageView, -delta.x, -delta.y)
        }
        HoverHandler { enabled: root.zoom > 1; cursorShape: Qt.OpenHandCursor }
        WheelHandler { // leafs through comics: one step, one page
            enabled: comicPages > 0 && root.zoom === 1
            acceptedModifiers: Qt.NoModifier
            acceptedDevices: PointerDevice.AllDevices
            target: null
            property real sum: 0
            property double last: 0
            onWheel: event => {
                const now = Date.now()
                if (now - last < 180) // the touchpad sends dozens of steps per gesture
                    return
                sum += event.angleDelta.y
                if (Math.abs(sum) >= 100) {
                    peek.turnPage(sum < 0 ? 1 : -1)
                    sum = 0
                    last = now
                }
            }
        }
        WheelHandler {
            enabled: !mesh.active
            acceptedModifiers: Qt.ControlModifier
            // On Wayland the mouse wheel also arrives as a touchpad: by default it would be discarded.
            acceptedDevices: PointerDevice.AllDevices
            target: null
            onWheel: event => root.zoomBy(Math.pow(1.2, event.angleDelta.y / 120), event.x, event.y)
        }

        // Takes the mouse only on PDF text: selects, or drags the selection.
        // On the rest of the page bodyDrag and panDrag apply.
        MouseArea {
            id: pdfMouse
            objectName: "pdfMouse"
            property bool busy: false
            property bool onSelection: false
            property bool dragged: false
            property point start
            anchors.fill: parent
            visible: pdfView.visible
            hoverEnabled: true
            preventStealing: true

            // Point on the page, in fractions from 0 to 1; null outside the pages.
            function locate(mx, my) {
                const x = pdfView.contentX + mx
                const y = pdfView.contentY + my
                let page = pdfView.indexAt(x, y)
                if (page < 0) // between two pages
                    page = pdfView.indexAt(x, y - pdfView.spacing - 1)
                const item = page >= 0 ? pdfView.itemAtIndex(page) : null
                return item ? { page: page, x: (x - item.x - 12) / (item.width - 24), y: (y - item.y) / item.height } : null
            }
            function extend() {
                const p = locate(clamped(mouseX, width), clamped(mouseY, height))
                if (p)
                    pdfText.selectTo(p.page, p.x, p.y)
            }
            function clamped(v, size) { return Math.max(1, Math.min(size - 2, v)) }

            onPressed: mouse => {
                const p = locate(mouse.x, mouse.y)
                mouse.accepted = p !== null && pdfText.textAt(p.page, p.x, p.y)
                if (!mouse.accepted) {
                    pdfText.clearSelection()
                    return
                }
                busy = true
                dragged = false
                start = Qt.point(mouse.x, mouse.y)
                onSelection = pdfText.selectionAt(p.page, p.x, p.y)
                if (!onSelection)
                    pdfText.selectFrom(p.page, p.x, p.y)
            }
            onPositionChanged: mouse => {
                if (!pressed) {
                    const p = locate(mouse.x, mouse.y)
                    const text = p !== null && pdfText.textAt(p.page, p.x, p.y)
                    cursorShape = text ? (pdfText.selectionAt(p.page, p.x, p.y) ? Qt.ArrowCursor : Qt.IBeamCursor)
                                       : root.zoom > 1 ? Qt.OpenHandCursor : Qt.ArrowCursor
                } else if (!onSelection) {
                    extend()
                } else if (!dragged && Math.hypot(mouse.x - start.x, mouse.y - start.y) >= Application.styleHints.startDragDistance) {
                    dragged = true
                    textDrag.Drag.mimeData = { "text/plain": pdfText.selectedText() }
                    textDrag.Drag.active = true
                }
            }
            onReleased: {
                if (onSelection && !dragged)
                    pdfText.clearSelection()
                busy = false
            }
            onCanceled: busy = false
            onDoubleClicked: mouse => {
                const p = locate(mouse.x, mouse.y)
                if (p)
                    pdfText.selectWord(p.page, p.x, p.y)
                onSelection = false
                dragged = true
            }
            // Selecting beyond the edge scrolls the page.
            Timer {
                interval: 30
                repeat: true
                running: pdfMouse.busy && pdfMouse.pressed && !pdfMouse.onSelection && (pdfMouse.mouseY < 0 || pdfMouse.mouseY > pdfMouse.height)
                onTriggered: {
                    root.scrollBy(pdfView, 0, pdfMouse.mouseY < 0 ? -20 : 20)
                    pdfMouse.extend()
                }
            }
        }
    }
    Rectangle {
        anchors { fill: flick }
        visible: flick.visible
        color: palette.base
    }
    Flickable {
        id: flick
        anchors { top: header.bottom; left: parent.left; right: parent.right; bottom: parent.bottom; margins: 1; bottomMargin: 12 }
        visible: textView.length > 0
        clip: true
        contentWidth: width
        contentHeight: textView.height
        boundsBehavior: Flickable.StopAtBounds
        Controls.ScrollBar.vertical: Controls.ScrollBar {}

        TextEdit {
            id: textView
            objectName: "textView"
            width: flick.width
            height: Math.max(implicitHeight, flick.height) // clicks also work below a short text
            padding: 14
            readOnly: true
            selectByMouse: true
            persistentSelection: true // the context menu takes the focus
            textFormat: TextEdit.PlainText
            wrapMode: TextEdit.Wrap
            font.family: "monospace"
            color: palette.text
            selectionColor: palette.highlight
            selectedTextColor: palette.highlightedText

            function insideSelection(x, y) {
                if (selectionStart === selectionEnd)
                    return false
                const pos = positionAt(x, y)
                const r = positionToRectangle(pos)
                if (pos < selectionStart || pos > selectionEnd || y < r.y || y > r.y + r.height)
                    return false
                if (pos === selectionStart && x < r.x || pos === selectionEnd && x > r.x)
                    return false
                return Math.abs(x - r.x) < r.height // beyond the end of the line there is no text
            }

            // Takes the mouse only inside the selection, to drag it; elsewhere TextEdit selects.
            MouseArea {
                id: textDragArea
                property point start
                property bool dragged: false
                anchors.fill: parent
                hoverEnabled: true
                preventStealing: true
                cursorShape: Qt.IBeamCursor
                onPressed: mouse => {
                    mouse.accepted = textView.insideSelection(mouse.x, mouse.y)
                    start = Qt.point(mouse.x, mouse.y)
                    dragged = false
                }
                onPositionChanged: mouse => {
                    if (!pressed) {
                        cursorShape = textView.insideSelection(mouse.x, mouse.y) ? Qt.ArrowCursor : Qt.IBeamCursor
                    } else if (!dragged && Math.hypot(mouse.x - start.x, mouse.y - start.y) >= Application.styleHints.startDragDistance) {
                        dragged = true
                        // selectedText separates lines with U+2029
                        textDrag.Drag.mimeData = { "text/plain": textView.selectedText.replace(/\u2029/g, "\n") }
                        textDrag.Drag.active = true
                    }
                }
                onReleased: mouse => {
                    if (!dragged) {
                        textView.deselect()
                        textView.cursorPosition = textView.positionAt(mouse.x, mouse.y)
                    }
                }
            }
        }
    }

    // Read-only: no Cut and Paste.
    Controls.Menu {
        id: textMenu
        objectName: "textMenu"
        width: 290
        component Entry: Controls.MenuItem {
            property bool shown: true
            visible: shown
            height: shown ? implicitHeight : 0
        }
        Entry {
            text: i18n("Copy")
            icon.name: "edit-copy"
            shown: flick.visible
            enabled: textView.selectedText.length > 0
            onTriggered: textView.copy()
        }
        Entry {
            text: pdfText.copyAllowed ? i18n("Copy") : i18n("Copying is not allowed by this PDF")
            icon.name: "edit-copy"
            shown: pdfPages > 0
            enabled: pdfText.copyAllowed && pdfText.hasSelection
            onTriggered: pdfText.copy()
        }
        Entry {
            text: i18n("Select All")
            icon.name: "edit-select-all"
            shown: flick.visible
            onTriggered: textView.selectAll()
        }
        Entry {
            text: i18n("Copy Image")
            icon.name: "edit-copy"
            shown: imageSource != ""
            onTriggered: peek.copyImage()
        }
        Entry {
            text: innerFile ? i18n("Open a Copy (Read-Only)") : i18n("Open with Default Application")
            icon.name: "document-open"
            onTriggered: peek.openFile()
        }
    }

    // The window has no frame: edges and corners to resize it.
    component Edge: MouseArea {
        property int edges
        z: 10
        onPressed: {
            root.userSized = true
            root.Window.window.startSystemResize(edges)
        }
    }
    Edge { edges: Qt.LeftEdge; width: 5; height: parent.height; cursorShape: Qt.SizeHorCursor }
    Edge { edges: Qt.RightEdge; width: 5; height: parent.height; anchors.right: parent.right; cursorShape: Qt.SizeHorCursor }
    Edge { edges: Qt.TopEdge; height: 5; width: parent.width; cursorShape: Qt.SizeVerCursor }
    Edge { edges: Qt.BottomEdge; height: 8; width: parent.width; anchors.bottom: parent.bottom; cursorShape: Qt.SizeVerCursor }
    Edge { edges: Qt.TopEdge | Qt.LeftEdge; width: 12; height: 12; cursorShape: Qt.SizeFDiagCursor }
    Edge { edges: Qt.TopEdge | Qt.RightEdge; width: 12; height: 12; anchors.right: parent.right; cursorShape: Qt.SizeBDiagCursor }
    Edge { edges: Qt.BottomEdge | Qt.LeftEdge; width: 16; height: 16; anchors.bottom: parent.bottom; cursorShape: Qt.SizeBDiagCursor }
    Edge { edges: Qt.BottomEdge | Qt.RightEdge; width: 16; height: 16; anchors { right: parent.right; bottom: parent.bottom } cursorShape: Qt.SizeFDiagCursor }
}
