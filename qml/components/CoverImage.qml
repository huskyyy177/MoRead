import QtQuick
import QtQuick.Effects

Item {
    id: root
    property url source
    property string fallbackTitle: ""
    property real radius: 10
    property bool shadow: true
    property bool rounded: true
    readonly property bool effectsAvailable: GraphicsInfo.api !== GraphicsInfo.Software

    // Soft drop shadow behind the cover.
    Rectangle {
        visible: root.shadow
        anchors.fill: parent
        anchors.topMargin: 8
        anchors.bottomMargin: -6
        anchors.leftMargin: 4
        anchors.rightMargin: -2
        radius: root.radius + 2
        color: "#2C1C10"
        opacity: 0.24
        layer.enabled: root.effectsAvailable
        layer.effect: MultiEffect {
            blurEnabled: true
            blur: 0.8
            blurMax: 24
        }
    }

    Rectangle {
        anchors.fill: parent
        radius: root.radius
        color: Theme.surfaceAlt
        Column {
            anchors.centerIn: parent
            width: parent.width - 26
            visible: img.status === Image.Error || img.status === Image.Null
            spacing: 12
            Icon {
                anchors.horizontalCenter: parent.horizontalCenter
                name: "book_open"
                color: Theme.accent
                size: Math.round(root.width * 0.19)
            }
            Text {
                width: parent.width
                text: root.fallbackTitle
                textFormat: Text.PlainText
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                maximumLineCount: 3
                elide: Text.ElideRight
                font.family: Theme.displayFont
                font.pixelSize: root.width < 130 ? 13 : 19
                color: Theme.ink
            }
        }
    }

    Rectangle {
        id: mask
        anchors.fill: parent
        radius: root.rounded ? root.radius : 0
        visible: false
        layer.enabled: root.effectsAvailable
    }

    Image {
        id: img
        anchors.fill: parent
        source: root.source
        fillMode: sourceSize.width > sourceSize.height || sourceSize.height > 2 * sourceSize.width
                  ? Image.PreserveAspectFit : Image.PreserveAspectCrop
        asynchronous: true
        cache: true
        smooth: true
        visible: status === Image.Ready
        layer.enabled: root.effectsAvailable
        layer.effect: MultiEffect {
            maskEnabled: true
            maskSource: mask
        }
    }

    Rectangle {
        anchors.fill: parent
        radius: root.rounded ? root.radius : 0
        color: "transparent"
        border.width: 1
        border.color: "#25000000"
    }
}
