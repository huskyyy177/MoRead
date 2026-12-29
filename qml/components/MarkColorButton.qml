import QtQuick
import QtQuick.Controls

AbstractButton {
    id: button
    required property var engine
    required property string colorKey
    property var tones: engine.themeColors
    property bool withLabel: false
    readonly property color sample: engine.swatchColor(colorKey, tones.dark)
    readonly property bool picking: picker.visible
    signal chosen(string key)

    implicitWidth: body.implicitWidth + 16
    implicitHeight: 34
    padding: 0
    hoverEnabled: true
    text: qsTranslate("MoRead", "颜色")
    Accessible.name: qsTranslate("MoRead", "选择标注颜色") + " " + String(sample)
    Keys.onReturnPressed: click()
    Keys.onEnterPressed: click()
    function openAt(anchor) { picker.showFor(button, anchor) }
    onClicked: openAt(button)
    ToolTip.visible: hovered && !picking
    ToolTip.text: qsTranslate("MoRead", "自定义颜色") + "  " + String(sample).toUpperCase()
    ToolTip.delay: 400
    HoverHandler { cursorShape: Qt.PointingHandCursor }
    background: Rectangle {
        color: button.hovered || button.picking ? Qt.rgba(button.tones.accent.r,button.tones.accent.g,button.tones.accent.b,0.12) : "transparent"
        border.color: button.visualFocus ? button.tones.accent : button.tones.paperEdge
        border.width: button.visualFocus ? 2 : 1
        radius: 8
    }
    contentItem: Item {
        Row {
            id: body
            spacing: 5
            anchors.centerIn: parent
            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: 19; height: 19; radius: 10
                color: button.sample
                border.color: button.tones.dark ? "#65ffffff" : "#33000000"
            }
            Text {
                visible: button.withLabel
                anchors.verticalCenter: parent.verticalCenter
                text: button.text; color: button.tones.text
                font { family: Theme.uiFont; pixelSize: 13 }
            }
            Icon {
                anchors.verticalCenter: parent.verticalCenter
                name: "chevron_down"; size: 14; color: button.tones.text
            }
        }
    }
    MarkColorPicker {
        id: picker
        objectName: button.objectName + "_picker"
        tones: button.tones
        engine: button.engine
        onChosen: key => button.chosen(key)
    }
}
