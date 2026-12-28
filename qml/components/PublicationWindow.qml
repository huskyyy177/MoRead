import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Window {
    id: window
    required property var engine
    property bool embedded: false
    property bool savedSelection: false
    property bool mappedPosition: false
    property string owningBook: ""
    property bool finishing: false
    signal returned()
    function exitLayout() {
        if (!embedded) { close(); return }
        if (finishing) return
        finishing = true
        syncIdle.stop()
        if (!savedSelection && engine.bookId === owningBook && layoutEngine.active)
            layoutEngine.syncExact()
        layoutEngine.close()
        returned()
    }
    readonly property var layoutEngine: engine.publication
    readonly property bool narrow: width < 735
    property string mode: "read"
    property bool firstMatch: false
    readonly property bool picked: layoutEngine.selectionText.length > 0
    property string draftId: ""
    property string draftQuote: ""
    property string ink: "yellow"
    readonly property var marks: engine.annotations || []
    function openFind() {
        mode = "search"
        query.text = engine.searchQuery
        query.forceActiveFocus()
        query.selectAll()
    }
    function search() {
        if (engine.searchQuery === query.text.trim() && engine.searchCount) { moveHit(1); return }
        firstMatch = query.text.trim().length > 0
        layoutEngine.find(query.text)
    }
    function moveHit(step) {
        const count = engine.searchCount
        if (!count) return
        const at = engine.currentSearchIndex
        if (step > 0 && at === count-1 && engine.moreSearchResults) { engine.loadMoreSearchResults(); return }
        layoutEngine.showResult(at < 0 ? (step > 0 ? 0 : count-1) : (at + step + count) % count)
    }
    function editNote(item) {
        draftId = item ? item.id : ""
        draftQuote = item ? item.text : layoutEngine.selectionText
        note.text = item ? item.note : ""
        noteEditor.open()
        note.forceActiveFocus()
    }
    function dismiss() {
        if (noteEditor.visible) noteEditor.close()
        else if (mode !== "read") mode = "read"
        else exitLayout()
    }
    objectName: "publicationWindow"
    width: embedded ? 0 : Math.max(minimumWidth,Math.min(1120,Screen.desktopAvailableWidth-90))
    height: embedded ? 0 : Math.max(minimumHeight,Math.min(840,Screen.desktopAvailableHeight-96))
    minimumWidth: embedded ? 0 : 520
    minimumHeight: embedded ? 0 : 360
    title: engine.title + " · " + qsTranslate("MoRead","EPUB 原书排版 · CSS")
    color: Theme.surface
    onClosing: if (embedded) exitLayout()
    onVisibleChanged: {
        if (finishing) return
        if (visible) {
            owningBook = engine.bookId
            layoutEngine.open(window,header.height)
        } else {
            if (embedded && !savedSelection && engine.bookId === owningBook && layoutEngine.active)
                layoutEngine.syncExact()
            layoutEngine.close()
        }
    }
    onWidthChanged: adjust.restart()
    onHeightChanged: adjust.restart()
    onScreenChanged: adjust.restart()
    Timer { id: adjust; interval: 90; onTriggered: if (window.visible) window.layoutEngine.resize(header.height) }
    Timer { id: syncFeedback; interval: 1800 }
    Timer {
        id: syncIdle
        interval: 650
        onTriggered: {
            if (window.visible && window.embedded && window.engine.bookId === window.owningBook &&
                    window.layoutEngine.active && !window.picked)
                window.mappedPosition = window.layoutEngine.syncExact()
        }
    }
    Connections {
        target: window.engine
        function onBookChanged() { window.exitLayout() }
        function onSearchChanged() {
            if (window.firstMatch && window.engine.searchCount > 0) {
                window.firstMatch = false
                const i = window.engine.searchResults.findIndex(m => m.chapter === window.layoutEngine.chapter)
                Qt.callLater(() => { if (window.visible) window.layoutEngine.showResult(Math.max(0,i)) })
            }
        }
    }
    Connections {
        target: window.layoutEngine
        function onSynced() { syncFeedback.restart() }
        function onAnchorChanged() {
            if (window.embedded) {
                window.mappedPosition = false
                syncIdle.restart()
            }
        }
        function onLoaded() { if (window.embedded) syncIdle.restart() }
        function onFindRequested() { window.requestActivate(); window.openFind() }
    }
    component Small: PillButton {
        primary: false
        compact: true
        outline: true
        Layout.preferredHeight: 32
    }
    Rectangle {
        id: header
        width: parent.width
        height: 134
        color: Theme.surface
        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 10
            spacing: 6
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Small {
                    objectName: "cssReturn"
                    visible: window.embedded
                    primary: true
                    text: qsTranslate("MoRead","常规排版")
                    onClicked: window.exitLayout()
                }
                Small {
                    text: qsTranslate("MoRead","返回")
                    visible: !window.embedded || window.layoutEngine.canBack
                    enabled: window.layoutEngine.canBack
                    onClicked: window.layoutEngine.back()
                }
                ComboBox {
                    id: chapters
                    objectName: "cssChapter"
                    Layout.fillWidth: true
                    Layout.minimumWidth: 75
                    Layout.preferredHeight: 34
                    popup.popupType: Popup.Window
                    Accessible.name: qsTranslate("MoRead","章节")
                    model: window.layoutEngine.chapters
                    currentIndex: window.layoutEngine.chapter
                    displayText: window.layoutEngine.inSpine ? currentText : qsTranslate("MoRead","书内链接")
                    onActivated: i => window.layoutEngine.jump(i)
                }
                Label {
                    visible: window.layoutEngine.active && !window.narrow
                    text: window.layoutEngine.fixed ? qsTranslate("MoRead","固定版式")
                          : window.layoutEngine.vertical ? qsTranslate("MoRead","竖排") : qsTranslate("MoRead","横排")
                    color: Theme.inkSoft
                    font.pixelSize: 13
                }
                Small {
                    objectName: "cssStyle"
                    visible: !window.layoutEngine.fixed && !(window.embedded && window.narrow)
                    enabled: window.layoutEngine.active
                    text: window.layoutEngine.readerStyle ? qsTranslate("MoRead","恢复原书样式")
                                                         : qsTranslate("MoRead","应用阅读设置")
                    onClicked: window.layoutEngine.readerStyle = !window.layoutEngine.readerStyle
                }
                Small {
                    objectName: "cssSync"
                    enabled: window.layoutEngine.active && window.layoutEngine.inSpine
                    text: syncFeedback.running ? qsTranslate("MoRead","已同步") :
                          window.embedded && window.mappedPosition ? qsTranslate("MoRead","位置已关联") :
                          qsTranslate("MoRead","同步进度")
                    onClicked: window.layoutEngine.sync()
                }
            }
            RowLayout {
                enabled: window.layoutEngine.active
                Layout.fillWidth: true
                spacing: window.narrow ? 3 : 7
                Small {
                    text: "‹"
                    Accessible.name: qsTranslate("MoRead","上一页")
                    enabled: window.layoutEngine.leaf > 1 || window.layoutEngine.chapter > 0 || !window.layoutEngine.inSpine
                    onClicked: window.layoutEngine.step(-1)
                }
                SpinBox {
                    id: page
                    objectName: "cssPage"
                    Layout.preferredWidth: window.narrow ? 96 : 116
                    Layout.preferredHeight: 32
                    Accessible.name: qsTranslate("MoRead","章内页码")
                    from: 1
                    to: window.layoutEngine.leaves
                    value: window.layoutEngine.leaf
                    editable: true
                    onValueModified: window.layoutEngine.seek(value)
                }
                Label { text: "/ " + window.layoutEngine.leaves; color: Theme.ink }
                Small {
                    text: "›"
                    Accessible.name: qsTranslate("MoRead","下一页")
                    enabled: window.layoutEngine.leaf < window.layoutEngine.leaves ||
                             window.layoutEngine.chapter + 1 < window.layoutEngine.chapters.length || !window.layoutEngine.inSpine
                    onClicked: window.layoutEngine.step(1)
                }
                Item { Layout.fillWidth: true }
                Small {
                    visible: !window.layoutEngine.fixed
                    text: window.layoutEngine.paged ? qsTranslate("MoRead","滚动") : qsTranslate("MoRead","分页")
                    onClicked: window.layoutEngine.configure(!window.layoutEngine.paged,window.layoutEngine.zoom)
                }
                Small {
                    text: "−"
                    Accessible.name: qsTranslate("MoRead","缩小")
                    enabled: window.layoutEngine.zoom > .501
                    onClicked: window.layoutEngine.configure(window.layoutEngine.paged,window.layoutEngine.zoom-.1)
                }
                Small {
                    text: Math.round(window.layoutEngine.zoom*100)+"%"
                    Accessible.name: qsTranslate("MoRead","重置缩放")
                    onClicked: window.layoutEngine.configure(window.layoutEngine.paged,1)
                }
                Small {
                    text: "+"
                    Accessible.name: qsTranslate("MoRead","放大")
                    enabled: window.layoutEngine.zoom < 2.999
                    onClicked: window.layoutEngine.configure(window.layoutEngine.paged,window.layoutEngine.zoom+.1)
                }
            }
            RowLayout {
                visible: window.mode === "read"
                Layout.fillWidth: true
                spacing: window.narrow ? 4 : 7
                Small {
                    objectName: "cssFind"
                    text: qsTranslate("MoRead","搜索")
                    enabled: window.layoutEngine.active
                    onClicked: window.openFind()
                }
                Small {
                    objectName: "cssMarks"
                    text: qsTranslate("MoRead","标注") + " " + window.marks.length
                    onClicked: window.mode = "marks"
                }
                Small {
                    objectName: "cssFollow"
                    visible: !window.embedded
                    text: qsTranslate("MoRead","跟随主窗口")
                    enabled: window.layoutEngine.active
                    onClicked: window.layoutEngine.followReader()
                }
                Label {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    text: window.layoutEngine.feedback || (window.picked ? window.layoutEngine.selectionText :
                          window.layoutEngine.linked ? qsTranslate("MoRead","在正文中拖选文字即可标注") : "")
                    elide: Text.ElideRight
                    textFormat: Text.PlainText
                    color: Theme.inkSoft
                    font.pixelSize: 13
                    ToolTip.text: text
                    ToolTip.visible: hover.hovered && truncated
                    HoverHandler { id: hover }
                }
                Small {
                    objectName: "cssChoose"
                    visible: window.picked
                    text: qsTranslate("MoRead","选区工具")
                    primary: true
                    onClicked: window.mode = "select"
                }
            }
            RowLayout {
                visible: window.mode === "select"
                Layout.fillWidth: true
                spacing: 5
                Repeater {
                    model: ["yellow","green","blue","pink"]
                    RoundButton {
                        id: dot
                        required property string modelData
                        required property int index
                        Layout.preferredHeight: 24
                        Layout.preferredWidth: 24
                        Accessible.name: [qsTranslate("MoRead","黄色"),qsTranslate("MoRead","绿色"),
                                          qsTranslate("MoRead","蓝色"),qsTranslate("MoRead","粉色")][index]
                        background: Rectangle {
                            color: ["#fce38b","#a7e7be","#abdcff","#ffbdd0"][dot.index]
                            border.width: window.ink === dot.modelData ? 2 : 0
                            border.color: Theme.accent
                            radius: 12
                        }
                        onClicked: window.ink = modelData
                    }
                }
                Small {
                    objectName: "cssHighlight"
                    text: qsTranslate("MoRead","高亮")
                    enabled: window.picked
                    onClicked: if (window.layoutEngine.annotate("highlight",window.ink)) window.mode = "read"
                }
                Small {
                    objectName: "cssUnderline"
                    text: qsTranslate("MoRead","下划线")
                    enabled: window.picked
                    onClicked: if (window.layoutEngine.annotate("underline",window.ink)) window.mode = "read"
                }
                Small {
                    objectName: "cssAddNote"
                    text: qsTranslate("MoRead","笔记")
                    enabled: window.picked
                    onClicked: window.editNote(null)
                }
                Item { Layout.fillWidth: true }
                Small {
                    objectName: "cssUse"
                    enabled: window.picked
                    visible: !window.narrow || window.embedded
                    text: qsTranslate("MoRead","传回选区")
                    onClicked: {
                        if (!window.layoutEngine.useSelection()) return
                        window.mode = "read"
                        if (window.embedded) {
                            window.savedSelection = true
                            window.exitLayout()
                        }
                    }
                }
                Small { text: "×"; Accessible.name: qsTranslate("MoRead","关闭"); onClicked: window.mode="read" }
            }
            RowLayout {
                visible: window.mode === "search"
                Layout.fillWidth: true
                spacing: 5
                TextField {
                    id: query
                    objectName: "cssQuery"
                    Layout.fillWidth: true
                    Layout.minimumWidth: 68
                    Layout.preferredWidth: 170
                    Layout.preferredHeight: 32
                    placeholderText: qsTranslate("MoRead","搜索全书")
                    maximumLength: 512
                    selectByMouse: true
                    onAccepted: window.search()
                }
                Small { objectName: "cssRunSearch"; text: qsTranslate("MoRead","搜索"); onClicked: window.search() }
                Label {
                    text: window.engine.searching ? qsTranslate("MoRead","搜索中…") :
                        (window.engine.currentSearchIndex+1) + " / " + window.engine.searchCount + (window.engine.moreSearchResults ? "+" : "")
                    color: Theme.inkSoft
                    font.pixelSize: 13
                }
                ComboBox {
                    id: results
                    objectName: "cssResults"
                    Layout.preferredHeight: 32
                    Layout.fillWidth: true
                    Layout.minimumWidth: 60
                    Layout.preferredWidth: 270
                    visible: !window.narrow && window.engine.searchCount>0
                    model: window.engine.searchResults
                    textRole: "snippet"
                    popup.popupType: Popup.Window
                    currentIndex: window.engine.currentSearchIndex
                    onActivated: i => window.layoutEngine.showResult(i)
                    Accessible.name: qsTranslate("MoRead","搜索结果")
                }
                Small { text: "‹"; enabled: window.engine.searchCount>0; Accessible.name: qsTranslate("MoRead","上一项"); onClicked: window.moveHit(-1) }
                Small { text: "›"; enabled: window.engine.searchCount>0; Accessible.name: qsTranslate("MoRead","下一项"); onClicked: window.moveHit(1) }
                Small {
                    text: "×"
                    Accessible.name: qsTranslate("MoRead","关闭搜索")
                    onClicked: { window.firstMatch=false; window.engine.clearSearch(); window.mode="read" }
                }
            }
            RowLayout {
                visible: window.mode === "marks"
                Layout.fillWidth: true
                spacing: 5
                ComboBox {
                    id: markList
                    objectName: "cssMarkList"
                    Layout.fillWidth: true
                    Layout.minimumWidth: 60
                    Layout.preferredHeight: 32
                    popup.popupType: Popup.Window
                    model: window.marks.map(d => d.typeLabel + " · " + (d.note || d.text || "").slice(0,128))
                    displayText: count ? currentText : qsTranslate("MoRead","本书暂无标注")
                    onActivated: i => window.layoutEngine.showAnnotation(window.marks[i].id)
                    Accessible.name: qsTranslate("MoRead","标注与笔记")
                }
                Small {
                    text: qsTranslate("MoRead","定位")
                    enabled: !!window.marks[markList.currentIndex]
                    onClicked: window.layoutEngine.showAnnotation(window.marks[markList.currentIndex].id)
                }
                Small {
                    text: qsTranslate("MoRead","编辑笔记")
                    enabled: !!window.marks[markList.currentIndex] && window.marks[markList.currentIndex].type !== "ink"
                    onClicked: window.editNote(window.marks[markList.currentIndex])
                }
                Small { text: "×"; Accessible.name: qsTranslate("MoRead","关闭"); onClicked: window.mode="read" }
            }
        }
        Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.line }
    }
    Column {
        visible: !window.layoutEngine.active
        anchors.centerIn: parent
        width: parent.width - 80
        spacing: 16
        Label {
            width: parent.width
            text: window.layoutEngine.message || qsTranslate("MoRead","正在加载原书样式…")
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
            color: Theme.inkSoft
        }
        Small {
            visible: !!window.layoutEngine.message
            anchors.horizontalCenter: parent.horizontalCenter
            text: qsTranslate("MoRead","返回常规阅读")
            onClicked: window.exitLayout()
        }
    }
    Popup {
        id: noteEditor
        objectName: "cssNoteEditor"
        popupType: Popup.Window
        anchors.centerIn: Overlay.overlay
        width: Math.min(480,window.width-30)
        height: Math.min(342,window.height-24)
        modal: true
        focus: true
        padding: 18
        closePolicy: Popup.CloseOnEscape
        background: Rectangle { color: Theme.surface; border.color: Theme.line; radius: 14 }
        contentItem: ColumnLayout {
            spacing: 10
            Label {
                Layout.fillWidth: true
                text: window.draftQuote
                textFormat: Text.PlainText
                color: Theme.inkSoft
                wrapMode: Text.Wrap
                maximumLineCount: 3
                elide: Text.ElideRight
            }
            ScrollView {
                Layout.fillHeight: true
                Layout.fillWidth: true
                TextArea {
                    id: note
                    objectName: "cssNote"
                    placeholderText: qsTranslate("MoRead","写下笔记")
                    textFormat: TextEdit.PlainText
                    wrapMode: TextEdit.Wrap
                    selectByMouse: true
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Label { Layout.fillWidth: true; text: note.length+" / 16000"; color: Theme.inkSoft }
                Small { text: qsTranslate("MoRead","取消"); onClicked: noteEditor.close() }
                Small {
                    objectName: "cssSaveNote"
                    text: qsTranslate("MoRead","保存")
                    primary: true
                    enabled: note.length<=16000 && (window.draftId.length>0 ||
                             (window.picked && window.draftQuote===window.layoutEngine.selectionText && note.text.trim().length>0))
                    onClicked: {
                        const ok = window.draftId ? window.engine.updateAnnotationNote(window.draftId,note.text)
                            : window.layoutEngine.annotate("note",window.ink,note.text)
                        if (ok) { noteEditor.close(); window.mode="read" }
                    }
                }
            }
        }
        onClosed: { note.clear(); window.draftId=""; window.draftQuote="" }
    }
    Shortcut { sequence: "Ctrl+F"; enabled: !noteEditor.visible; onActivated: window.openFind() }
    Shortcut { sequence: "PgDown"; enabled: !noteEditor.visible; onActivated: window.layoutEngine.step(1) }
    Shortcut { sequence: "PgUp"; enabled: !noteEditor.visible; onActivated: window.layoutEngine.step(-1) }
    Shortcut { sequence: "Esc"; onActivated: window.dismiss() }
}
