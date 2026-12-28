import QtQuick
import QtQuick.Controls

Item {
    id: root
    property string icon: ""
    property string tooltip: ""
    property bool active: false
    property bool danger: false
    property int buttonSize: 38
    property int iconSize: 20
    property color iconColor: Theme.ink
    property color activeColor: Theme.accent
    property color activeBg: Theme.accentSoft
    property color hoverBg: Theme.bgDeep
    property real radius: Math.min(width, height) * 0.5
    signal clicked()
    Accessible.role: Accessible.Button
    Accessible.name: tooltip || icon
    Accessible.checkable: active
    Accessible.checked: active
    Accessible.onPressAction: if (enabled) clicked()
    activeFocusOnTab: true
    Keys.onReturnPressed: if (enabled) clicked()
    Keys.onEnterPressed: if (enabled) clicked()
    Keys.onSpacePressed: if (enabled) clicked()

    implicitWidth: buttonSize
    implicitHeight: buttonSize
    opacity: enabled ? 1.0 : 0.4

    Rectangle {
        anchors.fill: parent
        radius: root.radius
        border.width: root.activeFocus ? 1 : 0
        border.color: root.activeColor
        color: root.active ? root.activeBg
                           : (mouse.containsMouse ? (root.danger ? Theme.dangerSoft : root.hoverBg) : "transparent")
        Behavior on color { ColorAnimation { duration: 120 } }
    }

    Icon {
        anchors.centerIn: parent
        name: root.icon
        size: root.iconSize
        filled: root.active && (root.icon === "star" || root.icon === "bookmark" || root.icon === "bookmark_check")
        color: root.active ? root.activeColor : ((root.danger && mouse.containsMouse) ? Theme.danger : root.iconColor)
        Behavior on color { ColorAnimation { duration: 120 } }
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        enabled: root.enabled
        cursorShape: Qt.PointingHandCursor
        onClicked: root.clicked()
    }

    ToolTip.visible: mouse.containsMouse && root.tooltip.length > 0
    ToolTip.text: root.tooltip
    ToolTip.delay: 550
    ToolTip.timeout: 2200
}
