import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Categories stay in a fixed order. Search spans every available command.
Popup {
    id: toolMenu
    required property var groups
    required property var tones
    property int category: 0
    readonly property string query: filter.text.trim().toLowerCase()
    readonly property var entries: {
        const result = []
        for (let i = 0; i < groups.length; ++i) {
            if (!query && i !== category) continue
            for (let a of groups[i].items) {
                if (a.visible === false) continue
                if (query && !(a.label + " " + (a.detail || "") + " " + (a.shortcut || "") + " " + groups[i].name).toLowerCase().includes(query)) continue
                result.push(a)
            }
        }
        return result
    }
    readonly property color tint: Qt.rgba(tones.accent.r,tones.accent.g,tones.accent.b,tones.dark ? 0.23 : 0.1)
    readonly property color hover: Qt.rgba(tones.text.r,tones.text.g,tones.text.b,0.055)
    parent: Overlay.overlay
    width: Math.min(548, (parent ? parent.width : 820) - 24)
    height: Math.min(478, (parent ? parent.height : 600) - 24)
    padding: 0
    modal: true
    dim: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    background: Rectangle {
        radius: 15
        color: toolMenu.tones.paper
        border.color: toolMenu.tones.paperEdge
        Rectangle { anchors.fill: parent; anchors.margins: -3; color: "transparent"; radius: 18; border.width: 3; border.color: "#0d000000" }
    }
    function showAt(button, initial = 0) {
        const point = button.mapToItem(parent, button.width, button.height)
        x = Math.max(12, Math.min(parent.width - width - 12, Math.round(point.x - width)))
        y = Math.max(12, Math.min(parent.height - height - 12, Math.round(point.y + 8)))
        category = initial
        filter.clear()
        open()
    }
    function run(a) {
        if (!a || a.enabled === false) return
        close()
        a.run()
    }
    onOpened: {
        filter.forceActiveFocus()
        results.currentIndex = 0
    }
    onEntriesChanged: if (visible) {
        results.currentIndex = entries.findIndex(a => a.enabled !== false)
        results.positionViewAtBeginning()
    }
    component LabelText: Text {
        font { family: Theme.uiFont; pixelSize: 13 }
        color: toolMenu.tones.text
        textFormat: Text.PlainText
        elide: Text.ElideRight
    }
    contentItem: ColumnLayout {
        spacing: 0
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 59
            Layout.leftMargin: 18; Layout.rightMargin: 12
            spacing: 10
            Icon { name: "search"; size: 18; color: toolMenu.tones.muted }
            TextField {
                id: filter
                objectName: "toolFilter"
                Layout.fillWidth: true
                placeholderText: qsTranslate("MoRead", "搜索工具或快捷键")
                font { family: Theme.uiFont; pixelSize: 14 }
                color: toolMenu.tones.text
                placeholderTextColor: toolMenu.tones.muted
                background: Item {}
                selectByMouse: true
                Keys.onDownPressed: results.incrementCurrentIndex()
                Keys.onUpPressed: results.decrementCurrentIndex()
                onAccepted: toolMenu.run(toolMenu.entries[results.currentIndex])
            }
            ReaderAction {
                tones: toolMenu.tones
                symbol: filter.text ? "x" : ""
                text: filter.text ? "" : "Esc"
                hint: filter.text ? qsTranslate("MoRead", "清空") : qsTranslate("MoRead", "关闭")
                onClicked: if (filter.text) { filter.clear(); filter.forceActiveFocus() } else toolMenu.close()
            }
        }
        Rectangle { Layout.fillWidth: true; height: 1; color: toolMenu.tones.paperEdge }
        RowLayout {
            Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 0; spacing: 0
            Column {
                Layout.alignment: Qt.AlignTop
                Layout.preferredWidth: Theme.english ? 158 : 138
                Layout.margins: 10
                spacing: 4
                Repeater {
                    model: toolMenu.groups
                    delegate: AbstractButton {
                        id: tab
                        required property var modelData
                        required property int index
                        readonly property bool selected: index === toolMenu.category && !toolMenu.query
                        width: parent.width; height: 40
                        hoverEnabled: true
                        objectName: "toolsCategory_" + index
                        text: modelData.name
                        Accessible.role: Accessible.PageTab
                        Accessible.selected: selected
                        background: Rectangle {
                            radius: 8
                            color: tab.selected ? toolMenu.tint : tab.hovered ? toolMenu.hover : "transparent"
                            border.color: tab.visualFocus ? toolMenu.tones.accent : "transparent"
                        }
                        contentItem: RowLayout {
                            spacing: 9
                            Icon { Layout.leftMargin: 7; name: tab.modelData.symbol; color: tab.selected ? toolMenu.tones.accent : toolMenu.tones.muted; size: 16 }
                            LabelText {
                                Layout.fillWidth: true
                                text: tab.text
                                font.weight: tab.selected ? Font.Bold : Font.Medium
                                color: tab.selected ? toolMenu.tones.accent : toolMenu.tones.text
                            }
                        }
                        onClicked: { toolMenu.category = index; filter.clear(); filter.forceActiveFocus() }
                        Keys.onReturnPressed: click()
                        HoverHandler { cursorShape: Qt.PointingHandCursor }
                    }
                }
            }
            Rectangle { width: 1; Layout.fillHeight: true; color: toolMenu.tones.paperEdge }
            ListView {
                id: results
                objectName: "toolResults"
                Layout.fillWidth: true; Layout.minimumWidth: 0
                Layout.fillHeight: true; Layout.minimumHeight: 0
                Layout.margins: 9
                model: toolMenu.entries
                clip: true; spacing: 2
                boundsBehavior: Flickable.StopAtBounds
                keyNavigationWraps: true
                highlightMoveDuration: 0
                Keys.onReturnPressed: toolMenu.run(toolMenu.entries[currentIndex])
                LabelText {
                    visible: !results.count; anchors.centerIn: parent
                    text: qsTranslate("MoRead", "没有匹配的工具")
                }
                delegate: AbstractButton {
                    id: command
                    required property var modelData
                    required property int index
                    width: results.width - 8
                    height: modelData.detail ? 55 : 41
                    text: modelData.label
                    objectName: modelData.objectName || "toolCommand_" + (modelData.key || index)
                    enabled: modelData.enabled !== false
                    hoverEnabled: true
                    opacity: enabled ? 1 : 0.45
                    Accessible.description: modelData.detail || ""
                    background: Rectangle {
                        radius: 8
                        color: command.hovered || command.visualFocus || (command.ListView.isCurrentItem && filter.activeFocus)
                                ? toolMenu.tint : "transparent"
                    }
                    contentItem: RowLayout {
                        spacing: 12
                        Icon { Layout.leftMargin: 7; size: 17; name: command.modelData.symbol; color: toolMenu.tones.accent }
                        ColumnLayout {
                            Layout.fillWidth: true; Layout.minimumWidth: 0; spacing: 2
                            LabelText { Layout.fillWidth: true; text: command.text; font.weight: Font.Medium }
                            LabelText {
                                visible: !!command.modelData.detail; Layout.fillWidth: true
                                text: command.modelData.detail || ""; color: toolMenu.tones.muted; font.pixelSize: 11
                            }
                        }
                        LabelText {
                            visible: !!command.modelData.shortcut
                            text: command.modelData.shortcut || ""; color: toolMenu.tones.muted; font.pixelSize: 12
                            Layout.rightMargin: 6
                        }
                    }
                    HoverHandler { cursorShape: command.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor }
                    onClicked: toolMenu.run(modelData)
                    Keys.onReturnPressed: click()
                }
                ScrollBar.vertical: ScrollBar {}
            }
        }
    }
}
