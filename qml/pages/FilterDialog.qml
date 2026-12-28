import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../components"

Popup {
    id: popup
    objectName: "categoryFilter"
    property string confirming: ""
    property bool tags: false
    signal filterRequested(string name, bool tag)
    signal removed()
    modal: true
    focus: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(440, Overlay.overlay.width - 50)
    height: Math.min(470, Overlay.overlay.height - 70)
    padding: 22
    onOpened: confirming = ""
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    Overlay.modal: Rectangle { color: "#661A1208" }
    background: Rectangle { radius: 16; color: Theme.surface; border.width: 1; border.color: Theme.line }
    contentItem: ColumnLayout {
        spacing: 12
        RowLayout {
            Layout.fillWidth: true
            Text {
                text: qsTranslate("MoRead", "筛选书架")
                font { family: Theme.uiFont; pixelSize: 18; weight: Font.DemiBold }
                color: Theme.ink
            }
            Item { Layout.fillWidth: true }
            IconButton { icon: "x"; tooltip: qsTranslate("MoRead", "关闭"); buttonSize: 30; onClicked: popup.close() }
        }
        RowLayout {
            spacing: 8
            PillButton {
                text: qsTranslate("MoRead", "分类")
                compact: true
                primary: !popup.tags
                onClicked: { popup.tags = false; popup.confirming = "" }
            }
            PillButton {
                text: qsTranslate("MoRead", "标签")
                compact: true
                primary: popup.tags
                onClicked: { popup.tags = true; popup.confirming = "" }
            }
            Item { Layout.fillWidth: true }
            PillButton {
                compact: true
                primary: false
                text: qsTranslate("MoRead", "清除筛选")
                onClicked: { popup.filterRequested("", false); popup.close() }
            }
        }
        ListView {
            id: list
            Layout.fillHeight: true
            Layout.fillWidth: true
            spacing: 5
            clip: true
            model: popup.tags ? library.allTags : library.customCollections
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
            delegate: Rectangle {
                objectName: "filter_" + modelData
                width: list.width - 12
                height: 42
                radius: 9
                readonly property bool chosen: (popup.tags ? library.tagFilter : library.collection) === modelData
                color: chosen ? Theme.accentSoft : (rowMouse.containsMouse ? Theme.bgDeep : Theme.bg)
                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: 14
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width - (popup.tags ? 28 : 124)
                    text: modelData
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    font { family: Theme.uiFont; pixelSize: 14 }
                    color: parent.chosen ? Theme.accent : Theme.ink
                }
                MouseArea {
                    id: rowMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: { popup.filterRequested(modelData, popup.tags); popup.close() }
                }
                IconButton {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.rightMargin: 6
                    visible: !popup.tags && popup.confirming !== modelData
                    buttonSize: 30
                    icon: "trash"
                    tooltip: qsTranslate("MoRead", "删除分类，书籍会保留")
                    iconColor: Theme.muted
                    onClicked: popup.confirming = modelData
                }
                PillButton {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.rightMargin: 6
                    compact: true
                    text: qsTranslate("MoRead", "确认删除")
                    visible: !popup.tags && popup.confirming === modelData
                    accentColor: Theme.danger
                    onClicked: {
                        var name = modelData
                        popup.confirming = ""
                        if (library.removeCollection(name)) popup.removed()
                    }
                }
            }
            Text {
                anchors.centerIn: parent
                visible: list.count === 0
                text: popup.tags ? qsTranslate("MoRead", "右键点击图书，可为它添加标签") : qsTranslate("MoRead", "右键点击图书，可为它添加分类")
                color: Theme.muted
                font { family: Theme.uiFont; pixelSize: 13 }
            }
        }
        Text {
            Layout.fillWidth: true
            text: popup.tags ? qsTranslate("MoRead", "点击标签查看相应图书。") : qsTranslate("MoRead", "点击分类查看图书。删除分类不会移除书籍。")
            wrapMode: Text.Wrap
            color: Theme.muted
            font { family: Theme.uiFont; pixelSize: 12 }
        }
    }
}
