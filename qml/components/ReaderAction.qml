import QtQuick
import QtQuick.Controls

AbstractButton {
    id: action
    required property var tones
    property string symbol: ""
    property string hint: text
    property bool selected: false
    property bool showLabel: true
    property bool prominent: false
    property bool danger: false
    property int controlSize: 34
    property int glyphSize: 17
    readonly property color foreground: prominent ? tones.paper
        : danger ? (tones.dark ? "#ff9a8c" : Theme.danger) : selected ? tones.accent : tones.text
    implicitHeight: controlSize
    implicitWidth: Math.max(controlSize, contents.implicitWidth + (showLabel && text ? 20 : 10))
    padding: 0
    hoverEnabled: true
    opacity: enabled ? 1 : 0.42
    Accessible.name: text || hint
    Accessible.description: hint
    Accessible.checked: selected
    Keys.onReturnPressed: click()
    Keys.onEnterPressed: click()
    ToolTip.visible: hovered && hint.length > 0
    ToolTip.text: hint
    ToolTip.delay: 500
    ToolTip.timeout: 3000
    HoverHandler { cursorShape: action.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor }
    background: Rectangle {
        radius: 8
        border.width: action.visualFocus ? 2 : 0
        border.color: action.tones.accent
        color: {
            const c = action.selected ? action.tones.accent : action.tones.text
            if (action.prominent) return action.down ? Qt.darker(action.tones.accent,1.15) : action.tones.accent
            const alpha = action.down ? 0.19 : action.selected ? (action.tones.dark ? 0.25 : 0.13) : action.hovered ? 0.075 : 0
            return Qt.rgba(c.r,c.g,c.b,alpha)
        }
    }
    contentItem: Item {
        Row {
            id: contents
            anchors.centerIn: parent
            spacing: 6
            Icon {
                visible: !!action.symbol
                anchors.verticalCenter: parent.verticalCenter
                name: action.symbol
                size: action.glyphSize
                color: action.foreground
            }
            Text {
                visible: action.showLabel && !!action.text
                anchors.verticalCenter: parent.verticalCenter
                text: action.text
                font.family: Theme.uiFont
                font.pixelSize: 13
                font.weight: action.selected || action.prominent ? Font.DemiBold : Font.Medium
                color: action.foreground
                textFormat: Text.PlainText
            }
        }
    }
}
