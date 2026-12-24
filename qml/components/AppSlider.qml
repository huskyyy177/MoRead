import QtQuick
import QtQuick.Controls

Slider {
    id: control
    property color accentColor: Theme.accent
    property color trackColor: Theme.line
    property color thumbColor: "#FFFFFF"
    property color thumbBorder: accentColor
    property real trackHeight: 4
    property real thumbSize: 16

    hoverEnabled: true

    background: Rectangle {
        x: control.leftPadding
        y: control.topPadding + control.availableHeight / 2 - height / 2
        width: control.availableWidth
        height: control.trackHeight
        radius: height / 2
        color: control.trackColor
        Rectangle {
            width: Math.max(0, Math.min(1, control.visualPosition)) * parent.width
            height: parent.height
            radius: height / 2
            color: control.accentColor
        }
    }

    handle: Rectangle {
        x: control.leftPadding + Math.max(0, Math.min(1, control.visualPosition)) * (control.availableWidth - width)
        y: control.topPadding + control.availableHeight / 2 - height / 2
        width: control.thumbSize
        height: control.thumbSize
        radius: width / 2
        color: control.thumbColor
        border.width: 2
        border.color: control.thumbBorder
        scale: control.pressed ? 1.18 : (control.hovered ? 1.08 : 1.0)
        Behavior on scale { NumberAnimation { duration: 100 } }
    }
}