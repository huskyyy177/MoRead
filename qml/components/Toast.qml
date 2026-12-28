import QtQuick

Item {
    id: root
    property string message: ""
    property string iconName: "info"
    property string outputPath: ""
    signal openFolder(string path)
    property bool dark: true
    opacity: 0.0
    visible: opacity > 0.01
    width: row.implicitWidth + 44
    height: Math.max(42, row.implicitHeight + 20)

    function show(msg, icon, path) {
        outputPath = path || ""
        message = msg
        iconName = icon || "info"
        opacity = 1.0
        if (library.preferences.readerAnnouncements) root.Accessible.announce(msg)
        timer.restart()
    }

    Connections {
        target: library
        function onPreferenceChanged(key) {
            if (key === "uiLanguage" && !root.outputPath) { timer.stop(); root.opacity = 0 }
        }
    }

    Behavior on opacity { NumberAnimation { duration: 180 } }

    Timer {
        id: timer
        interval: root.outputPath ? 8000 : 2800
        onTriggered: root.opacity = 0.0
    }

    Rectangle {
        anchors.fill: parent
        radius: height / 2
        color: root.dark ? "#25322C" : Theme.surface
        border.width: root.dark ? 0 : 1
        border.color: Theme.line
    }

    Row {
        id: row
        anchors.centerIn: parent
        spacing: 8
        Icon {
            name: root.iconName
            size: 17
            color: root.dark ? "#E8C98F" : Theme.accent
            anchors.verticalCenter: parent.verticalCenter
        }
        Text {
            width: Math.min(implicitWidth, Math.max(100, (root.parent ? root.parent.width : 820) - (root.outputPath ? 220 : 120)))
            text: root.message
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            maximumLineCount: 4
            elide: Text.ElideRight
            color: root.dark ? "#F8F3E8" : Theme.ink
            font.family: Theme.uiFont
            font.pixelSize: 14
            anchors.verticalCenter: parent.verticalCenter
        }
        Text {
            visible: root.outputPath.length > 0
            anchors.verticalCenter: parent.verticalCenter
            text: qsTranslate("MoRead", "打开文件夹")
            color: root.dark ? "#E8C98F" : Theme.accent
            font { family: Theme.uiFont; pixelSize: 14; underline: true }
            MouseArea {
                objectName: "openOutputFolder"
                anchors.fill: parent
                anchors.margins: -4
                cursorShape: Qt.PointingHandCursor
                onClicked: {
                    timer.stop()
                    root.opacity = 0
                    root.openFolder(root.outputPath)
                }
            }
        }
    }
}
