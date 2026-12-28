import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtCore

Popup {
    id: root
    required property var engine
    objectName: "accessibleReader"
    anchors.centerIn: Overlay.overlay
    width: Math.min(960, Overlay.overlay.width - 30)
    height: Math.min(860, Overlay.overlay.height - 30)
    padding: 18
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    property int side: 0
    property string problem: ""
    readonly property int page: engine.currentPage + side
    readonly property color ink: preferences.dark ? "#ffffff" : "#101010"
    readonly property color paper: preferences.dark ? "#000000" : "#ffffff"
    readonly property color accent: preferences.dark ? "#fcde45" : "#003f7c"
    readonly property bool empty: !body.text.length
    readonly property bool canCopy: !engine.isPdf || !!engine.pdfInfo.canCopy
    readonly property string restriction: qsTranslate("MoRead", "此 PDF 未开放复制。可用 Alt 和左右键翻页。")
    onCanCopyChanged: if (!canCopy && visible) body.deselect()
    signal selected()
    Settings {
        id: preferences
        category: "accessible"
        property int size: 25
        property bool dark: true
    }

    function readPage() {
        if (!visible) return
        if (!engine.activeDual || page >= engine.totalPages) side = 0
        let text = engine.textForReading(side)
        if (text !== body.text) {
            problem = ""
            body.text = text
            body.cursorPosition = 0
            scroll.contentItem.contentY = 0
            if (library.preferences.readerAnnouncements) body.Accessible.announce(body.Accessible.name)
        }
        body.forceActiveFocus()
    }
    function turn(step) {
        if (page + step < 0 || page + step >= engine.totalPages) return
        if (engine.activeDual && side + step >= 0 && side + step <= 1) side += step
        else {
            if (step < 0) engine.prevPage()
            else engine.nextPage()
            side = step < 0 && engine.activeDual ? 1 : 0
        }
        readPage()
        body.cursorPosition = 0
        scroll.contentItem.contentY = 0
    }
    function carrySelection() {
        if (!canCopy) return
        if (!body.selectedText.length) {
            problem = qsTranslate("MoRead", "按住 Shift 并用方向键选字，或按 Ctrl+A 全选本页。")
            body.forceActiveFocus()
            return
        }
        if (!engine.selectPageRange(side, body.selectionStart, body.selectionEnd)) {
            problem = qsTranslate("MoRead", "选区没有可定位的文字。仍可按 Ctrl+C 复制。")
            return
        }
        close()
        selected()
    }
    function resizeText(delta) {
        preferences.size = Math.max(16, Math.min(64, preferences.size + delta))
        body.forceActiveFocus()
    }
    onOpened: { side = 0; readPage() }
    onClosed: { body.clear(); problem = "" }
    Connections {
        target: root.engine
        enabled: root.visible
        function onCurrentPageChanged() { root.readPage() }
        function onOcrChanged() { if (root.engine.ocrHere) root.readPage() }
        function onBookChanged() { root.close() }
    }
    Shortcut { sequence: "Ctrl+Return"; enabled: root.visible; onActivated: root.carrySelection() }
    Shortcut { sequence: "Ctrl+Enter"; enabled: root.visible; onActivated: root.carrySelection() }
    Shortcut { sequence: "Ctrl+="; enabled: root.visible; onActivated: root.resizeText(2) }
    Shortcut { sequence: "Ctrl+-"; enabled: root.visible; onActivated: root.resizeText(-2) }
    Shortcut { sequence: "Alt+Right"; enabled: root.visible; onActivated: root.turn(1) }
    Shortcut { sequence: "Alt+Left"; enabled: root.visible; onActivated: root.turn(-1) }
    Shortcut { sequence: "F6"; enabled: root.visible; onActivated: root.close() }

    background: Rectangle { radius: 12; color: root.paper; border.color: root.ink; border.width: 2 }
    Overlay.modal: Rectangle { color: "#b0202020" }
    component Caption: Text {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        color: root.ink
        elide: Text.ElideRight
        textFormat: Text.PlainText
        font { family: Theme.uiFont; pixelSize: 16 }
    }
    component Key: Button {
        implicitHeight: 40
        implicitWidth: label.implicitWidth + 26
        opacity: enabled ? 1 : 0.6
        Accessible.name: text
        contentItem: Text {
            id: label
            text: parent.text
            color: root.ink
            textFormat: Text.PlainText
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            font { family: Theme.uiFont; pixelSize: 16; weight: Font.DemiBold }
        }
        background: Rectangle {
            radius: 6
            color: parent.down ? (preferences.dark ? "#494949" : "#c5e1fc") : root.paper
            border.color: root.accent
            border.width: parent.activeFocus || parent.hovered ? 3 : 1
        }
    }

    contentItem: ColumnLayout {
        spacing: 10
        RowLayout {
            Caption {
                text: qsTranslate("MoRead", "文本阅读  ·  ") + root.engine.title
                font.pixelSize: 19
                font.weight: Font.Bold
            }
            Key { text: qsTranslate("MoRead", "缩小"); enabled: preferences.size > 16; onClicked: root.resizeText(-2) }
            Caption { Layout.fillWidth: false; text: preferences.size + " px" }
            Key { text: qsTranslate("MoRead", "放大"); enabled: preferences.size < 64; onClicked: root.resizeText(2) }
            Key {
                text: preferences.dark ? qsTranslate("MoRead", "白底黑字") : qsTranslate("MoRead", "黑底白字")
                onClicked: { preferences.dark = !preferences.dark; body.forceActiveFocus() }
            }
            Key { text: qsTranslate("MoRead", "关闭"); onClicked: root.close() }
        }
        ScrollView {
            id: scroll
            Layout.fillHeight: true
            Layout.fillWidth: true
            clip: true
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            TextArea {
                id: body
                objectName: "accessibleBody"
                width: scroll.availableWidth
                padding: 14
                cursorVisible: activeFocus
                readOnly: true
                selectByKeyboard: root.canCopy
                selectByMouse: root.canCopy
                activeFocusOnTab: true
                persistentSelection: true
                color: root.ink
                selectedTextColor: root.paper
                selectionColor: root.accent
                wrapMode: TextEdit.Wrap
                textFormat: TextEdit.PlainText
                font { family: Theme.uiFont; pixelSize: preferences.size }
                Accessible.name: root.engine.title + qsTranslate("MoRead", " 第 ") + (root.page + 1) + qsTranslate("MoRead", " 页正文")
                Accessible.description: root.canCopy ? qsTranslate("MoRead", "按住 Shift 并用方向键选字，按 Ctrl 加回车返回书页标注。") : root.restriction
                function restricted(event) {
                    return !root.canCopy && (event.matches(StandardKey.Copy) || event.matches(StandardKey.SelectAll)
                        || ((event.modifiers & Qt.ControlModifier) && [Qt.Key_C, Qt.Key_Insert, Qt.Key_A].indexOf(event.key) >= 0))
                }
                function managed(event) {
                    if (restricted(event)) return true
                    if (event.modifiers & Qt.ControlModifier)
                        return [Qt.Key_Return, Qt.Key_Enter, Qt.Key_Equal, Qt.Key_Plus, Qt.Key_Minus].indexOf(event.key) >= 0
                    if (event.modifiers & Qt.AltModifier) return event.key === Qt.Key_Left || event.key === Qt.Key_Right
                    return event.key === Qt.Key_F6
                }
                Keys.onShortcutOverride: (event) => { if (managed(event)) event.accepted = true }
                Keys.onPressed: (event) => {
                    if (!managed(event)) return
                    event.accepted = true
                    if (restricted(event)) return
                    if (event.key === Qt.Key_F6) root.close()
                    else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) root.carrySelection()
                    else if (event.key === Qt.Key_Left || event.key === Qt.Key_Right) root.turn(event.key === Qt.Key_Left ? -1 : 1)
                    else root.resizeText(event.key === Qt.Key_Minus ? -2 : 2)
                }
                placeholderText: qsTranslate("MoRead", "本页没有可读取的文字层。")
                placeholderTextColor: root.ink
                background: Rectangle { radius: 6; color: root.paper; border.width: body.activeFocus ? 2 : 1; border.color: root.accent }
            }
        }
        Caption {
            color: root.accent
            wrapMode: Text.Wrap
            text: root.canCopy ? (root.problem || qsTranslate("MoRead", "Shift + 方向键选字，Ctrl+C 复制，Ctrl+回车在原页标注，Alt + 左右键翻页。")) : root.restriction
        }
        RowLayout {
            Key { text: qsTranslate("MoRead", "上一页"); enabled: root.page > 0; onClicked: root.turn(-1) }
            Caption {
                Layout.fillWidth: false
                text: qsTranslate("MoRead", "第 %1 页，共 %2 页").arg(root.page + 1).arg((root.engine.paginating ? qsTranslate("MoRead", "约 ") : "") + root.engine.totalPages)
            }
            Key { text: qsTranslate("MoRead", "下一页"); enabled: root.page + 1 < root.engine.totalPages; onClicked: root.turn(1) }
            Item { Layout.fillWidth: true }
            Key { text: qsTranslate("MoRead", "全选"); enabled: root.canCopy && !root.empty; onClicked: { body.forceActiveFocus(); body.selectAll() } }
            Key { text: qsTranslate("MoRead", "复制"); enabled: root.canCopy && body.selectedText.length > 0; onClicked: body.copy() }
            Key {
                objectName: "carrySelection"
                text: qsTranslate("MoRead", "回到原页标注")
                enabled: root.canCopy && body.selectedText.length > 0
                onClicked: root.carrySelection()
            }
        }
    }
}
