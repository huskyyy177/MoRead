import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id: panel
    required property var engine
    readonly property var tc: engine.themeColors
    readonly property bool localModel: engine.localTranslationAvailable()
    readonly property bool editing: query.activeFocus || answer.activeFocus
    readonly property bool hasInput: query.text.trim().length > 0
    readonly property bool matched: engine.lookupVisible && engine.lookupQuery === query.text.trim().replace(/\s+/g, " ")
    readonly property bool done: matched && engine.lookupSuccess
    readonly property string service: ({"auto":qsTranslate("MoRead", "Google，失败后转 MyMemory"), "google":qsTranslate("MoRead", "Google 翻译"), "memory":"MyMemory",
                                        "libre":qsTranslate("MoRead", "自建 LibreTranslate")})[library.preferences.translationService]
    readonly property color ink: tc.text
    readonly property color soft: tc.dark ? Qt.lighter(tc.muted, 1.17) : Qt.darker(tc.muted, 1.18)
    readonly property color surface: tc.dark ? Qt.lighter(tc.paper, 1.2) : Qt.rgba(1,1,1,0.64)
    signal insertRequested()
    signal settingsRequested()
    spacing: height < 390 ? 6 : 11
    function search() {
        Qt.inputMethod.commit()
        if (hasInput) engine.lookupOffline(query.text)
    }
    function translate() {
        Qt.inputMethod.commit()
        if (hasInput) engine.translateText(query.text, true)
    }
    function focusQuery() { query.forceActiveFocus(); query.selectAll() }
    Connections {
        target: panel.engine
        function onLookupChanged() {
            if (panel.engine.lookupVisible && query.text !== panel.engine.lookupQuery) {
                query.text = panel.engine.lookupQuery
                query.cursorPosition = 0
            }
        }
        function onBookChanged() { query.clear() }
    }
    component Caption: Text {
        Layout.fillWidth: true
        color: panel.soft
        font { family: Theme.uiFont; pixelSize: 12 }
        textFormat: Text.PlainText
        elide: Text.ElideRight
    }
    component ActionButton: AbstractButton {
        id: action
        property bool primary: false
        implicitHeight: 33
        implicitWidth: label.implicitWidth + 16
        hoverEnabled: true
        Accessible.name: text
        opacity: enabled ? 1 : 0.5
        contentItem: Text {
            id: label
            text: action.text
            font { family: Theme.uiFont; pixelSize: 13; weight: Font.Medium }
            verticalAlignment: Text.AlignVCenter
            horizontalAlignment: Text.AlignHCenter
            color: action.primary ? (panel.tc.dark ? "#171C20" : "white") : panel.ink
        }
        background: Rectangle {
            radius: 8
            color: action.primary ? panel.tc.accent : action.hovered ? panel.tc.paperEdge : "transparent"
            border.width: action.primary && !action.visualFocus ? 0 : 1
            border.color: action.visualFocus ? panel.tc.accent : panel.tc.paperEdge
        }
        HoverHandler { cursorShape: Qt.PointingHandCursor }
    }
    Rectangle {
        Layout.fillWidth: true
        Layout.preferredHeight: panel.height < 390 ? 56 : panel.height < 550 ? 78 : 96
        radius: 11
        color: panel.surface
        border.color: query.activeFocus ? panel.tc.accent : panel.tc.paperEdge
        ScrollView {
            anchors.fill: parent
            anchors.margins: 6
            anchors.rightMargin: 29
            clip: true
            TextArea {
                id: query
                objectName: "lookupInput"
                textFormat: TextEdit.PlainText
                placeholderText: qsTranslate("MoRead", "输入单词、短语或句子")
                Accessible.name: placeholderText
                color: panel.ink
                placeholderTextColor: panel.soft
                wrapMode: TextEdit.Wrap
                selectByMouse: true
                font { family: Theme.uiFont; pixelSize: library.preferences.marginFont; weight: Font.Medium }
                background: null
                Keys.onReturnPressed: event => {
                    if (inputMethodComposing) { event.accepted = false; return }
                    if (event.modifiers & Qt.ShiftModifier) { event.accepted = false; return }
                    if (!library.lite && (event.modifiers & Qt.ControlModifier)) panel.translate()
                    else panel.search()
                }
                Keys.onEscapePressed: panel.forceActiveFocus()
            }
        }
        IconButton {
            visible: panel.hasInput
            anchors { right: parent.right; top: parent.top; margins: 5 }
            buttonSize: 24; iconSize: 13; icon: "x"; tooltip: qsTranslate("MoRead", "清空输入")
            iconColor: panel.soft; hoverBg: panel.tc.paperEdge
            onClicked: { panel.engine.closeLookup(); query.clear(); query.forceActiveFocus() }
        }
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: 8
        ActionButton { objectName: "offlineOnly"; Layout.fillWidth: true; enabled: panel.hasInput; text: qsTranslate("MoRead", "离线查词"); onClicked: panel.search() }
        ActionButton {
            Layout.fillWidth: true
            objectName: "translateLocal"
            visible: panel.localModel
            enabled: panel.hasInput && !panel.engine.lookupLoading
            text: qsTranslate("MoRead", "本机翻译")
            onClicked: { Qt.inputMethod.commit(); panel.engine.translateLocal(query.text) }
        }
        ActionButton {
            Layout.fillWidth: true
            objectName: "translateNow"
            visible: !library.lite
            enabled: panel.hasInput
            primary: true
            text: panel.engine.lookupLoading ? qsTranslate("MoRead", "取消翻译") : panel.engine.allowNetwork ? qsTranslate("MoRead", "联网翻译") : qsTranslate("MoRead", "单次翻译")
            onClicked: { if (panel.engine.lookupLoading) panel.engine.closeLookup(); else panel.translate() }
        }
    }
    RowLayout {
        Layout.fillWidth: true
        visible: !library.lite
        spacing: 6
        Icon { size: 14; name: "languages"; color: panel.soft }
        Caption { text: qsTranslate("MoRead", "联网服务  ·  ") + panel.service }
        IconButton {
            buttonSize: 24; iconSize: 15; icon: "sliders_horizontal"
            iconColor: panel.soft; hoverBg: panel.tc.paperEdge
            tooltip: qsTranslate("MoRead", "翻译服务、方向与超时")
            onClicked: panel.settingsRequested()
        }
    }
    Rectangle { Layout.fillWidth: true; height: 1; color: panel.tc.paperEdge }
    RowLayout {
        visible: panel.matched
        Layout.fillWidth: true
        Caption {
            text: panel.engine.lookupStatus
            font.weight: Font.DemiBold
            color: panel.done || panel.engine.lookupLoading ? panel.tc.accent : (panel.tc.dark ? "#FFAC8D" : Theme.danger)
        }
        IconButton {
            visible: panel.done
            icon: "copy"; iconSize: 15; buttonSize: 26; tooltip: qsTranslate("MoRead", "复制结果")
            iconColor: panel.soft; hoverBg: panel.tc.paperEdge
            onClicked: { answer.selectAll(); answer.copy(); answer.deselect(); copyHint.restart() }
        }
        Caption { Layout.fillWidth: false; visible: copyHint.running; text: qsTranslate("MoRead", "已复制") }
        Timer { id: copyHint; interval: 1200 }
    }
    ScrollView {
        id: scroll
        Layout.preferredHeight: 0
        Layout.minimumHeight: 35
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        TextArea {
            id: answer
            objectName: "lookupResultText"
            readOnly: true
            selectByMouse: true
            textFormat: TextEdit.PlainText
            wrapMode: TextEdit.Wrap
            text: panel.matched ? panel.engine.lookupResult : library.lite ? qsTranslate("MoRead", "输入词语后按回车，查询本机词典。") : qsTranslate("MoRead", "回车查本地词典，Ctrl+回车翻译。\n\n仅联网翻译会发送输入内容。本机翻译支持中文和英语。")
            color: panel.matched ? panel.ink : panel.soft
            font { family: Theme.uiFont; pixelSize: panel.matched ? library.preferences.marginFont : 13 }
            background: null
            padding: 3
            rightPadding: 10
            onTextChanged: cursorPosition = 0
        }
    }
    ActionButton {
        objectName: "insertLookup"
        Layout.fillWidth: true
        visible: panel.done
        text: qsTranslate("MoRead", "记入本书边注")
        onClicked: panel.insertRequested()
    }
}
