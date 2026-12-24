import QtQuick
import QtQuick.Shapes

Item {
    id: root
    property string name: ""
    property real size: 20
    property color color: Theme.ink
    property real strokeWidth: 1.8
    property bool filled: false

    implicitWidth: size
    implicitHeight: size

    Shape {
        width: 24
        height: 24
        anchors.centerIn: parent
        scale: root.size / 24
        transformOrigin: Item.Center
        ShapePath {
            strokeColor: root.color
            fillColor: root.filled ? root.color : "transparent"
            strokeWidth: root.strokeWidth
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: Icons.get(root.name) }
        }
    }
}