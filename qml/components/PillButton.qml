import QtQuick

Item {
    id: root
    property string text: ""
    property string icon: ""
    property bool primary: true
    property bool compact: false
    property bool outline: false
    property color accentColor: Theme.accent
    signal clicked()
    Accessible.role: Accessible.Button
    Accessible.name: text
    Accessible.onPressAction: if (enabled) clicked()
    activeFocusOnTab: true
    Keys.onReturnPressed: if (enabled) clicked()
    Keys.onEnterPressed: if (enabled) clicked()
    Keys.onSpacePressed: if (enabled) clicked()

    implicitHeight: compact ? 34 : 42
    implicitWidth: row.implicitWidth + (compact ? 28 : 40)
    opacity: enabled ? 1.0 : 0.55

    Rectangle {
        anchors.fill: parent
        radius: height * 0.5
        color: {
            if (root.primary) {
                if (mouse.pressed) return Qt.darker(root.accentColor, 1.18)
                if (mouse.containsMouse) return Qt.lighter(root.accentColor, 1.12)
                return root.accentColor
            }
            if (root.outline)
                return mouse.containsMouse ? Theme.accentSoft : "transparent"
            return mouse.containsMouse ? Theme.surfaceAlt : Theme.surface
        }
        border.width: root.activeFocus ? 2 : (root.outline ? 1 : 0)
        border.color: root.activeFocus ? Theme.gold : (root.outline ? Theme.accent : "transparent")
        Behavior on color { ColorAnimation { duration: 120 } }
    }

    Row {
        id: row
        anchors.centerIn: parent
        spacing: 7
        Icon {
            visible: root.icon.length > 0
            name: root.icon
            size: root.compact ? 15 : 17
            color: root.primary ? "#FBF6EA" : (root.outline ? Theme.accent : Theme.ink)
            anchors.verticalCenter: parent.verticalCenter
        }
        Text {
            text: root.text
            color: root.primary ? "#FBF6EA" : (root.outline ? Theme.accent : Theme.ink)
            font.family: Theme.uiFont
            font.pixelSize: root.compact ? 13 : 14
            font.weight: Font.DemiBold
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        enabled: root.enabled
        cursorShape: Qt.PointingHandCursor
        onClicked: root.clicked()
    }
}
