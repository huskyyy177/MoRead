import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as Dialogs
import MoRead 1.0
import "../components"

Item {
    id: root
    required property var reader
    property bool currentPane: true
    property bool inSplit: false
    readonly property bool compactPane: width < 805
    readonly property bool tinyPane: width < 594
    property string pointerTool: "select"
    readonly property bool pictureBook: reader.fixedLayout && !reader.hasFixedText
    readonly property bool canSelectText: !pictureBook && (!reader.isPdf || !!reader.pdfInfo.canCopy)
    onCanSelectTextChanged: if (!canSelectText && pointerTool === "select") pointerTool = "hand"
    readonly property bool rtlPages: reader.rightToLeftPages
    function turnFromEdge(right) {
        if (right !== rtlPages) reader.nextPage()
        else reader.prevPage()
    }
    signal paneActivated()
    signal shelfRequested()
    signal checkUpdatesRequested()
    signal settingsRequested(int which)
    signal inspectionRequested()
    signal discardPdfApproved(bool windowClose)
    function guardPdf(windowClose) { return pdfTools.guardClose(windowClose) }
    Loader {
        id: cssLoader
        active: false
        sourceComponent: PublicationWindow {
            engine: root.reader
            onClosing: releaseExternal.start()
        }
    }
    Loader {
        id: inlineCss
        active: false
        visible: root.currentPane
        anchors.fill: parent
        z: 2000
        sourceComponent: PublicationHost {
            engine: root.reader
            onDismissed: releaseInline.start()
        }
    }
    Timer {
        id: releaseInline
        interval: 0
        onTriggered: {
            inlineCss.active = false
            if (root.visible && root.currentPane) root.forceActiveFocus()
        }
    }
    Timer { id: releaseExternal; interval: 0; onTriggered: cssLoader.active = false }
    onInSplitChanged: if (inSplit && inlineCss.item) inlineCss.item.finish()
    function openCss(detached = false) {
        if (!reader.publication.supported || inlineCss.active) return
        if (!detached && !cssLoader.active && !inSplit && width >= 610 && height >= 395 &&
                Qt.platform.os === "windows" && Qt.platform.pluginName !== "offscreen") {
            inlineCss.active = true
            if (inlineCss.item) {
                inlineCss.item.forceActiveFocus()
                return
            }
            inlineCss.active = false
        }
        cssLoader.active = true
        if (cssLoader.item) { cssLoader.item.show(); cssLoader.item.raise(); cssLoader.item.requestActivate() }
    }
    OcrPanel {
        id: ocr
        engine: root.reader
        onSettingsRequested: root.settingsRequested(5)
        onCopied: root.toast(qsTranslate("MoRead", "已复制识别文字"), "circle_check")
    }
    PdfTools {
        id: pdfTools
        engine: root.reader
        onInspectionRequested: root.inspectionRequested()
        onDiscardApproved: (windowClose) => root.discardPdfApproved(windowClose)
    }
    ExtensionCenter {
        id: extensionCenter
        engine: root.reader
        onSearchRequested: query => root.searchFor(query)
        onInspectionRequested: root.inspectionRequested()
        onCompleted: (message) => { if (message) root.toast(message, "circle_check") }
    }
    AccessibleReader {
        id: accessibleReader
        engine: root.reader
        onSelected: {
            if (reader.penMode) reader.setPenMode(false)
            root.pointerTool = "select"
            root.forceActiveFocus()
        }
    }
    // A passive handler above the controls sees the initial press even when
    // a MouseArea below immediately accepts it (dragging, writing, menus).
    Item {
        anchors.fill: parent
        z: 900
        enabled: root.inSplit && !root.currentPane
        PointHandler {
            acceptedButtons: Qt.AllButtons
            onActiveChanged: if (active) root.paneActivated()
        }
        WheelHandler {
            blocking: false
            onWheel: (event) => {
                root.paneActivated()
                event.accepted = false
            }
        }
    }

    function chooseTool(tool) {
        if (reader.penMode) reader.setPenMode(false)
        if (reader.recipientPdf) tool = "hand"
        if (tool === "area" && !reader.fixedLayout) tool = "select"
        if (tool === "select" && pictureBook) tool = "area"
        if (tool === "select" && !canSelectText) tool = "hand"
        if (pointerTool !== tool) reader.clearSelection()
        pointerTool = tool
        root.forceActiveFocus()
    }

    property string bookId: ""
    property string activePanel: ""
    property string selColor: "yellow"
    property bool thumbOpen: false
    property bool marginOpen: false
    property bool lookupTab: false
    property var marginStrokes: []
    property var sketchUndo: []
    property string marginTool: "pen"
    property bool marginLoading: false
    property bool marginDirty: false
    property string marginBookId: ""
    property var marginBase: ({})
    readonly property bool dialogOpen: ocr.visible || notePopup.visible || passwordPopup.visible || clearInkPopup.visible || marginConflict.visible
                                       || extraTools.visible || pdfTools.opened || accessibleReader.visible || extensionCenter.opened
    readonly property bool canUseShortcuts: currentPane && visible && !(inlineCss.item && inlineCss.item.visible)
                                            && !library.busy && reader.hasBook && !reader.pdfPasswordRequired
                                            && activePanel.length === 0 && !dialogOpen
                                            && !pageInput.activeFocus && !marginText.activeFocus && !lookupPane.editing
    onThumbOpenChanged: {
        if (thumbOpen && width < 1080) marginOpen = false
        if (thumbOpen) Qt.callLater(thumbList.revealPage)
    }
    onWidthChanged: {
        if (width < 1080 && thumbOpen && marginOpen) thumbOpen = false
    }
    onMarginOpenChanged: {
        if (marginOpen) {
            if (!marginDirty) loadMargin()
            if (width < 1080) thumbOpen = false
            closePanel()
        } else {
            flushMargin()
            root.lookupTab = false
            reader.closeLookup()
            root.forceActiveFocus()
        }
    }

    function openSearchMatch(query, chapter) {
        if (!reader.hasBook || reader.pdfPasswordRequired)
            return
        drawer.searchFor(query, chapter)
        var matches = reader.searchResults
        for (var i = 0; i < matches.length; ++i) {
            if (matches[i].chapter === chapter) {
                reader.goToSearchResult(i)
                return
            }
        }
        if (reader.fixedLayout)
            reader.goToPage(chapter)
        else
            reader.goToChapter(chapter)
    }

    function openLookup() {
        if (!reader.hasSelection) {
            root.lookupTab = true
            root.marginOpen = true
            Qt.callLater(lookupPane.focusQuery)
            return
        }
        if (reader.selectedIsImage || reader.selectedIsPageArea) {
            root.toast(qsTranslate("MoRead", "请选择可查词的文字"), "info")
            return
        }
        reader.lookupText(reader.selectedText)
    }

    function loadMargin() {
        sketchUndo = []
        marginSaveTimer.stop()
        marginBookId = reader.bookId
        marginDirty = false
        var data = marginBookId.length > 0 ? library.marginNote(marginBookId) : ({})
        marginBase = data || ({})
        marginLoading = true
        marginText.text = data && data.text ? data.text : ""
        marginStrokes = (data && data.strokes) ? data.strokes : []
        marginCanvas.requestPaint()
        marginLoading = false
    }

    function rememberSketch() {
        var stack = sketchUndo.slice(-19)
        stack.push(marginStrokes)
        sketchUndo = stack
    }

    function undoSketch() {
        if (sketchUndo.length === 0) return
        marginStrokes = sketchUndo[sketchUndo.length - 1]
        sketchUndo = sketchUndo.slice(0, -1)
        marginCanvas.requestPaint()
        saveMargin()
    }

    function saveMargin() {
        if (marginLoading || !marginBookId)
            return true
        marginDirty = true
        return flushMargin()
    }

    function prepareToLeave(closingWindow) {
        if (inlineCss.item) inlineCss.item.finish()
        if (notePopup.visible && !notePopup.requestClose(closingWindow))
            return false
        return flushMargin()
    }

    function flushMargin() {
        if (marginText.activeFocus && marginText.inputMethodComposing)
            Qt.inputMethod.commit()
        if (!marginDirty || marginLoading || !marginBookId)
            return true
        marginSaveTimer.stop()
        if (marginConflict.visible)
            return false
        var draft = { "text": marginText.text, "strokes": marginStrokes }
        var result = library.saveMarginRevision(marginBookId, marginBase, draft)
        if (!result.ok) {
            marginConflict.other = result.conflict ? result.current : null
            marginConflict.open()
            return false
        }
        marginBase = draft
        marginDirty = false
        return true
    }

    function mergeMargin(other) {
        sketchUndo = []
        var theirs = other.text || ""
        var ours = marginText.text
        var original = marginBase.text || ""
        if (ours === original || theirs.startsWith(ours)) {
            ours = theirs
        } else if (theirs !== original && !ours.startsWith(theirs)) {
            if (original && ours.startsWith(original) && theirs.startsWith(original))
                ours = theirs + "\n" + ours.slice(original.length)
            else
                ours += qsTranslate("MoRead", "\n\n—— 另一窗口的边注 ——\n\n") + theirs
        }
        var strokes = (other.strokes || []).slice()
        var seen = ({})
        for (var stroke of strokes) seen[JSON.stringify(stroke)] = true
        for (var mine of marginStrokes) {
            if (!seen[JSON.stringify(mine)]) strokes.push(mine)
        }
        marginBase = other
        marginLoading = true
        marginText.text = ours
        marginStrokes = strokes
        marginCanvas.requestPaint()
        marginLoading = false
        marginDirty = true
        if (flushMargin()) root.toast(qsTranslate("MoRead", "已合并并保存两份边注"), "circle_check")
    }

    function appendLookupToNote() {
        if (!reader.lookupQuery || reader.lookupQuery.length === 0)
            return
        var body = reader.lookupResult && reader.lookupResult.length > 0 ? reader.lookupResult : ""
        var block = "【" + reader.lookupQuery + "】\n" + body + "\n"
        marginText.text = marginText.text.length > 0 ? (marginText.text + "\n" + block) : block
        saveMargin()
        root.lookupTab = false
        marginText.forceActiveFocus()
        marginText.cursorPosition = marginText.length
    }

    signal backRequested()
    signal fullscreenRequested()
    signal toast(string message, string iconName)

    readonly property var tc: reader.themeColors
    readonly property bool showError: reader.errorMessage.length > 0 && !reader.hasBook && !reader.loading
    readonly property bool loadingBook: reader.loading || (!reader.hasBook && !showError)
    readonly property color softHover: tc.dark ? Qt.rgba(1, 1, 1, 0.09) : Qt.rgba(0, 0, 0, 0.055)
    readonly property color accentTint: root.alpha(tc.accent, tc.dark ? 0.28 : 0.14)
    readonly property color edgeColor: tc.dark ? Qt.lighter(tc.paper, 1.55) : "#2B3A2A1D"

    function alpha(c, a) {
        return Qt.rgba(c.r, c.g, c.b, a)
    }

    function squash(s) {
        return (s || "").replace(/\s+/g, " ").trim()
    }

    function annotColor(key) {
        if (key === "green") return root.tc.dark ? "#7BC892" : "#2F8F5B"
        if (key === "blue") return root.tc.dark ? "#79B8EE" : "#2F75B8"
        if (key === "pink") return root.tc.dark ? "#EE8FAE" : "#C24E7B"
        return root.tc.dark ? "#E8C15C" : "#C08A18"
    }

    function applySelection(type) {
        if (!reader.hasSelection)
            return
        var id = reader.addAnnotationFromSelection(type, root.selColor, "")
        if (id.length > 0) {
            root.toast(type === "underline" ? qsTranslate("MoRead", "已添加下划线") : qsTranslate("MoRead", "已添加高亮"), "highlighter")
            root.selColor = "yellow"
        }
    }

    function annotationById(id) {
        var list = reader.annotations
        for (var i = 0; i < list.length; ++i) {
            if (list[i].id === id)
                return list[i]
        }
        return null
    }

    function saveNote() {
        Qt.inputMethod.commit()
        if (notePopup.editingId.length > 0) {
            if (notePopup.conflict && noteArea.text.trim().length === 0) {
                notePopup.errorText = qsTranslate("MoRead", "请先写下要另存的笔记内容")
                return
            }
            if (notePopup.conflict) {
                if (!reader.saveNoteCopy(notePopup.original, noteArea.text)) {
                    notePopup.errorText = qsTranslate("MoRead", "另存失败，请复制保留文字并检查书库。")
                    return
                }
                root.toast(qsTranslate("MoRead", "已保留原记录并另存笔记"), "highlighter")
                notePopup.finish()
                return
            }
            var current = annotationById(notePopup.editingId)
            if (!current || (current.note || "") !== notePopup.originalText
                || !reader.updateAnnotationNote(notePopup.editingId, noteArea.text)) {
                current = annotationById(notePopup.editingId)
                if (!current || (current.note || "") !== notePopup.originalText) {
                    notePopup.conflict = true
                    notePopup.confirmDiscard = false
                    notePopup.errorText = ""
                    return
                }
                notePopup.errorText = qsTranslate("MoRead", "保存失败，已保留输入。请检查书库后重试。")
                return
            }
            root.toast(qsTranslate("MoRead", "笔记已更新"), "highlighter")
            notePopup.finish()
            return
        }
        if (!reader.hasSelection) {
            notePopup.errorText = qsTranslate("MoRead", "选区已失效，请复制笔记后重新划选。")
            return
        }
        if (noteArea.text.trim().length === 0) {
            notePopup.errorText = qsTranslate("MoRead", "请先写下笔记内容")
            return
        }
        var saved = reader.addAnnotationFromSelection("note", root.selColor, noteArea.text)
        if (saved.length > 0) {
            root.toast(qsTranslate("MoRead", "已保存笔记"), "highlighter")
            root.selColor = "yellow"
            notePopup.finish()
        } else {
            notePopup.errorText = qsTranslate("MoRead", "保存失败，已保留输入。请检查书库后重试。")
        }
    }

    function togglePanel(name) {
        if (activePanel === name) {
            activePanel = ""
            return
        }
        marginOpen = false
        activePanel = name
        if (name === "search")
            Qt.callLater(drawer.focusSearch)
    }

    function openSearchPanel() {
        marginOpen = false
        activePanel = "search"
        Qt.callLater(drawer.focusSearch)
    }

    function searchFor(query) {
        openSearchPanel()
        drawer.searchFor(query)
    }

    function closePanel() {
        activePanel = ""
        root.forceActiveFocus()
    }

    function begin(id) {
        var ok = reader.openBook(id)
        if (!ok && reader.hasBook)
            return false
        bookId = id
        pointerTool = canSelectText ? "select" : "hand"
        thumbOpen = false
        marginOpen = false
        activePanel = ""
        return ok
    }

    Connections {
        target: reader
        function onNotice(text) {
            root.toast(text, "info")
        }
        function onErrorChanged() {
            if (reader.errorMessage.length > 0)
                root.toast(reader.errorMessage, "info")
        }
        function onPasswordChanged() {
            if (reader.recipientPdf && !reader.pdfPasswordRequired && passwordPopup.visible) {
                root.pointerTool = "hand"
                passwordPopup.close()
                root.toast(qsTranslate("MoRead", "已用证书打开 · 只读"), "check")
                return
            }
            if (reader.pdfPasswordRequired && !passwordPopup.visible)
                Qt.callLater(function() {
                    if (reader.pdfPasswordRequired)
                        passwordPopup.open()
                })
        }
        function onOcrChanged() {
            if (root.canSelectText && reader.ocrHere && reader.fixedLayout && root.pointerTool === "hand" && !reader.penMode && !reader.canPan)
                root.pointerTool = "select"
        }
        function onFootnoteChanged() {
            if (reader.footnoteVisible) {
                footnoteScroll.contentY = 0
                footnotePopup.open()
            } else {
                footnotePopup.close()
            }
        }
        function onCurrentPageChanged() {
            if (root.visible && library.preferences.readerAnnouncements) pageAnnouncement.restart()
            if (reader.footnoteVisible)
                reader.closeFootnote()
        }
        function onLookupChanged() {
            if (reader.lookupVisible && (!root.marginOpen || reader.lookupLoading || !marginText.activeFocus)) {
                root.lookupTab = true
                root.marginOpen = true
            }
        }
        function onBookChanged() {
            root.loadMargin()
        }
    }

    // Background.
    Rectangle {
        anchors.fill: parent
        color: root.tc.bg
    }

    // Soft shadow behind the paper card (reflowable books only).
    Rectangle {
        visible: !reader.fixedLayout && reader.hasBook
        anchors.fill: stage
        anchors.leftMargin: 5
        anchors.rightMargin: -5
        anchors.topMargin: 9
        anchors.bottomMargin: -3
        radius: 9
        color: "#1B1108"
        opacity: 0.20
    }

    Timer {
        id: pageAnnouncement
        interval: 360
        onTriggered: if (root.visible && root.currentPane && reader.hasBook && !accessibleReader.visible &&
                         library.preferences.readerAnnouncements && root.Window.window && root.Window.window.active)
            stage.Accessible.announce(reader.title + " · " + reader.locationText)
    }

    // Reading stage.
    Item {
        id: stage
        clip: true
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: topBar.bottom
        anchors.bottom: bottomBar.top
        anchors.leftMargin: thumbPanel.visible && !root.compactPane ? thumbPanel.width + 24 : (root.compactPane ? 10 : 26)
        anchors.rightMargin: marginPanel.visible && !root.compactPane ? marginPanel.width + 22 : (root.compactPane ? 10 : 26)
        anchors.topMargin: 2
        anchors.bottomMargin: 2

        Accessible.role: Accessible.StaticText
        Accessible.name: reader.title + " " + reader.locationText
        Accessible.description: activeFocus ? reader.accessiblePageText : qsTranslate("MoRead", "按 F6 进入键盘文本阅读")
        activeFocusOnTab: true
        Accessible.onPressAction: accessibleReader.open()
        Keys.onReturnPressed: accessibleReader.open()
        PageItem {
            id: pageItem
            anchors.fill: parent
            engine: reader
            Rectangle {
                anchors.fill: parent
                visible: stage.activeFocus
                color: "transparent"
                border.width: 2
                border.color: root.tc.accent
                radius: 5
            }
        }

        MouseArea {
            id: stageMouse
            objectName: "readingStage"
            enabled: !reader.pdfPasswordRequired
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.RightButton
            property real pressX: 0
            property real pressY: 0
            property real lastX: 0
            property real lastY: 0
            property bool dragging: false
            property bool selecting: false
            property bool panning: false
            property bool drawing: false
            property bool erasing: false
            property bool hoverLink: false
            readonly property bool canPan: reader.fixedLayout && reader.canPan
            cursorShape: panning ? Qt.ClosedHandCursor
                         : reader.penMode ? (reader.penEraser ? Qt.PointingHandCursor : Qt.CrossCursor)
                         : hoverLink && !pressed ? Qt.PointingHandCursor
                         : root.pointerTool === "hand" ? Qt.OpenHandCursor
                         : root.pointerTool === "area" ? Qt.CrossCursor : Qt.IBeamCursor
            function movePage(x, y) {
                if (!dragging) return
                if (canPan) reader.panBy(x - lastX, y - lastY)
                else reader.scrollBy(lastY - y)
                lastX = x
                lastY = y
            }
            Timer {
                interval: 20
                repeat: true
                running: stageMouse.selecting && stageMouse.dragging && stageMouse.canPan
                         && (stageMouse.mouseX < 24 || stageMouse.mouseY < 24
                             || stageMouse.mouseX > stageMouse.width - 24 || stageMouse.mouseY > stageMouse.height - 24)
                function shift(p, size) {
                    if (p < 24) return Math.min(20, (24 - p) * 0.55)
                    return p > size - 24 ? -Math.min(20, (p - size + 24) * 0.55) : 0
                }
                onTriggered: {
                    var x = stageMouse.mouseX, y = stageMouse.mouseY
                    reader.panBy(shift(x, stageMouse.width), shift(y, stageMouse.height))
                    reader.updateSelection(x, y)
                }
            }

            onPressed: (mouse) => {
                pressX = mouse.x
                pressY = mouse.y
                lastX = mouse.x
                lastY = mouse.y
                dragging = false
                selecting = false
                panning = false
                drawing = false
                erasing = false
                if (root.activePanel.length > 0 || !reader.hasBook)
                    return
                root.forceActiveFocus()
                if (mouse.button === Qt.LeftButton) {
                    if (reader.penMode) {
                        if (reader.penEraser) {
                            erasing = true
                            reader.eraseInkAt(mouse.x, mouse.y, mouse.x, mouse.y)
                        } else {
                            drawing = reader.beginInk(mouse.x, mouse.y)
                        }
                        return
                    }
                    if (root.pointerTool === "hand" && !(mouse.modifiers & (Qt.ShiftModifier | Qt.ControlModifier))) {
                        panning = true
                    } else {
                        var box = (mouse.modifiers & Qt.ShiftModifier) !== 0
                                  || (root.pointerTool === "area" && !(mouse.modifiers & Qt.ControlModifier))
                        selecting = reader.beginSelection(mouse.x, mouse.y, box)
                    }
                } else if (canPan || mouse.button === Qt.MiddleButton) {
                    panning = true
                }
            }
            onPositionChanged: (mouse) => {
                if (!pressed) {
                    if (!reader.penMode && reader.hasBook && root.activePanel.length === 0)
                        hoverLink = reader.hasLinkAt(mouse.x, mouse.y)
                    else if (hoverLink)
                        hoverLink = false
                    return
                }
                var dx = mouse.x - pressX
                var dy = mouse.y - pressY
                if (Math.abs(dx) > 6 || Math.abs(dy) > 6)
                    dragging = true
                if (erasing) {
                    reader.eraseInkAt(mouse.x, mouse.y, lastX, lastY)
                    lastX = mouse.x
                    lastY = mouse.y
                    return
                }
                if (drawing) {
                    reader.updateInk(mouse.x, mouse.y)
                    return
                }
                if (panning) {
                    movePage(mouse.x, mouse.y)
                    return
                }
                if (selecting) {
                    reader.updateSelection(mouse.x, mouse.y)
                    return
                }
            }
            onReleased: (mouse) => {
                dragging = dragging || Math.abs(mouse.x - pressX) > 5 || Math.abs(mouse.y - pressY) > 5
                if (root.activePanel.length > 0 || !reader.hasBook) {
                    panning = false
                    selecting = false
                    drawing = false
                    erasing = false
                    dragging = false
                    return
                }
                if (erasing) {
                    erasing = false
                    dragging = false
                    return
                }
                if (drawing) {
                    drawing = false
                    var drew = dragging
                    dragging = false
                    if (drew) {
                        reader.updateInk(mouse.x, mouse.y)
                        reader.finishInk()
                    } else
                        reader.cancelInk()
                    return
                }
                if (panning) {
                    movePage(mouse.x, mouse.y)
                    if (!dragging && mouse.button === Qt.LeftButton) {
                        if (!reader.activateLinkAt(mouse.x, mouse.y)) {
                            reader.clearSelection()
                            if (!canPan && root.pictureBook && (mouse.x < width * 0.22 || mouse.x > width * 0.78))
                                root.turnFromEdge(mouse.x > width * 0.5)
                        }
                    } else if (dragging && !canPan && root.pictureBook && mouse.button === Qt.LeftButton
                               && Math.abs(mouse.x - pressX) > Math.max(64, 1.35 * Math.abs(mouse.y - pressY))) {
                        root.turnFromEdge(mouse.x < pressX)
                    }
                    panning = false
                    dragging = false
                    return
                }
                if (selecting) {
                    selecting = false
                    var moved = dragging
                    dragging = false
                    if (!moved) {
                        reader.clearSelection()
                        if (mouse.modifiers & (Qt.ControlModifier | Qt.ShiftModifier)) return
                        if (reader.activateLinkAt(mouse.x, mouse.y))
                            return
                        if (!canPan && root.pointerTool !== "area" && (mouse.x < width * 0.10 || mouse.x > width * 0.90))
                            root.turnFromEdge(mouse.x > width * 0.5)
                        return
                    }
                    reader.updateSelection(mouse.x, mouse.y)
                    reader.finishSelection()
                    return
                }
                if (mouse.button !== Qt.LeftButton || reader.penMode || canPan || root.pointerTool === "area")
                    return
                var dx = mouse.x - pressX
                var dy = mouse.y - pressY
                if (Math.abs(dx) > 64 && Math.abs(dx) > Math.abs(dy) * 1.35) {
                    root.turnFromEdge(dx < 0)
                    return
                }
                if (!dragging && Math.abs(dx) < 8 && Math.abs(dy) < 8) {
                    if (mouse.x < width * 0.22 || mouse.x > width * 0.78) root.turnFromEdge(mouse.x > width * 0.5)
                }
            }
            onCanceled: {
                if (drawing) reader.cancelInk()
                if (selecting) reader.clearSelection()
                drawing = erasing = panning = selecting = dragging = false
            }
            onWheel: (wheel) => {
                if (root.activePanel.length > 0 || !reader.hasBook || drawing || erasing || selecting)
                    return
                var dx = wheel.pixelDelta.x || wheel.angleDelta.x * 0.85
                var dy = wheel.pixelDelta.y || wheel.angleDelta.y * 0.85
                if (wheel.modifiers & Qt.ControlModifier) {
                    if (dy !== 0) reader.zoomAt(wheel.x, wheel.y, dy > 0)
                    wheel.accepted = true
                    return
                }
                // Zoomed PDF / CBZ: the wheel scrolls the zoomed page (Shift for horizontal),
                // never flips pages.
                if (reader.fixedLayout && reader.canPan) {
                    if (wheel.modifiers & Qt.ShiftModifier)
                        reader.panBy(dy || dx, 0)
                    else if (!reader.stripMode && reader.panMaxY <= 0.5)
                        reader.panBy(dx || dy, 0)
                    else
                        reader.panBy(dx, dy)
                    wheel.accepted = true
                    return
                }
                // Everywhere else the wheel scrolls the content smoothly (no page-flip jumps).
                reader.scrollBy(-dy)
                wheel.accepted = true
            }
        }

        // Scrollbars for zoomed PDF / CBZ pages.
        Rectangle {
            id: vbarTrack
            visible: reader.fixedLayout && reader.canPan && reader.panMaxY > 1
            z: 25
            anchors.right: parent.right
            anchors.rightMargin: 4
            anchors.top: parent.top
            anchors.topMargin: 14
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 14
            width: 8
            radius: 4
            color: root.tc.dark ? "#33FFFFFF" : "#22000000"
            readonly property real frac: reader.panMaxY > 0 ? Math.max(0.08, (height) / (height + 2 * reader.panMaxY)) : 1
            Rectangle {
                id: vbarThumb
                objectName: "verticalThumb"
                width: parent.width
                radius: 4
                color: root.tc.accent
                opacity: vbarDrag.pressed ? 0.95 : 0.65
                height: Math.max(36, vbarTrack.height * vbarTrack.frac)
                y: {
                    var range = vbarTrack.height - height
                    var maxP = reader.panMaxY
                    if (maxP <= 0 || range <= 0) return 0
                    return Math.max(0, Math.min(range, (maxP - reader.panY) / (2 * maxP) * range))
                }
                MouseArea {
                    id: vbarDrag
                    anchors.fill: parent
                    anchors.margins: -4
                    cursorShape: Qt.PointingHandCursor
                    property real pressY: 0
                    property real startPan: 0
                    onPressed: (mouse) => {
                        pressY = mapToItem(null, mouse.x, mouse.y).y
                        startPan = reader.panY
                    }
                    onPositionChanged: (mouse) => {
                        if (!pressed) return
                        var gy = mapToItem(null, mouse.x, mouse.y).y
                        var range = vbarTrack.height - vbarThumb.height
                        if (range <= 0) return
                        var dp = (gy - pressY) / range * 2 * reader.panMaxY
                        reader.setPan(reader.panX, startPan - dp)
                    }
                }
            }
        }
        Rectangle {
            id: hbarTrack
            visible: reader.fixedLayout && reader.canPan && reader.panMaxX > 1
            z: 25
            anchors.left: parent.left
            anchors.leftMargin: 14
            anchors.right: parent.right
            anchors.rightMargin: 22
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 4
            height: 8
            radius: 4
            color: root.tc.dark ? "#33FFFFFF" : "#22000000"
            readonly property real frac: reader.panMaxX > 0 ? Math.max(0.08, width / (width + 2 * reader.panMaxX)) : 1
            Rectangle {
                id: hbarThumb
                objectName: "horizontalThumb"
                height: parent.height
                radius: 4
                color: root.tc.accent
                opacity: hbarDrag.pressed ? 0.95 : 0.65
                width: Math.max(36, hbarTrack.width * hbarTrack.frac)
                x: {
                    var range = hbarTrack.width - width
                    var maxP = reader.panMaxX
                    if (maxP <= 0 || range <= 0) return 0
                    return Math.max(0, Math.min(range, (maxP - reader.panX) / (2 * maxP) * range))
                }
                MouseArea {
                    id: hbarDrag
                    anchors.fill: parent
                    anchors.margins: -4
                    cursorShape: Qt.PointingHandCursor
                    property real pressX: 0
                    property real startPan: 0
                    onPressed: (mouse) => {
                        pressX = mapToItem(null, mouse.x, mouse.y).x
                        startPan = reader.panX
                    }
                    onPositionChanged: (mouse) => {
                        if (!pressed) return
                        var gx = mapToItem(null, mouse.x, mouse.y).x
                        var range = hbarTrack.width - hbarThumb.width
                        if (range <= 0) return
                        var dp = (gx - pressX) / range * 2 * reader.panMaxX
                        reader.setPan(startPan - dp, reader.panY)
                    }
                }
            }
        }

        // Hover navigation chevrons.
        Rectangle {
            visible: reader.hasBook && !reader.penMode && !reader.focusMode && root.activePanel.length === 0 && !reader.canPan
                     && (root.rtlPages ? reader.currentPage + reader.spreadStep < reader.totalPages : reader.currentPage > 0)
            anchors.left: parent.left
            anchors.leftMargin: 2
            anchors.verticalCenter: parent.verticalCenter
            width: stage.width < 1020 || reader.activeDual || reader.marginLevel === 0 ? 24 : 38
            height: width
            radius: width / 2
            color: root.tc.dark ? "#CC20252C" : "#E8FFFCF6"
            border.width: 1
            border.color: root.tc.paperEdge
            IconButton {
                anchors.fill: parent
                icon: "chevron_left"
                iconSize: 20
                radius: 20
                iconColor: root.tc.text
                hoverBg: "transparent"
                tooltip: root.rtlPages ? root.keyHint(qsTranslate("MoRead", "下一页"), "nextPage") : root.keyHint(qsTranslate("MoRead", "上一页"), "prevPage")
                onClicked: root.turnFromEdge(false)
            }
        }
        Rectangle {
            visible: reader.hasBook && !reader.penMode && !reader.focusMode && root.activePanel.length === 0 && !reader.canPan
                     && (root.rtlPages ? reader.currentPage > 0 : reader.currentPage + reader.spreadStep < reader.totalPages)
            anchors.right: parent.right
            anchors.rightMargin: 2
            anchors.verticalCenter: parent.verticalCenter
            width: stage.width < 1020 || reader.activeDual || reader.marginLevel === 0 ? 24 : 38
            height: width
            radius: width / 2
            color: root.tc.dark ? "#CC20252C" : "#E8FFFCF6"
            border.width: 1
            border.color: root.tc.paperEdge
            IconButton {
                anchors.fill: parent
                icon: "chevron_right"
                iconSize: 20
                radius: 20
                iconColor: root.tc.text
                hoverBg: "transparent"
                tooltip: root.rtlPages ? root.keyHint(qsTranslate("MoRead", "上一页"), "prevPage") : root.keyHint(qsTranslate("MoRead", "下一页"), "nextPage")
                onClicked: root.turnFromEdge(true)
            }
        }
    }

    // ------------------------------- Top bar -------------------------------
    component ReaderButton: IconButton {
        buttonSize: root.width < 920 ? 28 : (root.width < 1080 ? 32 : 38)
    }

    component PointerButton: Rectangle {
        required property string tool
        required property string title
        required property string symbol
        required property string hint
        readonly property bool chosen: root.pointerTool === tool && !reader.penMode
        readonly property bool withIcon: (root.width >= 910 || root.compactPane) && !root.tinyPane
        width: withIcon ? 62 : 44
        height: root.width < 920 ? 26 : 30
        radius: 7
        color: chosen ? root.tc.accent : toolMouse.containsMouse ? root.softHover : "transparent"
        objectName: "tool_" + tool
        Accessible.name: title
        Accessible.description: hint
        Accessible.role: Accessible.RadioButton
        Accessible.checked: chosen
        Accessible.onPressAction: root.chooseTool(tool)
        activeFocusOnTab: true
        Keys.onReturnPressed: root.chooseTool(tool)
        border.width: activeFocus ? 1 : 0
        border.color: root.tc.text
        Row {
            anchors.centerIn: parent
            spacing: 4
            Icon {
                visible: withIcon
                anchors.verticalCenter: parent.verticalCenter
                name: symbol
                size: 16
                color: chosen ? root.tc.paper : root.tc.text
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: title
                font { family: Theme.uiFont; pixelSize: 12; weight: Font.DemiBold }
                color: chosen ? root.tc.paper : root.tc.text
            }
        }
        MouseArea {
            id: toolMouse
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            hoverEnabled: true
            onClicked: root.chooseTool(tool)
        }
        ToolTip.text: hint
        ToolTip.visible: toolMouse.containsMouse
        ToolTip.delay: 350
    }

    Rectangle {
        id: topBar
        color: root.tc.bg
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: reader.focusMode ? 0 : (root.height < 630 ? 48 : 62)
        visible: !reader.focusMode

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: root.width < 1080 ? 8 : 18
            anchors.rightMargin: root.width < 1080 ? 8 : 16
            spacing: root.width < 1020 ? 2 : 6

            ReaderButton {
                icon: "arrow_left"
                iconSize: 20
                iconColor: root.tc.text
                hoverBg: root.softHover
                tooltip: qsTranslate("MoRead", "返回书架并保留标签 (Ctrl+T)")
                Layout.alignment: Qt.AlignVCenter
                onClicked: root.shelfRequested()
            }

            ReaderButton {
                visible: !root.compactPane && reader.canGoBack
                icon: "chevron_left"
                iconSize: 18
                iconColor: root.tc.text
                hoverBg: root.softHover
                tooltip: root.keyHint(qsTranslate("MoRead", "后退"), "back")
                Layout.alignment: Qt.AlignVCenter
                Layout.leftMargin: 2
                onClicked: reader.goBack()
            }
            ReaderButton {
                visible: !root.compactPane && reader.canGoForward
                icon: "chevron_right"
                iconSize: 18
                iconColor: root.tc.text
                hoverBg: root.softHover
                tooltip: root.keyHint(qsTranslate("MoRead", "前进"), "forward")
                Layout.alignment: Qt.AlignVCenter
                onClicked: reader.goForward()
            }

            Rectangle {
                visible: !root.compactPane
                width: 1
                height: 24
                color: root.tc.paperEdge
                Layout.leftMargin: 4
                Layout.rightMargin: 8
                Layout.alignment: Qt.AlignVCenter
            }

            Column {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                visible: !root.tinyPane
                clip: true
                Layout.alignment: Qt.AlignVCenter
                Layout.rightMargin: 12
                spacing: 1
                Text {
                    width: parent.width
                    text: reader.title.length > 0 ? reader.title : qsTranslate("MoRead", "正在打开…")
                    textFormat: Text.PlainText
                    color: root.tc.text
                    font.family: Theme.uiFont
                    font.pixelSize: 14
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                    maximumLineCount: 1
                }
                Text {
                    width: parent.width
                    textFormat: Text.PlainText
                    text: {
                        if (!reader.hasBook) return ""
                        if (reader.recipientPdf) return qsTranslate("MoRead", "证书加密 PDF · 只读")
                        const author = reader.author === "未知作者" ? qsTranslate("MoRead", "未知作者")
                                     : reader.author === "佚名" ? qsTranslate("MoRead", "佚名") : reader.author
                        var s = author + "  ·  " + reader.formatLabel
                        var ch = reader.currentChapterTitle
                        if (ch.length > 0 && ch !== reader.title)
                            s += "  /  " + ch
                        return s
                    }
                    color: root.tc.muted
                    font.family: Theme.uiFont
                    font.pixelSize: 12
                    elide: Text.ElideRight
                    maximumLineCount: 1
                }
            }

            Rectangle {
                Layout.alignment: Qt.AlignVCenter
                implicitWidth: toolRow.implicitWidth + 6
                implicitHeight: toolRow.implicitHeight + 6
                radius: 10
                color: root.softHover
                Row {
                    id: toolRow
                    anchors.centerIn: parent
                    spacing: 2
                    PointerButton {
                        visible: root.canSelectText
                        tool: "select"; title: qsTranslate("MoRead", "选字"); symbol: "select_text"
                        hint: root.keyHint(qsTranslate("MoRead", "选择文字"), "selectTool") + qsTranslate("MoRead", " · 放大后左键拖选，中键临时平移")
                    }
                    PointerButton {
                        tool: "hand"; title: qsTranslate("MoRead", "拖动"); symbol: "drag_hand"
                        hint: root.keyHint(qsTranslate("MoRead", "拖动页面"), "handTool") + qsTranslate("MoRead", " · 按住 Ctrl 临时选字")
                    }
                    PointerButton {
                        visible: reader.fixedLayout && !reader.recipientPdf
                        tool: "area"; title: qsTranslate("MoRead", "框选"); symbol: "selection_box"
                        hint: root.keyHint(qsTranslate("MoRead", "框选页面区域"), "areaTool") + qsTranslate("MoRead", " · 也可按住 Shift 拖动")
                    }
                }
            }
            Item { visible: root.tinyPane; Layout.fillWidth: true }
            Row {
                Layout.alignment: Qt.AlignVCenter
                spacing: root.width < 1080 ? 1 : 3

                ReaderButton {
                    visible: root.width >= 805
                    icon: "list_tree"
                    iconSize: 19
                    iconColor: root.tc.text
                    hoverBg: root.softHover
                    activeBg: root.accentTint
                    activeColor: root.tc.accent
                    active: root.activePanel === "toc"
                    tooltip: qsTranslate("MoRead", "目录")
                    onClicked: root.togglePanel("toc")
                }
                ReaderButton {
                    visible: !reader.recipientPdf
                    icon: "search"
                    iconSize: 19
                    iconColor: root.tc.text
                    hoverBg: root.softHover
                    activeBg: root.accentTint
                    activeColor: root.tc.accent
                    active: root.activePanel === "search"
                    tooltip: root.keyHint(qsTranslate("MoRead", "全文搜索"), "search")
                    onClicked: root.togglePanel("search")
                }
                ReaderButton {
                    visible: root.width >= 805
                    icon: reader.bookmarked ? "bookmark_check" : "bookmark_plus"
                    iconSize: 19
                    iconColor: root.tc.text
                    hoverBg: root.softHover
                    activeBg: root.accentTint
                    activeColor: root.tc.accent
                    active: reader.bookmarked
                    tooltip: root.keyHint(reader.bookmarked ? qsTranslate("MoRead", "移除当前页书签") : qsTranslate("MoRead", "为当前页添加书签"), "bookmark")
                    onClicked: reader.toggleBookmark()
                }
                ReaderButton {
                    visible: root.width >= 1160
                    icon: "bookmark"
                    iconSize: 19
                    iconColor: root.tc.text
                    hoverBg: root.softHover
                    activeBg: root.accentTint
                    activeColor: root.tc.accent
                    active: root.activePanel === "bookmarks"
                    tooltip: qsTranslate("MoRead", "书签列表")
                    onClicked: root.togglePanel("bookmarks")
                }
                ReaderButton {
                    visible: root.width >= 805
                    icon: "highlighter"
                    iconSize: 19
                    iconColor: root.tc.text
                    hoverBg: root.softHover
                    activeBg: root.accentTint
                    activeColor: root.tc.accent
                    active: root.activePanel === "annotations"
                    tooltip: qsTranslate("MoRead", "标注与笔记 (") + reader.annotationCount + ")"
                    onClicked: root.togglePanel("annotations")
                }
                ReaderButton {
                    visible: root.width >= 805 && !reader.recipientPdf
                    icon: "feather"
                    iconSize: 19
                    iconColor: root.tc.text
                    hoverBg: root.softHover
                    activeBg: root.accentTint
                    activeColor: root.tc.accent
                    active: reader.penMode
                    tooltip: reader.penMode ? qsTranslate("MoRead", "退出画笔 (Esc)") : root.keyHint(qsTranslate("MoRead", "画笔"), "pen")
                    onClicked: reader.setPenMode(!reader.penMode)
                }
                ReaderButton {
                    visible: root.width >= 970
                    icon: "scroll_text"
                    iconSize: 19
                    iconColor: root.tc.text
                    hoverBg: root.softHover
                    activeBg: root.accentTint
                    activeColor: root.tc.accent
                    active: reader.continuous
                    tooltip: root.keyHint(reader.continuous ? qsTranslate("MoRead", "切回分页") : qsTranslate("MoRead", "连续滚动阅读"), "continuous")
                    onClicked: reader.setContinuous(!reader.continuous)
                }
                ReaderButton {
                    visible: root.width >= 1080 && reader.ocrSupported
                    objectName: "ocrButton"
                    icon: "scan_text"
                    iconSize: 19
                    iconColor: root.tc.text
                    hoverBg: root.softHover
                    activeBg: root.accentTint
                    activeColor: root.tc.accent
                    active: reader.ocrHere || (library.ocr.busy && library.ocr.book === reader.bookId)
                    tooltip: active && library.ocr.busy ? library.ocr.status : qsTranslate("MoRead", "文字识别 · 本页与整本")
                    onClicked: ocr.show()
                }
                ReaderButton {
                    visible: !root.compactPane && reader.isPdf && !reader.recipientPdf
                    objectName: "pdfToolsButton"
                    icon: "pdf_edit"
                    iconSize: 19
                    iconColor: root.tc.text
                    hoverBg: root.softHover
                    active: !!reader.pdfInfo.changed
                    tooltip: qsTranslate("MoRead", "PDF 工具 · 内嵌批注、表单、图层与写回 (Ctrl+S)")
                    onClicked: pdfTools.open()
                }
                ReaderButton {
                    visible: !root.compactPane && reader.fixedLayout
                    objectName: "thumbnailToggle"
                    icon: "layers"
                    iconSize: 19
                    iconColor: root.tc.text
                    hoverBg: root.softHover
                    activeBg: root.accentTint
                    activeColor: root.tc.accent
                    active: root.thumbOpen
                    tooltip: qsTranslate("MoRead", "页面缩略图")
                    onClicked: root.thumbOpen = !root.thumbOpen
                }
                ReaderButton {
                    visible: root.width >= 1300
                    icon: "languages"
                    iconSize: 19
                    iconColor: root.tc.text
                    hoverBg: root.softHover
                    tooltip: root.keyHint(qsTranslate("MoRead", "划词查词 / 翻译"), "lookup")
                    onClicked: root.openLookup()
                }
                ReaderButton {
                    visible: !root.compactPane
                    objectName: "marginToggle"
                    icon: "panel_right"
                    iconSize: 19
                    iconColor: root.tc.text
                    hoverBg: root.softHover
                    activeBg: root.accentTint
                    activeColor: root.tc.accent
                    active: root.marginOpen
                    tooltip: qsTranslate("MoRead", "边注栏：划词翻译、打字与手绘")
                    onClicked: root.marginOpen = !root.marginOpen
                }
                ReaderButton {
                    visible: root.width >= 1160 && !reader.recipientPdf
                    icon: "book_audio"
                    iconSize: 19
                    iconColor: root.tc.text
                    hoverBg: root.softHover
                    activeBg: root.accentTint
                    activeColor: root.tc.accent
                    active: reader.speaking
                    tooltip: reader.speaking ? qsTranslate("MoRead", "停止朗读") : qsTranslate("MoRead", "朗读当前页 / 选中文字")
                    onClicked: {
                        if (reader.speaking)
                            reader.stopSpeaking()
                        else if (reader.hasSelection)
                            reader.speakSelection()
                        else
                            reader.speakCurrentPage()
                    }
                }
                ReaderButton {
                    visible: root.width >= 1300
                    icon: "fullscreen"
                    iconSize: 19
                    iconColor: root.tc.text
                    hoverBg: root.softHover
                    active: reader.focusMode
                    tooltip: reader.focusMode ? qsTranslate("MoRead", "退出专注模式 (Esc)") : qsTranslate("MoRead", "专注模式：隐藏全部工具栏")
                    onClicked: reader.setFocusMode(!reader.focusMode)
                }

                Rectangle {
                    visible: !root.compactPane
                    width: 1
                    height: 22
                    color: root.tc.paperEdge
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: 3
                    anchors.rightMargin: 3
                }

                ReaderButton {
                    icon: "minus"
                    iconSize: 17
                    iconColor: root.tc.text
                    hoverBg: root.softHover
                    tooltip: root.keyHint(qsTranslate("MoRead", "缩小"), "zoomOut")
                    onClicked: reader.zoomOut()
                }
                Rectangle {
                    width: 54
                    height: 32
                    radius: 9
                    color: zoomMouse.containsMouse ? root.softHover : "transparent"
                    anchors.verticalCenter: parent.verticalCenter
                    Behavior on color { ColorAnimation { duration: 120 } }
                    Text {
                        anchors.centerIn: parent
                        text: reader.zoomPercent + "%"
                        color: root.tc.text
                        font.family: Theme.uiFont
                        font.pixelSize: 12
                        font.weight: Font.DemiBold
                    }
                    MouseArea {
                        id: zoomMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: reader.resetZoom()
                    }
                    ToolTip.visible: zoomMouse.containsMouse
                    ToolTip.text: root.keyHint(qsTranslate("MoRead", "恢复默认缩放"), "resetZoom")
                                  + (reader.formatLabel === "PDF" && reader.canPan
                                     ? qsTranslate("MoRead", "\n选字工具直接拖选，中键平移，Shift 框选区域") : "")
                    ToolTip.delay: 550
                }
                ReaderButton {
                    icon: "plus"
                    iconSize: 17
                    iconColor: root.tc.text
                    hoverBg: root.softHover
                    tooltip: root.keyHint(qsTranslate("MoRead", "放大"), "zoomIn")
                    onClicked: reader.zoomIn()
                }
                ReaderButton {
                    visible: !root.compactPane && reader.fixedLayout
                    icon: reader.fitWidth ? "shrink" : "expand"
                    iconSize: 17
                    iconColor: root.tc.text
                    hoverBg: root.softHover
                    activeBg: root.accentTint
                    activeColor: root.tc.accent
                    active: reader.fitWidth
                    tooltip: root.keyHint(reader.fitWidth ? qsTranslate("MoRead", "适合页面") : qsTranslate("MoRead", "适合宽度"), "fitWidth")
                    onClicked: reader.setFitWidth(!reader.fitWidth)
                }
                ReaderButton {
                    visible: !root.compactPane && reader.fixedLayout
                    icon: "rotate_ccw"
                    iconSize: 17
                    iconColor: root.tc.text
                    hoverBg: root.softHover
                    tooltip: root.keyHint(qsTranslate("MoRead", "顺时针旋转 90°"), "rotate")
                    onClicked: reader.rotateClockwise()
                }

                Rectangle {
                    visible: !root.compactPane
                    width: 1
                    height: 22
                    color: root.tc.paperEdge
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: 4
                    anchors.rightMargin: 4
                }

                ReaderButton {
                    visible: !root.compactPane
                    objectName: "displaySettings"
                    icon: "settings_2"
                    iconSize: 19
                    iconColor: root.tc.text
                    hoverBg: root.softHover
                    activeBg: root.accentTint
                    activeColor: root.tc.accent
                    active: root.activePanel === "settings"
                    tooltip: qsTranslate("MoRead", "排版与主题")
                    onClicked: root.togglePanel("settings")
                }
                ReaderButton {
                    objectName: "fullscreenToggle"
                    visible: root.width >= 1160
                    icon: (Window.window && Window.window.visibility === Window.FullScreen) ? "minimize_2" : "maximize_2"
                    iconSize: 18
                    iconColor: root.tc.text
                    hoverBg: root.softHover
                    tooltip: qsTranslate("MoRead", "全屏 (F11)")
                    onClicked: root.fullscreenRequested()
                }
                ReaderButton {
                    id: moreButton
                    objectName: "readingMore"
                    icon: "more_horizontal"
                    tooltip: qsTranslate("MoRead", "更多阅读工具")
                    iconColor: root.tc.text
                    hoverBg: root.softHover
                    onClicked: extraTools.popup()
                    Menu {
                        id: extraTools
                        y: moreButton.height + 4
                        x: moreButton.width - width
                        width: 224
                        height: Math.min(implicitHeight, root.height - topBar.height - 16)
                        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
                        modal: true
                        contentItem: ListView {
                            implicitHeight: contentHeight
                            clip: true
                            model: extraTools.contentModel
                            currentIndex: extraTools.currentIndex
                            interactive: contentHeight > height
                            boundsBehavior: Flickable.StopAtBounds
                            ScrollBar.vertical: ScrollBar {}
                        }
                        MenuItem { text: qsTranslate("MoRead", "文本阅读与键盘选字  F6"); enabled: !reader.recipientPdf; onTriggered: accessibleReader.open() }
                        MenuItem { text: qsTranslate("MoRead", "文档检查…  Ctrl+Shift+I"); onTriggered: root.inspectionRequested() }
                        MenuItem { text: qsTranslate("MoRead", "阅读扩展  Ctrl+Shift+P"); onTriggered: extensionCenter.open() }
                        MenuItem { text: qsTranslate("MoRead", "EPUB 原书排版 · CSS"); visible: reader.publication.supported; height: visible ? implicitHeight : 0; onTriggered: root.openCss() }
                        MenuItem { text: qsTranslate("MoRead", "在独立窗口打开原书排版"); visible: reader.publication.supported; height: visible ? implicitHeight : 0; onTriggered: root.openCss(true) }
                        MenuItem { text: qsTranslate("MoRead", "文字识别 · OCR"); enabled: reader.ocrSupported; onTriggered: ocr.show() }
                        MenuItem { text: qsTranslate("MoRead", "PDF 工具与写回"); enabled: reader.isPdf && !reader.recipientPdf; onTriggered: pdfTools.open() }
                        MenuItem { text: qsTranslate("MoRead", "目录"); onTriggered: root.togglePanel("toc") }
                        MenuItem { text: reader.bookmarked ? qsTranslate("MoRead", "移除本页书签") : qsTranslate("MoRead", "添加书签"); onTriggered: reader.toggleBookmark() }
                        MenuItem { text: qsTranslate("MoRead", "书签列表"); onTriggered: root.togglePanel("bookmarks") }
                        MenuItem { text: qsTranslate("MoRead", "标注与笔记"); onTriggered: root.togglePanel("annotations") }
                        MenuItem { text: qsTranslate("MoRead", "应用设置    Ctrl+,"); onTriggered: root.settingsRequested(0) }
                        MenuItem { text: qsTranslate("MoRead", "排版与主题"); onTriggered: root.togglePanel("settings") }
                        MenuItem { text: reader.penMode ? qsTranslate("MoRead", "退出画笔") : qsTranslate("MoRead", "画笔"); enabled: !reader.recipientPdf; onTriggered: reader.setPenMode(!reader.penMode) }
                        MenuItem { text: qsTranslate("MoRead", "划词查词 / 翻译"); onTriggered: root.openLookup() }
                        MenuItem { text: root.marginOpen ? qsTranslate("MoRead", "关闭边注栏") : qsTranslate("MoRead", "打开边注栏"); onTriggered: root.marginOpen = !root.marginOpen }
                        MenuItem {
                            text: reader.speaking ? qsTranslate("MoRead", "停止朗读") : qsTranslate("MoRead", "朗读选区或当前页")
                            enabled: !reader.recipientPdf
                            onTriggered: {
                                if (reader.speaking) reader.stopSpeaking()
                                else if (reader.hasSelection) reader.speakSelection()
                                else reader.speakCurrentPage()
                            }
                        }
                        MenuItem { text: reader.continuous ? qsTranslate("MoRead", "切回分页") : qsTranslate("MoRead", "连续滚动"); onTriggered: reader.setContinuous(!reader.continuous) }
                        MenuItem { text: qsTranslate("MoRead", "页面缩略图"); enabled: reader.fixedLayout; onTriggered: root.thumbOpen = !root.thumbOpen }
                        MenuItem { text: reader.fitWidth ? qsTranslate("MoRead", "适合页面") : qsTranslate("MoRead", "适合宽度"); enabled: reader.fixedLayout; onTriggered: reader.setFitWidth(!reader.fitWidth) }
                        MenuItem { text: qsTranslate("MoRead", "顺时针旋转 90°"); enabled: reader.fixedLayout; onTriggered: reader.rotateClockwise() }
                        MenuItem { text: qsTranslate("MoRead", "后退"); enabled: reader.canGoBack; onTriggered: reader.goBack() }
                        MenuItem { text: qsTranslate("MoRead", "前进"); enabled: reader.canGoForward; onTriggered: reader.goForward() }
                        MenuItem { text: qsTranslate("MoRead", "专注模式"); onTriggered: reader.setFocusMode(true) }
                        MenuItem { text: qsTranslate("MoRead", "切换全屏"); onTriggered: root.fullscreenRequested() }
                    }
                }
            }
        }
    }

    // ------------------------------- Bottom bar -------------------------------
    Item {
        id: bottomBar
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: reader.focusMode ? 0 : (root.height < 630 ? 52 : 64)
        visible: !reader.focusMode

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: root.compactPane ? 12 : 28
            anchors.rightMargin: root.compactPane ? 12 : 30
            anchors.topMargin: 2
            anchors.bottomMargin: root.height < 630 ? 5 : 14
            spacing: root.width < 1050 ? 12 : 20

            Column {
                visible: !root.tinyPane
                Layout.preferredWidth: Math.max(0, Math.min(300, (root.width - 360) * 0.36))
                Layout.alignment: Qt.AlignVCenter
                spacing: 3

                Text {
                    width: parent.width
                    text: {
                        if (!reader.hasBook) return ""
                        if (reader.fixedLayout)
                            return reader.currentChapterTitle
                        if (reader.chapterPageCount > 0)
                            return reader.currentChapterTitle + qsTranslate("MoRead", "  ·  本章 ") + reader.chapterPage + " / " + reader.chapterPageCount
                        return reader.currentChapterTitle
                    }
                    color: root.tc.text
                    font.family: Theme.uiFont
                    font.pixelSize: 12
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                    maximumLineCount: 1
                }

                Row {
                    spacing: 7
                    Text {
                        text: reader.locationText
                        color: root.tc.muted
                        font.family: Theme.uiFont
                        font.pixelSize: 12
                    }
                    Rectangle {
                        visible: root.width >= 1040 && reader.timeLeftText.length > 0
                        width: 3
                        height: 3
                        radius: 1.5
                        color: root.tc.muted
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Text {
                        visible: root.width >= 1040
                        text: reader.timeLeftText
                        color: root.tc.muted
                        font.family: Theme.uiFont
                        font.pixelSize: 12
                    }
                }
            }

            AppSlider {
                id: scrub
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
                Layout.preferredHeight: 28
                from: 0
                objectName: "progressSlider"
                property int requestedPage: 0
                to: Math.max(1, Math.floor((reader.totalPages - 1) / reader.spreadStep) * reader.spreadStep)
                stepSize: Math.max(1, reader.spreadStep)
                snapMode: Slider.SnapAlways
                accentColor: root.tc.accent
                trackColor: root.alpha(root.tc.text, root.tc.dark ? 0.22 : 0.14)
                thumbColor: root.tc.paper
                thumbBorder: root.tc.accent
                enabled: reader.hasBook && reader.totalPages > reader.spreadStep
                onMoved: {
                    requestedPage = Math.round(value)
                    if (!pressed)
                        reader.jumpToPage(requestedPage)
                }
                onPressedChanged: {
                    if (pressed)
                        requestedPage = reader.currentPage
                    else if (reader.hasBook && requestedPage !== reader.currentPage)
                        reader.jumpToPage(requestedPage)
                }
            }

            Binding {
                target: scrub
                property: "value"
                value: reader.currentPage
                when: !scrub.pressed
                restoreMode: Binding.RestoreNone
            }

            RowLayout {
                Layout.alignment: Qt.AlignVCenter
                spacing: 6
                visible: reader.totalPages > 0
                TextField {
                    id: pageInput
                    objectName: "pageInput"
                    Layout.preferredWidth: Math.max(47, String(reader.totalPages).length * 9 + 20)
                    Layout.preferredHeight: 30
                    font.family: Theme.uiFont
                    font.pixelSize: 13
                    color: root.tc.text
                    horizontalAlignment: TextInput.AlignHCenter
                    verticalAlignment: TextInput.AlignVCenter
                    selectByMouse: true
                    maximumLength: 8
                    inputMethodHints: Qt.ImhDigitsOnly
                    validator: RegularExpressionValidator { regularExpression: /[0-9]{0,8}/ }
                    background: Rectangle {
                        radius: 7
                        color: root.tc.paper
                        border.color: pageInput.activeFocus ? root.tc.accent : root.tc.paperEdge
                    }
                    Binding {
                        target: pageInput
                        property: "text"
                        value: String((scrub.pressed ? Math.round(scrub.value) : reader.currentPage) + 1)
                        when: !pageInput.activeFocus
                        restoreMode: Binding.RestoreNone
                    }
                    onActiveFocusChanged: if (activeFocus) selectAll()
                    onAccepted: {
                        var page = Number(text)
                        if (page < 1 || page > reader.totalPages) {
                            root.toast(qsTranslate("MoRead", "请输入 1 到 ") + reader.totalPages + qsTranslate("MoRead", " 之间的页码"), "info")
                            selectAll()
                            return
                        }
                        reader.jumpToPage(page - 1)
                        root.forceActiveFocus()
                    }
                    Keys.onEscapePressed: root.forceActiveFocus()
                    ToolTip.visible: hovered
                    ToolTip.text: qsTranslate("MoRead", "输入页码，按回车跳转 (Ctrl+G)")
                }
                Text {
                    text: (reader.paginating ? qsTranslate("MoRead", "/ 约 ") : "/ ") + reader.totalPages
                    font.family: Theme.uiFont
                    font.pixelSize: 13
                    color: root.tc.muted
                }
            }

            Row {
                Layout.alignment: Qt.AlignVCenter
                spacing: 2
                Text {
                    id: pctNumber
                    text: scrub.pressed ? reader.pagePercent(Math.round(scrub.value)) : reader.progressPercent
                    color: root.tc.accent
                    font.family: Theme.displayFont
                    font.pixelSize: 23
                    font.weight: Font.DemiBold
                    width: 52
                    horizontalAlignment: Text.AlignRight
                }
                Text {
                    text: "%"
                    color: root.tc.muted
                    font.family: Theme.uiFont
                    font.pixelSize: 12
                    anchors.baseline: pctNumber.baseline
                }
            }
        }
    }

    // Loading state.
    Rectangle {
        visible: root.loadingBook
        anchors.left: stage.left
        anchors.right: stage.right
        anchors.top: stage.top
        anchors.bottom: stage.bottom
        radius: 7
        color: root.tc.paper
        border.width: 1
        border.color: root.tc.paperEdge
        z: 20

        Column {
            anchors.centerIn: parent
            spacing: 16
            Icon {
                anchors.horizontalCenter: parent.horizontalCenter
                name: "loader_circle"
                size: 34
                color: root.tc.accent
                RotationAnimator on rotation {
                    from: 0; to: 360; duration: 950; loops: Animation.Infinite; running: root.loadingBook
                }
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTranslate("MoRead", "正在翻开书页…")
                color: root.tc.muted
                font.family: Theme.uiFont
                font.pixelSize: 14
            }
        }
    }

    // Error state.
    Rectangle {
        visible: root.showError
        anchors.left: stage.left
        anchors.right: stage.right
        anchors.top: stage.top
        anchors.bottom: stage.bottom
        radius: 7
        color: root.tc.paper
        border.width: 1
        border.color: root.tc.paperEdge
        z: 21

        Column {
            anchors.centerIn: parent
            width: Math.min(parent.width - 80, 460)
            spacing: 12
            Rectangle {
                anchors.horizontalCenter: parent.horizontalCenter
                width: 68
                height: 68
                radius: 34
                color: root.alpha(root.tc.accent, 0.12)
                Icon { anchors.centerIn: parent; name: "info"; size: 30; color: root.tc.accent }
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTranslate("MoRead", "无法打开这本书")
                color: root.tc.text
                font.family: Theme.displayFont
                font.pixelSize: 24
                font.weight: Font.DemiBold
            }
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                text: reader.errorMessage.length > 0 ? reader.errorMessage : qsTranslate("MoRead", "文件可能已损坏或格式不受支持。")
                textFormat: Text.PlainText
                color: root.tc.muted
                font.family: Theme.uiFont
                font.pixelSize: 13
                lineHeight: 1.5
                wrapMode: Text.Wrap
            }
            Item { width: 1; height: 4 }
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: 10
                PillButton {
                    icon: "arrow_left"
                    text: qsTranslate("MoRead", "返回书架")
                    outline: true
                    primary: false
                    onClicked: root.backRequested()
                }
                PillButton {
                    objectName: "retryOpen"
                    text: qsTranslate("MoRead", "重新打开")
                    onClicked: root.begin(root.bookId)
                }
            }
        }
    }

    // Floating selection toolbar.
    Rectangle {
        id: selectionBar
        visible: reader.hasSelection && reader.hasBook && root.activePanel.length === 0 && !notePopup.opened && !stageMouse.selecting
        z: 35
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.horizontalCenterOffset: Math.max((width - parent.width) / 2, Math.min((parent.width - width) / 2, stage.x + stage.width / 2 - parent.width / 2))
        anchors.bottom: bottomBar.top
        anchors.bottomMargin: 12
        height: 54
        width: Math.min(parent.width - 10, selRow.implicitWidth + 22)
        radius: 17
        color: root.tc.dark ? "#F4262B33" : "#FBFFFCF5"
        border.width: 1
        border.color: root.tc.paperEdge

        Row {
            id: selRow
            scale: Math.min(1, (parent.width - 12) / Math.max(1, implicitWidth))
            anchors.centerIn: parent
            spacing: stage.width < 540 ? 3 : 6

            Text {
                width: 166
                visible: stage.width >= 655
                textFormat: Text.PlainText
                anchors.verticalCenter: parent.verticalCenter
                text: {
                    if (reader.selectedIsPageArea)
                        return qsTranslate("MoRead", "已选择页面区域")
                    if (reader.selectedIsImage)
                        return qsTranslate("MoRead", "已选中图片")
                    var t = root.squash(reader.selectedText)
                    if (t.length === 0)
                        return qsTranslate("MoRead", "拖动选择文字")
                    return "“" + (t.length > 25 ? t.slice(0, 25) + "…" : t) + "”"
                }
                color: root.tc.text
                font.family: Theme.uiFont
                font.pixelSize: 12
                elide: Text.ElideRight
                maximumLineCount: 1
            }
            Rectangle { width: 1; height: 24; color: root.tc.paperEdge; anchors.verticalCenter: parent.verticalCenter }
            Repeater {
                model: [
                    {"key": "yellow", "name": qsTranslate("MoRead", "琥珀")},
                    {"key": "green", "name": qsTranslate("MoRead", "青绿")},
                    {"key": "blue", "name": qsTranslate("MoRead", "天蓝")},
                    {"key": "pink", "name": qsTranslate("MoRead", "樱粉")}
                ]
                delegate: Rectangle {
                    width: 24
                    height: 24
                    radius: 12
                    anchors.verticalCenter: parent.verticalCenter
                    color: root.annotColor(modelData.key)
                    activeFocusOnTab: true
                    Accessible.role: Accessible.RadioButton
                    Accessible.name: modelData.name
                    Accessible.checked: root.selColor === modelData.key
                    Accessible.onPressAction: root.selColor = modelData.key
                    Keys.onReturnPressed: root.selColor = modelData.key
                    opacity: root.selColor === modelData.key ? 1.0 : 0.55
                    border.width: activeFocus ? 3 : root.selColor === modelData.key ? 2 : 0
                    border.color: root.tc.text
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.selColor = modelData.key
                    }
                }
            }
            Rectangle { width: 1; height: 24; color: root.tc.paperEdge; anchors.verticalCenter: parent.verticalCenter }
            IconButton {
                icon: "copy"
                visible: !reader.isPdf || !!reader.pdfInfo.canCopy
                buttonSize: 34
                iconSize: 17
                iconColor: root.tc.text
                hoverBg: root.softHover
                tooltip: qsTranslate("MoRead", "复制选中的文字或图片")
                onClicked: {
                    if (reader.copySelection())
                        root.toast(qsTranslate("MoRead", "已复制到剪贴板"), "copy")
                    else
                        root.toast(qsTranslate("MoRead", "当前选区暂不支持复制"), "info")
                }
            }
            IconButton {
                icon: "highlighter"
                buttonSize: 34
                iconSize: 17
                iconColor: root.tc.text
                hoverBg: root.softHover
                objectName: "highlightSelection"
                tooltip: qsTranslate("MoRead", "高亮")
                onClicked: root.applySelection("highlight")
            }
            Rectangle {
                visible: !reader.selectedIsPageArea
                width: Theme.english ? 74 : 46
                height: 34
                radius: 10
                anchors.verticalCenter: parent.verticalCenter
                color: underlineMouse.containsMouse ? root.softHover : "transparent"
                activeFocusOnTab: true
                border.color: activeFocus ? root.tc.accent : "transparent"
                Accessible.role: Accessible.Button
                Accessible.name: qsTranslate("MoRead", "下划线")
                Accessible.onPressAction: root.applySelection("underline")
                Keys.onReturnPressed: root.applySelection("underline")
                Text {
                    anchors.centerIn: parent
                    text: qsTranslate("MoRead", "下划线")
                    color: root.tc.text
                    font.family: Theme.uiFont
                    font.pixelSize: 12
                    font.weight: Font.DemiBold
                }
                MouseArea {
                    id: underlineMouse
                    objectName: "underlineSelection"
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.applySelection("underline")
                }
            }
            Rectangle {
                width: 40
                height: 34
                radius: 10
                anchors.verticalCenter: parent.verticalCenter
                color: noteMouse.containsMouse ? root.softHover : "transparent"
                activeFocusOnTab: true
                border.color: activeFocus ? root.tc.accent : "transparent"
                Accessible.role: Accessible.Button
                Accessible.name: qsTranslate("MoRead", "添加笔记")
                Accessible.onPressAction: notePopup.openForNew(root.selColor)
                Keys.onReturnPressed: notePopup.openForNew(root.selColor)
                Text {
                    anchors.centerIn: parent
                    text: qsTranslate("MoRead", "笔记")
                    color: root.tc.text
                    font.family: Theme.uiFont
                    font.pixelSize: 12
                    font.weight: Font.DemiBold
                }
                MouseArea {
                    id: noteMouse
                    objectName: "noteSelection"
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: notePopup.openForNew(root.selColor)
                }
            }
            Rectangle {
                width: 40
                height: 34
                radius: 10
                anchors.verticalCenter: parent.verticalCenter
                color: lookupSelMouse.containsMouse ? root.softHover : "transparent"
                activeFocusOnTab: true
                border.color: activeFocus ? root.tc.accent : "transparent"
                Accessible.role: Accessible.Button
                Accessible.name: qsTranslate("MoRead", "划词查词")
                Accessible.onPressAction: root.openLookup()
                Keys.onReturnPressed: root.openLookup()
                Text {
                    anchors.centerIn: parent
                    text: qsTranslate("MoRead", "译")
                    color: root.tc.accent
                    font.family: Theme.uiFont
                    font.pixelSize: 13
                    font.weight: Font.DemiBold
                }
                MouseArea {
                    id: lookupSelMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.openLookup()
                }
                ToolTip.visible: lookupSelMouse.containsMouse
                ToolTip.text: qsTranslate("MoRead", "划词翻译 / 查词（显示在右侧边注栏）")
                ToolTip.delay: 500
            }
            IconButton {
                visible: reader.isPdf && reader.selectedIsPageArea
                objectName: "redactSelection"
                icon: "redact"
                buttonSize: 34
                iconSize: 18
                iconColor: Theme.danger
                hoverBg: root.softHover
                tooltip: qsTranslate("MoRead", "永久涂黑 · 添加到副本")
                onClicked: pdfTools.redactSelection()
            }
            IconButton {
                visible: reader.ocrSupported && (reader.selectedIsPageArea || reader.selectedIsImage)
                objectName: "ocrSelection"
                icon: "scan_text"
                buttonSize: 34
                iconSize: 19
                iconColor: root.tc.accent
                hoverBg: root.softHover
                tooltip: qsTranslate("MoRead", "识别选中图像里的文字")
                onClicked: if (reader.recognizeSelection()) root.toast(qsTranslate("MoRead", "正在本机识别图像…"), "scan_text")
            }
            Repeater {
                model: reader.ocrSupported && (reader.selectedIsPageArea || reader.selectedIsImage)
                       ? [["formula", "sigma", qsTranslate("MoRead", "识别公式为 LaTeX")], ["table", "layout_grid", qsTranslate("MoRead", "识别表格并按行列复制")],
                          ["handwriting", "handwriting", qsTranslate("MoRead", "识别手写与复杂文字")],
                          ["unwarp", "correct_page", qsTranslate("MoRead", "矫正拍摄变形并识别")]] : []
                delegate: IconButton {
                    required property var modelData
                    visible: library.ocr.supports(modelData[0])
                    objectName: "ocr_" + modelData[0]
                    icon: modelData[1]
                    tooltip: modelData[2]
                    buttonSize: 34
                    iconSize: 18
                    iconColor: root.tc.accent
                    hoverBg: root.softHover
                    onClicked: if (reader.recognizeSelection(modelData[0])) root.toast(qsTranslate("MoRead", "正在本机分析所选区域…"), "scan_text")
                }
            }
            IconButton {
                visible: !reader.selectedIsImage
                icon: "ellipsis"
                buttonSize: 32
                iconSize: 16
                iconColor: root.tc.text
                hoverBg: root.softHover
                tooltip: qsTranslate("MoRead", "阅读扩展 · 带出处复制、导出摘录 (Ctrl+Shift+P)")
                onClicked: extensionCenter.open()
            }
            IconButton {
                icon: "x"
                buttonSize: 32
                iconSize: 15
                iconColor: root.tc.muted
                hoverBg: root.softHover
                tooltip: qsTranslate("MoRead", "取消选择 (Esc)")
                onClicked: reader.clearSelection()
            }
        }
    }

    // Floating pen options bar (shown while the freehand pen is active).
    Rectangle {
        id: penBar
        visible: reader.penMode && reader.hasBook && !notePopup.opened
        z: 36
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.horizontalCenterOffset: Math.max((width - parent.width) / 2, Math.min((parent.width - width) / 2, stage.x + stage.width / 2 - parent.width / 2))
        anchors.bottom: bottomBar.top
        anchors.bottomMargin: 12
        height: 54
        width: Math.min(parent.width - 10, penRow.implicitWidth + 34)
        radius: 17
        color: root.tc.dark ? "#F4262B33" : "#FBFFFCF5"
        border.width: 1
        border.color: root.tc.paperEdge

        Row {
            id: penRow
            scale: Math.min(1, (parent.width - 12) / Math.max(1, implicitWidth))
            anchors.centerIn: parent
            spacing: stage.width < 575 ? 3 : 7

            Row {
                visible: stage.width >= 575
                anchors.verticalCenter: parent.verticalCenter
                spacing: 6
                Icon { name: "feather"; size: 17; color: root.tc.accent; anchors.verticalCenter: parent.verticalCenter }
                Text {
                    text: qsTranslate("MoRead", "画笔")
                    color: root.tc.text
                    font.family: Theme.uiFont
                    font.pixelSize: 12
                    font.weight: Font.DemiBold
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
            Rectangle { width: 1; height: 24; color: root.tc.paperEdge; anchors.verticalCenter: parent.verticalCenter }
            Repeater {
                model: [
                    {"key": "yellow", "name": qsTranslate("MoRead", "琥珀")},
                    {"key": "green", "name": qsTranslate("MoRead", "青绿")},
                    {"key": "blue", "name": qsTranslate("MoRead", "天蓝")},
                    {"key": "pink", "name": qsTranslate("MoRead", "樱粉")}
                ]
                delegate: Rectangle {
                    width: 24
                    height: 24
                    radius: 12
                    anchors.verticalCenter: parent.verticalCenter
                    color: root.annotColor(modelData.key)
                    opacity: reader.penColor === modelData.key ? 1.0 : 0.5
                    border.width: reader.penColor === modelData.key ? 2 : 0
                    border.color: root.tc.text
                    MouseArea {
                        id: penColorMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: reader.setPenColor(modelData.key)
                    }
                    ToolTip.visible: penColorMouse.containsMouse
                    ToolTip.text: modelData.name
                    ToolTip.delay: 500
                }
            }
            Rectangle { width: 1; height: 24; color: root.tc.paperEdge; anchors.verticalCenter: parent.verticalCenter }
            Repeater {
                model: [0, 1, 2]
                delegate: Rectangle {
                    width: 28
                    height: 28
                    radius: 9
                    anchors.verticalCenter: parent.verticalCenter
                    color: reader.penWidth === modelData ? root.accentTint : (penWidthMouse.containsMouse ? root.softHover : "transparent")
                    Rectangle {
                        anchors.centerIn: parent
                        width: 5 + modelData * 4
                        height: width
                        radius: width / 2
                        color: root.tc.text
                    }
                    MouseArea {
                        id: penWidthMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: reader.setPenWidth(modelData)
                    }
                }
            }
            Rectangle { width: 1; height: 24; color: root.tc.paperEdge; anchors.verticalCenter: parent.verticalCenter }
            Rectangle {
                width: 56
                height: 30
                radius: 9
                anchors.verticalCenter: parent.verticalCenter
                color: reader.penEraser ? root.tc.accent : (eraserMouse.containsMouse ? root.softHover : "transparent")
                border.width: 1
                border.color: reader.penEraser ? root.tc.accent : root.tc.paperEdge
                Text {
                    anchors.centerIn: parent
                    text: qsTranslate("MoRead", "橡皮擦")
                    color: reader.penEraser ? "#FBF6EA" : root.tc.text
                    font.family: Theme.uiFont
                    font.pixelSize: 12
                    font.weight: Font.DemiBold
                }
                MouseArea {
                    id: eraserMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: reader.setPenEraser(!reader.penEraser)
                }
            }
            Rectangle { width: 1; height: 24; color: root.tc.paperEdge; anchors.verticalCenter: parent.verticalCenter }
            IconButton {
                icon: "rotate_ccw"
                buttonSize: 34
                iconSize: 16
                iconColor: root.tc.text
                hoverBg: root.softHover
                tooltip: qsTranslate("MoRead", "撤销上一笔")
                enabled: reader.canUndoInk
                onClicked: reader.undoInk()
            }
            IconButton {
                icon: "trash"
                buttonSize: 34
                iconSize: 16
                iconColor: root.tc.text
                hoverBg: root.softHover
                danger: true
                tooltip: qsTranslate("MoRead", "清除本页手绘")
                enabled: reader.inkCountOnPage > 0
                onClicked: clearInkPopup.confirm("")
            }
            IconButton {
                icon: "x"
                buttonSize: 32
                iconSize: 15
                iconColor: root.tc.muted
                hoverBg: root.softHover
                tooltip: qsTranslate("MoRead", "退出画笔 (Esc)")
                onClicked: reader.setPenMode(false)
            }
        }
    }

    // Both actions remove persistent annotations.
    Popup {
        id: clearInkPopup
        property string annotationId: ""
        property bool marginOnly: false
        function confirm(id, sketch) {
            annotationId = id
            marginOnly = !!sketch
            open()
        }
        height: 190
        width: 360
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        anchors.centerIn: Overlay.overlay
        padding: 0

        background: Rectangle {
            radius: 16
            color: root.tc.dark ? "#242A33" : "#FFFCF5"
            border.width: 1
            border.color: root.tc.paperEdge
        }

        contentItem: ColumnLayout {
            anchors.fill: parent
            anchors.margins: 20
            spacing: 12
            Text {
                text: clearInkPopup.marginOnly ? qsTranslate("MoRead", "清空边注手绘？")
                      : clearInkPopup.annotationId ? qsTranslate("MoRead", "删除这条标注？") : qsTranslate("MoRead", "清除可见页面的手绘？")
                color: root.tc.text
                font.family: Theme.displayFont
                font.pixelSize: 19
                font.weight: Font.DemiBold
            }
            Text {
                Layout.fillWidth: true
                text: clearInkPopup.marginOnly ? qsTranslate("MoRead", "将清空本书边注栏中的手绘，边注文字和正文标注都会保留。")
                      : clearInkPopup.annotationId ? qsTranslate("MoRead", "这条标注和附带的笔记将一起删除，删除后无法恢复。")
                      : qsTranslate("MoRead", "将移除可见页面上的 ") + reader.inkCountOnPage + qsTranslate("MoRead", " 处手绘笔迹及附带的笔记，其他标注不受影响。")
                color: root.tc.muted
                font.family: Theme.uiFont
                font.pixelSize: 12
                wrapMode: Text.Wrap
                lineHeight: 1.5
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                Item { Layout.fillWidth: true }
                PillButton { text: qsTranslate("MoRead", "取消"); compact: true; primary: false; outline: true; onClicked: clearInkPopup.close() }
                PillButton {
                    objectName: "confirmAnnotationDelete"
                    text: clearInkPopup.annotationId ? qsTranslate("MoRead", "删除") : qsTranslate("MoRead", "清除")
                    compact: true
                    accentColor: root.tc.accent
                    onClicked: {
                        if (clearInkPopup.marginOnly) {
                            root.rememberSketch()
                            root.marginStrokes = []
                            marginCanvas.requestPaint()
                            clearInkPopup.close()
                            root.saveMargin()
                            return
                        }
                        if (clearInkPopup.annotationId) {
                            reader.removeAnnotation(clearInkPopup.annotationId)
                            clearInkPopup.close()
                            return
                        }
                        var n = reader.clearInkOnCurrentPage()
                        clearInkPopup.close()
                        if (n > 0)
                            root.toast(qsTranslate("MoRead", "已清除本页手绘"), "trash")
                    }
                }
            }
        }
    }

    // Slide-in drawer (TOC / search / bookmarks / annotations / settings).
    ReaderDrawer {
        id: drawer
        engine: reader
        keyHints: root.shortcutKeys
        panel: root.activePanel
        onCloseRequested: root.closePanel()
        onToast: (message, iconName) => root.toast(message, iconName)
        onNoteEditRequested: (id, note, colorKey, excerpt, location) => notePopup.openForEdit(id, note, colorKey, excerpt, location)
        onPdfToolsRequested: { root.closePanel(); pdfTools.open() }
        onPublicationRequested: { root.closePanel(); root.openCss() }
        onCheckUpdatesRequested: root.checkUpdatesRequested()
        onSettingsRequested: root.settingsRequested(0)
        onAnnotationDeleteRequested: (id) => clearInkPopup.confirm(id)
    }

    Popup {
        id: marginConflict
        property var other: null
        modal: true
        focus: true
        closePolicy: Popup.NoAutoClose
        anchors.centerIn: Overlay.overlay
        width: Math.min(root.width - 80, 510)
        padding: 22
        Overlay.modal: Rectangle { color: "#661A1208" }
        background: Rectangle {
            radius: 16
            color: root.tc.dark ? "#242A33" : "#FFFCF5"
            border.width: 1
            border.color: root.tc.paperEdge
        }
        contentItem: ColumnLayout {
            spacing: 14
            Text {
                Layout.fillWidth: true
                text: marginConflict.other ? qsTranslate("MoRead", "另一个窗口也修改了边注") : qsTranslate("MoRead", "边注暂时无法保存")
                color: root.tc.text
                font { family: Theme.uiFont; pixelSize: 18; weight: Font.DemiBold }
            }
            Text {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: marginConflict.other
                    ? qsTranslate("MoRead", "书库中的内容尚未被覆盖。合并会保留双方的文字和手绘。也可以单独导出当前草稿，再加载书库中的版本。")
                    : qsTranslate("MoRead", "书籍可能已被移除，或书库暂时不可写。可以继续编辑后重试，也可以将当前文字和手绘另存为 JSON 草稿。")
                color: root.tc.muted
                font { family: Theme.uiFont; pixelSize: 13 }
            }
            Text {
                Layout.fillWidth: true
                visible: marginConflict.other !== null
                text: marginConflict.other ? qsTranslate("MoRead", "另一窗口 · ") + (marginConflict.other.text || qsTranslate("MoRead", "无文字")) : ""
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
                maximumLineCount: 5
                elide: Text.ElideRight
                color: root.tc.text
                font { family: Theme.uiFont; pixelSize: 12 }
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                spacing: 8
                PillButton {
                    text: qsTranslate("MoRead", "继续编辑")
                    primary: false
                    compact: true
                    onClicked: { marginConflict.close(); root.lookupTab = false; root.marginOpen = true; marginText.forceActiveFocus() }
                }
                PillButton {
                    text: qsTranslate("MoRead", "另存草稿")
                    objectName: "exportDraft"
                    compact: true
                    primary: !marginConflict.other
                    onClicked: {
                        var path = library.exportMarginDraft(root.marginBookId, { "text": marginText.text, "strokes": root.marginStrokes })
                        if (path.length > 0) {
                            marginConflict.close()
                            root.loadMargin()
                        } else {
                            root.toast(qsTranslate("MoRead", "无法写入草稿，请先复制边注文字并检查磁盘空间"), "info")
                        }
                    }
                }
                PillButton {
                    visible: marginConflict.other !== null
                    objectName: "mergeMargin"
                    text: qsTranslate("MoRead", "合并并保存")
                    compact: true
                    onClicked: { marginConflict.close(); root.mergeMargin(marginConflict.other) }
                }
            }
        }
    }

    // Note editor popup.
    Popup {
        id: notePopup
        property string editingId: ""
        property string errorText: ""
        property var original: ({})
        property string originalText: ""
        property bool confirmDiscard: false
        property bool closeWindowAfter: false
        property bool conflict: false
        onAboutToShow: {
            errorText = ""
            confirmDiscard = false
            closeWindowAfter = false
            conflict = false
            originalText = noteArea.text
        }
        property string previewText: ""
        property string editLocation: ""
        width: 480
        height: 332
        modal: true
        focus: true
        closePolicy: Popup.NoAutoClose
        anchors.centerIn: Overlay.overlay
        padding: 0

        background: Rectangle {
            radius: 18
            color: root.tc.dark ? "#242A33" : "#FFFCF5"
            border.width: 1
            border.color: root.tc.paperEdge
        }

        function openForNew(colorKey) {
            editingId = ""
            original = ({})
            root.selColor = colorKey || "yellow"
            previewText = reader.selectedIsPageArea ? qsTranslate("MoRead", "页面区域") : (reader.selectedIsImage ? qsTranslate("MoRead", "图片") : reader.selectedText)
            editLocation = ""
            noteArea.text = ""
            open()
            Qt.callLater(function() { noteArea.forceActiveFocus() })
        }

        function openForEdit(id, note, colorKey, excerpt, location) {
            editingId = id
            original = Object.assign({}, root.annotationById(id) || {})
            root.selColor = colorKey || "yellow"
            previewText = excerpt || ""
            editLocation = location || ""
            noteArea.text = note || ""
            open()
            Qt.callLater(function() { noteArea.forceActiveFocus() })
        }

        function requestClose(closingWindow) {
            Qt.inputMethod.commit()
            if (noteArea.text === originalText) {
                close()
                return true
            }
            confirmDiscard = true
            closeWindowAfter = !!closingWindow
            return false
        }

        function resumeEditing() {
            confirmDiscard = false
            closeWindowAfter = false
            noteArea.forceActiveFocus()
        }

        function finish() {
            var exitWindow = closeWindowAfter
            close()
            if (exitWindow)
                Qt.callLater(function() { root.Window.window.close() })
        }

        contentItem: Item {
            Keys.onEscapePressed: (event) => {
                event.accepted = true
                if (notePopup.confirmDiscard) notePopup.resumeEditing()
                else notePopup.requestClose(false)
            }
            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 20
                spacing: 10

                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: notePopup.confirmDiscard ? qsTranslate("MoRead", "笔记还没有保存") : (notePopup.editingId.length > 0 ? qsTranslate("MoRead", "编辑笔记") : qsTranslate("MoRead", "添加笔记"))
                        color: root.tc.text
                        font.family: Theme.displayFont
                        font.pixelSize: 20
                        font.weight: Font.DemiBold
                    }
                    Item { Layout.fillWidth: true }
                    IconButton {
                        icon: "x"
                        buttonSize: 30
                        iconSize: 15
                        iconColor: root.tc.muted
                        hoverBg: root.softHover
                        tooltip: qsTranslate("MoRead", "关闭")
                        onClicked: notePopup.requestClose(false)
                    }
                }

                Text {
                    Layout.fillWidth: true
                    visible: notePopup.previewText.length > 0
                    textFormat: Text.PlainText
                    text: {
                        var t = root.squash(notePopup.previewText)
                        if (t.length > 56)
                            t = t.slice(0, 56) + "…"
                        var loc = notePopup.editLocation.length > 0 ? notePopup.editLocation + "  ·  " : ""
                        return loc + "“" + t + "”"
                    }
                    color: root.tc.muted
                    font.family: Theme.uiFont
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    maximumLineCount: 2
                    elide: Text.ElideRight
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    radius: 12
                    color: root.tc.dark ? "#1D222A" : "#FFFFFF"
                    border.width: 1
                    border.color: noteArea.activeFocus ? root.tc.accent : root.tc.paperEdge
                    ScrollView {
                        anchors.fill: parent
                        anchors.margins: 4
                        TextArea {
                            id: noteArea
                            objectName: "annotationEditor"
                            textFormat: TextEdit.PlainText
                            onTextChanged: {
                                notePopup.errorText = ""
                                if (notePopup.confirmDiscard) notePopup.resumeEditing()
                            }
                            Keys.onPressed: (event) => {
                                if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                                        && (event.modifiers & Qt.ControlModifier)) {
                                    event.accepted = true
                                    root.saveNote()
                                }
                            }
                            color: root.tc.text
                            placeholderText: qsTranslate("MoRead", "写下此刻的想法…")
                            placeholderTextColor: root.tc.muted
                            font.family: Theme.uiFont
                            font.pixelSize: 13
                            wrapMode: TextEdit.Wrap
                            background: null
                            selectByMouse: true
                        }
                    }
                }

                Text {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: notePopup.errorText || (notePopup.conflict ? qsTranslate("MoRead", "另一窗口已修改或删除原标注，可以把当前内容另存为一条笔记。")
                          : notePopup.confirmDiscard ? qsTranslate("MoRead", "放弃修改后，将无法找回这次输入的内容。") : qsTranslate("MoRead", "按 Ctrl + Enter 保存到本书的标注列表"))
                    color: notePopup.errorText || notePopup.conflict || notePopup.confirmDiscard ? (root.tc.dark ? "#FFAA91" : "#AD3929") : root.tc.muted
                    font.family: Theme.uiFont
                    font.pixelSize: 12
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10
                    PillButton {
                        objectName: "discardAnnotationEdit"
                        text: qsTranslate("MoRead", "放弃修改")
                        visible: notePopup.confirmDiscard
                        compact: true
                        primary: false
                        outline: true
                        onClicked: notePopup.finish()
                    }
                    Item { Layout.fillWidth: true }
                    PillButton {
                        objectName: "cancelAnnotationEdit"
                        text: notePopup.confirmDiscard ? qsTranslate("MoRead", "继续编辑") : qsTranslate("MoRead", "取消")
                        compact: true
                        primary: false
                        outline: true
                        onClicked: notePopup.confirmDiscard ? notePopup.resumeEditing() : notePopup.requestClose(false)
                    }
                    PillButton {
                        objectName: "saveAnnotation"
                        text: notePopup.conflict ? qsTranslate("MoRead", "另存笔记") : (notePopup.editingId.length > 0 ? qsTranslate("MoRead", "保存修改") : qsTranslate("MoRead", "保存笔记"))
                        compact: true
                        accentColor: root.tc.accent
                        onClicked: root.saveNote()
                    }
                }
            }
        }
    }

    // PDF page thumbnails panel.
    Rectangle {
        id: thumbPanel
        visible: root.thumbOpen && reader.fixedLayout
        z: 38
        anchors.left: parent.left
        anchors.leftMargin: 14
        anchors.top: topBar.bottom
        anchors.topMargin: 8
        anchors.bottom: bottomBar.top
        anchors.bottomMargin: 12
        width: Math.min(library.preferences.thumbnailWidth, root.width * 0.38)
        radius: 13
        color: root.tc.paper
        border.width: 1
        border.color: root.tc.paperEdge

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 10
            spacing: 6
            RowLayout {
                Layout.fillWidth: true
                Text {
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                    text: (reader.currentPage + 1) + "  /  " + reader.totalPages
                    color: root.tc.text
                    font.family: Theme.uiFont
                    font.pixelSize: 14
                    font.weight: Font.DemiBold
                }

                IconButton {
                    icon: "x"
                    buttonSize: 26
                    iconSize: 13
                    iconColor: root.tc.muted
                    hoverBg: root.softHover
                    tooltip: qsTranslate("MoRead", "关闭")
                    onClicked: root.thumbOpen = false
                }
            }
            ListView {
                id: thumbList
                objectName: "thumbnailList"
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 10
                ScrollBar.vertical: ScrollBar { width: 5 }
                model: thumbPanel.visible ? reader.totalPages : 0
                activeFocusOnTab: true
                Accessible.name: qsTranslate("MoRead", "页面缩略图")
                function revealPage() {
                    // Resetting a ListView model resets its currentIndex to 0,
                    // even if the reader is already on the last page.
                    const page = reader.currentPage
                    if (!root.thumbOpen || page < 0 || page >= count) return
                    currentIndex = page
                    positionViewAtIndex(page, ListView.Center)
                }
                onCountChanged: if (count) Qt.callLater(thumbList.revealPage)
                Connections {
                    target: reader
                    enabled: thumbPanel.visible
                    function onCurrentPageChanged() { Qt.callLater(thumbList.revealPage) }
                }
                Keys.onReturnPressed: if (currentIndex >= 0) reader.jumpToPage(currentIndex)
                Keys.onEnterPressed: if (currentIndex >= 0) reader.jumpToPage(currentIndex)
                delegate: Rectangle {
                    readonly property bool isCurrent: index >= reader.currentPage && index < reader.currentPage + reader.spreadStep
                    readonly property bool keyboardFocus: thumbList.activeFocus && ListView.isCurrentItem
                    Accessible.role: Accessible.ListItem
                    Accessible.name: qsTranslate("MoRead", "第 %1 页").arg(index + 1)
                    Accessible.selected: isCurrent
                    Accessible.onPressAction: reader.jumpToPage(index)
                    objectName: "thumbnail_" + index
                    width: thumbList.width - 6
                    height: thumbImage.height + 34
                    radius: 8
                    color: isCurrent ? root.accentTint : thumbHit.containsMouse ? root.softHover : "transparent"
                    border.width: keyboardFocus ? 2 : isCurrent ? 1.5 : 0
                    border.color: keyboardFocus ? root.tc.text : root.tc.accent
                    Image {
                        id: thumbImage
                        anchors.horizontalCenter: parent.horizontalCenter
                        y: 8
                        width: parent.width - 16
                        height: Math.round(width * (sourceSize.width > 0 ? Math.min(2.2, Math.max(0.45, sourceSize.height / sourceSize.width)) : 1.38))
                        fillMode: Image.PreserveAspectFit
                        asynchronous: true
                        cache: !reader.recipientPdf
                        source: {
                            if (!thumbPanel.visible) return ""
                            // Invalidate the thumbnail binding on view changes.
                            var view = [reader.bookId, reader.rotation, reader.cropMargins, reader.pdfDark]
                            return reader.pdfThumbnail(index, Math.round(width * 1.35))
                        }
                    }
                    Text {
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: 5
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: index + 1
                        color: isCurrent ? root.tc.accent : root.tc.muted
                        font.family: Theme.uiFont
                        font.pixelSize: 12
                        font.weight: isCurrent ? Font.DemiBold : Font.Normal
                    }
                    MouseArea {
                        id: thumbHit
                        hoverEnabled: true
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: reader.jumpToPage(index)
                    }
                }
            }
        }
    }

    Dialogs.FileDialog {
        id: readerIdentity
        title: qsTranslate("MoRead", "请选择收件人的 PFX 或 P12 证书")
        nameFilters: ["PKCS #12 (*.pfx *.p12)"]
        onAccepted: {
            if (passwordPopup.visible && reader.recipientPdf && reader.pdfPasswordRequired) {
                passwordPopup.identity = String(selectedFile)
                pwdField.clear()
                pwdField.forceActiveFocus()
            }
            selectedFile = ""
        }
    }
    // Only the open reader receives a password. Never persist it.
    Popup {
        id: passwordPopup
        objectName: "readerUnlock"
        property string identity: ""
        width: Math.min(root.width - 16, reader.recipientPdf ? 448 : 380)
        height: Math.max(reader.recipientPdf ? 284 : 224, passwordContents.implicitHeight + 40)
        onOpened: {
            if (reader.recipientPdf) chooseIdentity.forceActiveFocus()
            else pwdField.forceActiveFocus()
        }
        onClosed: {
            pwdField.clear()
            identity = ""
            if (reader.recipientBusy) reader.cancelRecipient()
            if (reader.pdfPasswordRequired)
                root.backRequested()
        }
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        anchors.centerIn: Overlay.overlay
        padding: 0
        background: Rectangle {
            radius: 16
            color: root.tc.dark ? "#242A33" : "#FFFCF5"
            border.width: 1
            border.color: root.tc.paperEdge
        }
        contentItem: ColumnLayout {
            id: passwordContents
            anchors.fill: parent
            anchors.margins: 20
            spacing: 12
            Text {
                text: reader.recipientPdf ? qsTranslate("MoRead", "用收件人证书阅读")
                    : reader.isPdf ? qsTranslate("MoRead", "此 PDF 受密码保护") : qsTranslate("MoRead", "此漫画受密码保护")
                color: root.tc.text
                font.family: Theme.displayFont
                font.pixelSize: 18
                font.weight: Font.DemiBold
            }
            Text {
                Layout.fillWidth: true
                textFormat: Text.PlainText
                text: reader.recipientBusy ? qsTranslate("MoRead", "正在隔离进程中打开文档…")
                    : reader.errorMessage.length > 0 ? reader.errorMessage
                    : reader.recipientPdf ? qsTranslate("MoRead", "请选择含匹配私钥的证书。仅显示页面，不保存口令或解密副本。")
                    : qsTranslate("MoRead", "请输入打开密码，仅用于本地解锁，不会被保存或上传")
                color: root.tc.muted
                font.family: Theme.uiFont
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
            RowLayout {
                visible: reader.recipientPdf
                Layout.fillWidth: true
                spacing: 10
                PillButton {
                    id: chooseIdentity
                    objectName: "readerChooseIdentity"
                    text: qsTranslate("MoRead", "选择 PFX / P12")
                    enabled: !reader.recipientBusy
                    compact: true
                    primary: false
                    outline: true
                    onClicked: readerIdentity.open()
                }
                Text {
                    Layout.fillWidth: true
                    textFormat: Text.PlainText
                    text: {
                        if (!passwordPopup.identity) return qsTranslate("MoRead", "尚未选择证书")
                        const name = passwordPopup.identity.split("/").pop()
                        try { return decodeURIComponent(name) } catch (e) { return name }
                    }
                    font.family: Theme.uiFont
                    font.pixelSize: 12
                    color: root.tc.muted
                    elide: Text.ElideMiddle
                }
            }
            Rectangle {
                Layout.fillWidth: true
                height: 38
                radius: 10
                color: root.tc.dark ? "#1D222A" : "#FFFFFF"
                border.width: 1
                border.color: pwdField.activeFocus ? root.tc.accent : root.tc.paperEdge
                TextField {
                    id: pwdField
                    objectName: "pdfPassword"
                    enabled: !reader.recipientBusy
                    maximumLength: 1024
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    verticalAlignment: TextInput.AlignVCenter
                    echoMode: TextInput.Password
                    placeholderText: reader.recipientPdf ? qsTranslate("MoRead", "证书口令（无口令可留空）") : qsTranslate("MoRead", "输入密码")
                    color: root.tc.text
                    background: null
                    font.family: Theme.uiFont
                    font.pixelSize: 13
                    onAccepted: unlockButton.unlockNow()
                }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                Item { Layout.fillWidth: true }
                PillButton { text: qsTranslate("MoRead", "取消"); compact: true; primary: false; outline: true; onClicked: passwordPopup.close() }
                PillButton {
                    id: unlockButton
                    text: reader.recipientPdf ? qsTranslate("MoRead", "只读打开") : qsTranslate("MoRead", "解锁")
                    enabled: !reader.recipientBusy && (!reader.recipientPdf || passwordPopup.identity.length > 0)
                    compact: true
                    accentColor: root.tc.accent
                    function unlockNow() {
                        if (reader.recipientPdf) {
                            if (!passwordPopup.identity) { readerIdentity.open(); return }
                            if (!reader.recipientBusy) reader.unlockRecipient(passwordPopup.identity, pwdField.text)
                            pwdField.clear()
                            return
                        }
                        if (reader.unlockPdf(pwdField.text)) {
                            passwordPopup.close()
                            pwdField.text = ""
                            root.toast(reader.isPdf ? qsTranslate("MoRead", "PDF 已解锁") : qsTranslate("MoRead", "漫画已打开"), "check")
                        } else {
                            pwdField.selectAll()
                            pwdField.forceActiveFocus()
                        }
                    }
                    onClicked: unlockNow()
                }
            }
        }
    }

    // Footnote / endnote popup (reflow internal links).
    Popup {
        id: footnotePopup
        height: Math.min(root.height - 110, footnoteText.implicitHeight + 66)
        width: Math.min(460, root.width - 60)
        modal: false
        focus: false
        closePolicy: Popup.CloseOnPressOutside
        x: Math.round((Overlay.overlay.width - width) / 2)
        y: Overlay.overlay.height - height - 86
        padding: 16
        onClosed: reader.closeFootnote()
        background: Rectangle {
            radius: 14
            color: root.tc.dark ? "#F2242A33" : "#FCFFFCF5"
            border.width: 1
            border.color: root.tc.paperEdge
        }
        contentItem: ColumnLayout {
            spacing: 8
            RowLayout {
                Layout.fillWidth: true
                Icon { name: "text_quote"; size: 15; color: root.tc.accent }
                Text {
                    text: qsTranslate("MoRead", "脚注")
                    color: root.tc.text
                    font.family: Theme.uiFont
                    font.pixelSize: 12
                    font.weight: Font.DemiBold
                }
                Item { Layout.fillWidth: true }
                IconButton {
                    icon: "x"
                    buttonSize: 26
                    iconSize: 13
                    iconColor: root.tc.muted
                    hoverBg: root.softHover
                    tooltip: qsTranslate("MoRead", "关闭")
                    onClicked: footnotePopup.close()
                }
            }
            Flickable {
                id: footnoteScroll
                objectName: "footnoteScroll"
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                contentHeight: footnoteText.implicitHeight
                ScrollBar.vertical: ScrollBar {}
                Text {
                    id: footnoteText
                    width: footnoteScroll.width - 10
                    text: reader.footnoteText
                    textFormat: Text.PlainText
                    color: root.tc.text
                    font.family: Theme.uiFont
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                    lineHeight: 1.4
                }
            }
        }
    }

    // The notebook and translation use the full pane independently.
    Rectangle {
        id: marginPanel
        objectName: "marginPanel"
        visible: root.marginOpen && reader.hasBook
        z: 45
        anchors { right: parent.right; top: topBar.bottom; bottom: bottomBar.top; margins: 10 }
        width: Math.min(library.preferences.marginWidth, root.compactPane ? root.width - 38 : root.width * 0.40)
        radius: 14
        color: root.tc.paper
        border.color: root.tc.paperEdge
        ColumnLayout {
            anchors { fill: parent; margins: marginPanel.width < 310 ? 12 : 16 }
            spacing: marginPanel.height < 400 ? 6 : 11
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 38
                    color: root.alpha(root.tc.accent, root.tc.dark ? .17 : .08)
                    radius: 10
                    RowLayout {
                        anchors { fill: parent; margins: 3 }
                        spacing: 2
                        Repeater {
                            model: [qsTranslate("MoRead", "查词翻译"), qsTranslate("MoRead", "本书边注")]
                            delegate: AbstractButton {
                                id: tab
                                required property int index
                                required property string modelData
                                objectName: index === 0 ? "lookupPageTab" : "marginPageTab"
                                readonly property bool selected: root.lookupTab === (index === 0)
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                Accessible.role: Accessible.PageTab
                                Accessible.name: modelData
                                Accessible.selected: selected
                                onClicked: {
                                    root.lookupTab = index === 0
                                    if (root.lookupTab && !reader.lookupVisible) lookupPane.focusQuery()
                                }
                                contentItem: RowLayout {
                                    spacing: 6
                                    Item { Layout.fillWidth: true }
                                    Icon { name: tab.index === 0 ? "languages" : "feather"; size: 15; color: tab.selected ? root.tc.accent : root.tc.muted }
                                    Text {
                                        text: tab.modelData
                                        color: tab.selected ? root.tc.accent : root.tc.text
                                        font { family: Theme.uiFont; pixelSize: 13; weight: tab.selected ? Font.DemiBold : Font.Normal }
                                    }
                                    Item { Layout.fillWidth: true }
                                }
                                background: Rectangle {
                                    color: tab.selected ? root.tc.paper : "transparent"
                                    radius: 8
                                    border.width: tab.visualFocus ? 1 : 0
                                    border.color: root.tc.accent
                                }
                                HoverHandler { cursorShape: Qt.PointingHandCursor }
                            }
                        }
                    }
                }
                IconButton {
                    icon: "x"; buttonSize: 28; iconSize: 16; iconColor: root.tc.muted
                    hoverBg: root.softHover
                    tooltip: qsTranslate("MoRead", "关闭边注栏 (Esc)")
                    onClicked: root.marginOpen = false
                }
            }
            LookupPane {
                id: lookupPane
                engine: root.reader
                Layout.fillWidth: true
                Layout.fillHeight: true
                visible: root.lookupTab
                onInsertRequested: root.appendLookupToNote()
                onSettingsRequested: root.settingsRequested(1)
            }
            RowLayout {
                Layout.fillWidth: true
                visible: !root.lookupTab
                spacing: 6
                Text {
                    Layout.fillWidth: true
                    text: qsTranslate("MoRead", "随书笔记")
                    font { family: Theme.uiFont; pixelSize: 13; weight: Font.DemiBold }
                    color: root.tc.text
                }
                Icon { name: "circle_check"; size: 13; color: root.tc.accent; visible: !root.marginDirty }
                Text {
                    text: root.marginDirty ? qsTranslate("MoRead", "待保存") : qsTranslate("MoRead", "已自动保存")
                    font { family: Theme.uiFont; pixelSize: 11 }
                    color: root.tc.muted
                }
            }
            Rectangle {
                visible: !root.lookupTab
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 48
                radius: 10
                color: root.tc.dark ? Qt.lighter(root.tc.paper, 1.15) : "#9FFFFFFF"
                border.color: marginText.activeFocus ? root.tc.accent : root.tc.paperEdge
                ScrollView {
                    anchors { fill: parent; margins: 9 }
                    clip: true
                    TextArea {
                        id: marginText
                        objectName: "marginText"
                        textFormat: TextEdit.PlainText
                        color: root.tc.text
                        placeholderText: qsTranslate("MoRead", "写下想法，或从查词页记入释义…")
                        placeholderTextColor: root.tc.muted
                        font.family: Theme.uiFont
                        font.pixelSize: library.preferences.marginFont
                        wrapMode: TextEdit.Wrap
                        selectByMouse: true
                        background: null
                        padding: 2
                        onTextChanged: {
                            if (!root.marginLoading) {
                                root.marginDirty = true
                                marginSaveTimer.restart()
                            }
                        }
                    }
                }
            }

            // Drawing toolbar.
            RowLayout {
                visible: !root.lookupTab
                Layout.fillWidth: true
                spacing: 6
                Rectangle {
                    height: 26
                    Layout.preferredWidth: 52
                    Layout.preferredHeight: 26
                    radius: 8
                    color: root.marginTool === "pen" ? root.tc.accent : "transparent"
                    border.width: 1
                    border.color: root.marginTool === "pen" ? root.tc.accent : root.tc.paperEdge
                    Text {
                        anchors.centerIn: parent
                        text: qsTranslate("MoRead", "手绘")
                        color: root.marginTool === "pen" ? "#FBF6EA" : root.tc.text
                        font.family: Theme.uiFont
                        font.pixelSize: 11
                        font.weight: Font.DemiBold
                    }
                    MouseArea {
                        objectName: "sketchPen"
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.marginTool = "pen"
                    }
                }
                Rectangle {
                    height: 26
                    Layout.preferredWidth: 52
                    Layout.preferredHeight: 26
                    radius: 8
                    color: root.marginTool === "eraser" ? root.tc.accent : "transparent"
                    border.width: 1
                    border.color: root.marginTool === "eraser" ? root.tc.accent : root.tc.paperEdge
                    Text {
                        anchors.centerIn: parent
                        text: qsTranslate("MoRead", "橡皮")
                        color: root.marginTool === "eraser" ? "#FBF6EA" : root.tc.text
                        font.family: Theme.uiFont
                        font.pixelSize: 11
                        font.weight: Font.DemiBold
                    }
                    MouseArea {
                        objectName: "sketchEraser"
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.marginTool = "eraser"
                    }
                }
                Item { Layout.fillWidth: true }
                Text {
                    text: qsTranslate("MoRead", "手绘区")
                    visible: marginPanel.width > 310
                    color: root.tc.muted
                    font.family: Theme.uiFont
                    font.pixelSize: 10
                }
                IconButton {
                    objectName: "undoSketch"
                    icon: "rotate_ccw"
                    buttonSize: 26
                    iconSize: 14
                    iconColor: root.tc.muted
                    hoverBg: root.softHover
                    tooltip: qsTranslate("MoRead", "撤销上次边注手绘操作")
                    enabled: root.sketchUndo.length > 0
                    onClicked: root.undoSketch()
                }
                IconButton {
                    objectName: "clearSketch"
                    icon: "trash"
                    buttonSize: 26
                    iconSize: 13
                    iconColor: root.tc.muted
                    hoverBg: root.softHover
                    tooltip: qsTranslate("MoRead", "清空手绘")
                    enabled: root.marginStrokes.length > 0
                    onClicked: clearInkPopup.confirm("", true)
                }
            }
            Canvas {
                id: marginCanvas
                visible: !root.lookupTab
                onVisibleChanged: if (visible) requestPaint()
                objectName: "marginSketch"
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(230, Math.max(60, marginPanel.height * 0.30))
                onPaint: {
                    var ctx = getContext("2d")
                    ctx.clearRect(0, 0, width, height)
                    ctx.fillStyle = root.tc.dark ? Qt.lighter(root.tc.paper, 1.14) : "#99FFFFFF"
                    ctx.fillRect(0, 0, width, height)
                    ctx.fillStyle = root.alpha(root.tc.muted, .33)
                    for (var y = 10; y < height; y += 16)
                        for (var x = 10; x < width; x += 16) ctx.fillRect(x, y, 1.5, 1.5)
                    ctx.lineCap = "round"
                    ctx.lineJoin = "round"
                    for (var i = 0; i < root.marginStrokes.length; ++i) {
                        var st = root.marginStrokes[i]
                        var pts = st.points || []
                        if (pts.length === 0) continue
                        ctx.strokeStyle = root.tc.accent
                        ctx.lineWidth = st.width || 2
                        ctx.beginPath()
                        ctx.moveTo(pts[0][0] * width, pts[0][1] * height)
                        if (pts.length === 1)
                            ctx.lineTo(pts[0][0] * width + 0.1, pts[0][1] * height)
                        for (var j = 1; j < pts.length; ++j)
                            ctx.lineTo(pts[j][0] * width, pts[j][1] * height)
                        ctx.stroke()
                    }
                }
                onWidthChanged: requestPaint()
                onHeightChanged: requestPaint()
                Connections {
                    target: reader
                    function onThemeChanged() { marginCanvas.requestPaint() }
                }
                MouseArea {
                    id: marginDrawMouse
                    anchors.fill: parent
                    cursorShape: Qt.CrossCursor
                    property real lastX: 0
                    property real lastY: 0
                    property bool changed: false

                    function distanceSquared(px, py, ax, ay, bx, by) {
                        var dx = bx - ax, dy = by - ay
                        var len = dx * dx + dy * dy
                        var t = len > 0 ? Math.max(0, Math.min(1, ((px - ax) * dx + (py - ay) * dy) / len)) : 0
                        var ux = px - ax - t * dx, uy = py - ay - t * dy
                        return ux * ux + uy * uy
                    }
                    // Measure in pixels so that the eraser remains round as the
                    // notebook resizes. Include the path between pointer events.
                    function touches(pts, x, y) {
                        if (!pts.length) return false
                        var ax = pts[0][0] * width, ay = pts[0][1] * height
                        for (var j = 0; j < pts.length; ++j) {
                            var bx = pts[j][0] * width, by = pts[j][1] * height
                            if (distanceSquared(bx, by, lastX, lastY, x, y) <= 64 ||
                                distanceSquared(x, y, ax, ay, bx, by) <= 64 ||
                                distanceSquared(lastX, lastY, ax, ay, bx, by) <= 64)
                                return true
                            var det = (bx - ax) * (y - lastY) - (by - ay) * (x - lastX)
                            if (Math.abs(det) > 0.0001) {
                                var s = ((lastX - ax) * (y - lastY) - (lastY - ay) * (x - lastX)) / det
                                var t = ((lastX - ax) * (by - ay) - (lastY - ay) * (bx - ax)) / det
                                if (s >= 0 && s <= 1 && t >= 0 && t <= 1) return true
                            }
                            ax = bx
                            ay = by
                        }
                        return false
                    }
                    function drawTo(x, y) {
                        x = Math.max(0, Math.min(width, x))
                        y = Math.max(0, Math.min(height, y))
                        var strokes
                        if (root.marginTool === "eraser") {
                            strokes = []
                            for (var i = 0; i < root.marginStrokes.length; ++i) {
                                var stroke = root.marginStrokes[i]
                                if (!touches(stroke.points || [], x, y)) strokes.push(stroke)
                            }
                            lastX = x
                            lastY = y
                            if (strokes.length === root.marginStrokes.length) return
                        } else {
                            if (changed && Math.abs(lastX - x) + Math.abs(lastY - y) < 0.7) return
                            strokes = root.marginStrokes.slice()
                            var points = changed ? strokes.pop().points.slice() : []
                            points.push([x / width, y / height])
                            strokes.push({ "points": points, "width": 2 })
                            lastX = x
                            lastY = y
                        }
                        if (!changed) root.rememberSketch()
                        changed = true
                        root.marginStrokes = strokes
                        root.marginDirty = true
                        marginSaveTimer.stop()
                        marginCanvas.requestPaint()
                    }
                    onPressed: (mouse) => {
                        root.forceActiveFocus()
                        changed = false
                        lastX = mouse.x
                        lastY = mouse.y
                        drawTo(mouse.x, mouse.y)
                    }
                    onPositionChanged: (mouse) => {
                        if (pressed) drawTo(mouse.x, mouse.y)
                    }
                    onReleased: (mouse) => {
                        drawTo(mouse.x, mouse.y)
                        if (changed) root.flushMargin()
                    }
                    onCanceled: if (changed) root.flushMargin()
                }
            }
        }
    }

    Timer {
        id: marginSaveTimer
        interval: 650
        repeat: false
        onTriggered: root.flushMargin()
    }

    Component.onCompleted: root.loadMargin()

    readonly property var shortcutKeys: {
        var keys = {}
        for (var item of reader.shortcutList)
            keys[item.action] = item.sequence
        return keys
    }

    function keySeq(action, def) {
        if (root.rtlPages && shortcutKeys.nextPage === "Right" && shortcutKeys.prevPage === "Left") {
            if (action === "prevPage") return "Right"
            if (action === "nextPage") return "Left"
        }
        return shortcutKeys[action] || def
    }

    function keyHint(label, action) {
        var key = keySeq(action, "").replace(/Left$/, "←").replace(/Right$/, "→")
        return key ? label + " (" + key + ")" : label
    }

    function scrollReading(distance) {
        if (reader.stripMode) { reader.scrollBy(distance); return }
        if (reader.canPan) {
            if (reader.panMaxY > 0.5) reader.panBy(0, -distance)
            else reader.panBy(-distance, 0)
        } else {
            reader.scrollBy(distance)
        }
    }

    function advanceScreen(direction) {
        if (!reader.continuous) {
            if (direction > 0) reader.nextPage()
            else reader.prevPage()
            return
        }
        // Keep a small overlap so the last line of the former view is easy to find.
        var amount = Math.max(100, stage.height - Math.min(72, stage.height * 0.12))
        if (reader.canPan && !reader.stripMode) {
            var limit = reader.panMaxY > 0.5 ? reader.panMaxY : reader.panMaxX
            var pan = reader.panMaxY > 0.5 ? reader.panY : reader.panX
            if (direction * pan <= -limit + 0.5) {
                var oldPage = reader.currentPage
                if (direction > 0) reader.nextPage()
                else reader.prevPage()
                if (reader.currentPage !== oldPage && reader.canPan)
                    reader.setPan(direction * reader.panMaxX, direction * reader.panMaxY)
                return
            }
        }
        scrollReading(direction * amount)
    }

    // Leave text editing and modal dialogs in control of their own keys.
    Shortcut { sequence: "F6"; enabled: root.canUseShortcuts && !reader.recipientPdf; onActivated: accessibleReader.open() }
    Shortcut { sequence: "Ctrl+Shift+P"; enabled: root.canUseShortcuts; onActivated: extensionCenter.open() }
    Shortcut {
        sequence: "Ctrl+A"
        enabled: root.canUseShortcuts && !root.pictureBook
        onActivated: {
            root.chooseTool("select")
            if (!reader.selectPageRange(0, 0, -1)) root.toast(qsTranslate("MoRead", "本页没有可选文字"), "info")
        }
    }
    Shortcut { sequence: "Ctrl+S"; enabled: root.canUseShortcuts && reader.isPdf && !reader.recipientPdf; onActivated: pdfTools.requestWrite() }
    Shortcut { sequence: "Ctrl+Shift+S"; enabled: root.canUseShortcuts && reader.isPdf && !reader.recipientPdf; onActivated: pdfTools.saveCopy() }
    Shortcut { sequence: root.keySeq("nextPage", "Right"); enabled: root.canUseShortcuts; onActivated: reader.nextPage() }
    Shortcut { sequence: root.keySeq("prevPage", "Left"); enabled: root.canUseShortcuts; onActivated: reader.prevPage() }
    Shortcut { sequence: root.keySeq("pen", "P"); enabled: root.canUseShortcuts; onActivated: reader.setPenMode(!reader.penMode) }
    Shortcut { sequence: root.keySeq("selectTool", "V"); enabled: root.canUseShortcuts && root.canSelectText; onActivated: root.chooseTool("select") }
    Shortcut { sequence: root.keySeq("handTool", "H"); enabled: root.canUseShortcuts; onActivated: root.chooseTool("hand") }
    Shortcut { sequence: root.keySeq("areaTool", "A"); enabled: root.canUseShortcuts && reader.fixedLayout; onActivated: root.chooseTool("area") }
    Shortcut { sequence: root.keySeq("continuous", "C"); enabled: root.canUseShortcuts; onActivated: reader.setContinuous(!reader.continuous) }
    Shortcut { sequence: root.keySeq("fitWidth", "W"); enabled: root.canUseShortcuts && reader.fixedLayout; onActivated: reader.setFitWidth(!reader.fitWidth) }
    Shortcut { sequence: root.keySeq("rotate", "R"); enabled: root.canUseShortcuts && reader.fixedLayout; onActivated: reader.rotateClockwise() }
    Shortcut { sequence: root.keySeq("lookup", "D"); enabled: root.canUseShortcuts; onActivated: root.openLookup() }
    Shortcut { sequence: "Space"; enabled: root.canUseShortcuts; onActivated: root.advanceScreen(1) }
    Shortcut { sequence: "PgDown"; enabled: root.canUseShortcuts; onActivated: root.advanceScreen(1) }
    Shortcut { sequence: "PgUp"; enabled: root.canUseShortcuts; onActivated: root.advanceScreen(-1) }
    Shortcut { sequence: "Up"; enabled: root.canUseShortcuts; onActivated: root.scrollReading(-70) }
    Shortcut { sequence: "Down"; enabled: root.canUseShortcuts; onActivated: root.scrollReading(70) }
    Shortcut { sequence: "Home"; enabled: root.canUseShortcuts; onActivated: reader.jumpToPage(0) }
    Shortcut { sequence: "End"; enabled: root.canUseShortcuts; onActivated: reader.jumpToPage(reader.totalPages - 1) }
    Shortcut { sequence: root.keySeq("bookmark", "Ctrl+B"); enabled: root.canUseShortcuts; onActivated: reader.toggleBookmark() }
    Shortcut { sequence: root.keySeq("search", "Ctrl+F"); enabled: root.canUseShortcuts && !reader.recipientPdf; onActivated: root.openSearchPanel() }
    Shortcut { sequence: root.keySeq("nextMatch", "F3"); enabled: root.canUseShortcuts; onActivated: reader.searchCount ? reader.nextSearchResult() : root.openSearchPanel() }
    Shortcut { sequence: root.keySeq("prevMatch", "Shift+F3"); enabled: root.canUseShortcuts; onActivated: reader.searchCount ? reader.prevSearchResult() : root.openSearchPanel() }
    Shortcut { sequence: root.keySeq("zoomIn", "Ctrl+="); enabled: root.canUseShortcuts; onActivated: reader.zoomIn() }
    Shortcut { sequence: "Ctrl+Shift+="; enabled: root.canUseShortcuts; onActivated: reader.zoomIn() }
    Shortcut { sequence: root.keySeq("zoomOut", "Ctrl+-"); enabled: root.canUseShortcuts; onActivated: reader.zoomOut() }
    Shortcut { sequence: root.keySeq("resetZoom", "Ctrl+0"); enabled: root.canUseShortcuts; onActivated: reader.resetZoom() }
    Shortcut { sequence: root.keySeq("back", "Alt+Left"); enabled: root.canUseShortcuts; onActivated: reader.goBack() }
    Shortcut { sequence: root.keySeq("forward", "Alt+Right"); enabled: root.canUseShortcuts; onActivated: reader.goForward() }
    Shortcut {
        sequence: "Ctrl+G"
        enabled: root.canUseShortcuts
        onActivated: { pageInput.forceActiveFocus(); pageInput.selectAll() }
    }
    Shortcut {
        sequence: "Ctrl+C"
        enabled: root.canUseShortcuts && reader.hasSelection
        onActivated: if (reader.copySelection()) root.toast(qsTranslate("MoRead", "已复制到剪贴板"), "copy")
    }
    Shortcut {
        sequence: "Escape"
        enabled: root.currentPane && root.visible && !accessibleReader.visible && !extensionCenter.opened && !pdfTools.opened && !extraTools.visible && !notePopup.visible && !marginConflict.visible && !library.busy && !pageInput.activeFocus
        onActivated: {
            if (passwordPopup.opened)
                passwordPopup.close()
            else if (clearInkPopup.opened)
                clearInkPopup.close()
            else if (footnotePopup.visible)
                footnotePopup.close()
            else if (root.marginOpen) {
                root.marginOpen = false
                reader.closeLookup()
            }
            else if (root.thumbOpen)
                root.thumbOpen = false
            else if (reader.penMode)
                reader.setPenMode(false)
            else if (reader.hasSelection)
                reader.clearSelection()
            else if (root.activePanel.length > 0)
                root.closePanel()
            else if (reader.focusMode)
                reader.setFocusMode(false)
            else
                root.backRequested()
        }
    }
}
