import QtQuick
import QtQuick.Layouts

Rectangle {
    id: root
    property string collection: "all"
    property string formatFilter: "all"
    property int allCount: 0
    property int recentCount: 0
    property int favoriteCount: 0
    property int readingCount: 0
    property int finishedCount: 0
    property string storageText: ""

    signal collectionRequested(string key)
    signal formatRequested(string key)

    readonly property bool shortView: height < 590
    width: 232
    color: Theme.bgDeep

    component NavRow: Rectangle {
        id: nav
        property string label: ""
        property string iconName: ""
        property int count: -1
        property bool active: false
        signal clicked()
        width: parent ? parent.width : 0
        height: root.shortView ? 35 : 42
        radius: 10
        color: active ? Theme.surface : (navMouse.containsMouse ? "#88FCF9F3" : "transparent")
        Behavior on color { ColorAnimation { duration: 120 } }

        Rectangle {
            visible: nav.active
            x: 0
            anchors.verticalCenter: parent.verticalCenter
            width: 3
            height: 18
            radius: 1.5
            color: Theme.accent
        }
        Icon {
            id: navIcon
            x: 18
            anchors.verticalCenter: parent.verticalCenter
            name: nav.iconName
            size: 18
            color: nav.active ? Theme.accent : Theme.muted
        }
        Text {
            anchors.left: navIcon.right
            anchors.leftMargin: 12
            anchors.right: navCount.left
            anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            text: nav.label
            color: nav.active ? Theme.ink : Theme.inkSoft
            font.family: Theme.uiFont
            font.pixelSize: 14
            font.weight: nav.active ? Font.DemiBold : Font.Normal
            elide: Text.ElideRight
        }
        Text {
            id: navCount
            visible: nav.count >= 0
            anchors.right: parent.right
            anchors.rightMargin: 14
            anchors.verticalCenter: parent.verticalCenter
            text: nav.count >= 0 ? nav.count : ""
            color: nav.active ? Theme.accent : Theme.muted
            font.family: Theme.uiFont
            font.pixelSize: 12
            font.weight: nav.active ? Font.DemiBold : Font.Normal
        }
        MouseArea {
            id: navMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: nav.clicked()
        }
    }

    component FormatRow: Rectangle {
        id: fmt
        property string label: ""
        property string key: ""
        property color dotColor: Theme.faint
        property bool active: false
        signal clicked()
        width: parent ? parent.width : 0
        height: root.shortView ? 29 : 34
        radius: 9
        color: active ? Theme.surface : (fmtMouse.containsMouse ? "#77FCF9F3" : "transparent")
        Behavior on color { ColorAnimation { duration: 120 } }

        Rectangle {
            x: 20
            anchors.verticalCenter: parent.verticalCenter
            width: 7
            height: 7
            radius: 3.5
            color: fmt.dotColor
        }
        Text {
            anchors.left: parent.left
            anchors.leftMargin: 38
            anchors.right: parent.right
            anchors.rightMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            text: fmt.label
            color: fmt.active ? Theme.ink : Theme.inkSoft
            font.family: Theme.uiFont
            font.pixelSize: 13
            font.weight: fmt.active ? Font.DemiBold : Font.Normal
            elide: Text.ElideRight
        }
        Icon {
            visible: fmt.active
            anchors.right: parent.right
            anchors.rightMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            name: "check"
            size: 14
            color: Theme.accent
        }
        MouseArea {
            id: fmtMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: fmt.clicked()
        }
    }

    // Right divider.
    Rectangle {
        anchors.right: parent.right
        width: 1
        height: parent.height
        color: "#D9D0BF"
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: 16
        anchors.rightMargin: 16
        anchors.topMargin: root.shortView ? 12 : 24
        anchors.bottomMargin: root.shortView ? 8 : 18
        spacing: 0

        // Brand.
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 6
            spacing: 12
            Rectangle {
                width: 44
                height: 44
                radius: 13
                color: Theme.accent
                Icon {
                    anchors.centerIn: parent
                    name: "book_open"
                    size: 23
                    color: "#F6EEDC"
                }
                Rectangle {
                    x: parent.width - 12
                    y: 8
                    width: 7
                    height: 7
                    radius: 3.5
                    color: "#D9B375"
                }
            }
            Column {
                Layout.fillWidth: true
                spacing: 0
                Text {
                    text: "墨阅"
                    color: Theme.ink
                    font.family: Theme.displayFont
                    font.pixelSize: 31
                    font.weight: Font.DemiBold
                    font.letterSpacing: 2
                }
                Text {
                    text: "MoRead · 本地阅读"
                    color: Theme.muted
                    font.family: Theme.uiFont
                    font.pixelSize: 11
                    font.letterSpacing: 0.5
                }
            }
        }

        Item { Layout.preferredHeight: root.shortView ? 10 : 30 }

        Text {
            Layout.leftMargin: 18
            Layout.bottomMargin: 6
            text: "书  架"
            color: Theme.muted
            font.family: Theme.uiFont
            font.pixelSize: 12
            font.weight: Font.DemiBold
            font.letterSpacing: 2
        }

        NavRow {
            Layout.fillWidth: true
            label: "全部书籍"
            iconName: "library"
            count: root.allCount
            active: root.collection === "all"
            onClicked: root.collectionRequested("all")
        }
        Item { Layout.preferredHeight: 4 }
        NavRow {
            Layout.fillWidth: true
            label: "最近阅读"
            iconName: "clock"
            count: root.recentCount
            active: root.collection === "recent"
            onClicked: root.collectionRequested("recent")
        }
        Item { Layout.preferredHeight: 4 }
        NavRow {
            Layout.fillWidth: true
            label: "我的收藏"
            iconName: "heart"
            count: root.favoriteCount
            active: root.collection === "favorites"
            onClicked: root.collectionRequested("favorites")
        }

        Item { Layout.preferredHeight: root.shortView ? 10 : 26 }

        Text {
            Layout.leftMargin: 18
            Layout.bottomMargin: 6
            text: "格  式"
            color: Theme.muted
            font.family: Theme.uiFont
            font.pixelSize: 12
            font.weight: Font.DemiBold
            font.letterSpacing: 2
        }

        FormatRow { Layout.fillWidth: true; label: "全部格式"; key: "all"; dotColor: Theme.accent; active: root.formatFilter === "all"; onClicked: root.formatRequested("all") }
        FormatRow { Layout.fillWidth: true; label: "EPUB"; key: "epub"; dotColor: "#2E7D5B"; active: root.formatFilter === "epub"; onClicked: root.formatRequested("epub") }
        FormatRow { Layout.fillWidth: true; label: "PDF"; key: "pdf"; dotColor: "#B0493A"; active: root.formatFilter === "pdf"; onClicked: root.formatRequested("pdf") }
        FormatRow { Layout.fillWidth: true; label: "TXT"; key: "txt"; dotColor: "#B88A4D"; active: root.formatFilter === "txt"; onClicked: root.formatRequested("txt") }
        FormatRow { Layout.fillWidth: true; label: "Kindle 系列"; key: "kindle"; dotColor: "#2F6E8E"; active: root.formatFilter === "kindle"; onClicked: root.formatRequested("kindle") }
        FormatRow { Layout.fillWidth: true; label: "其他格式"; key: "other"; dotColor: "#7B6A9B"; active: root.formatFilter === "other"; onClicked: root.formatRequested("other") }

        Item { Layout.fillHeight: true }

        // Reading overview card.
        Rectangle {
            Layout.fillWidth: true
            visible: root.height >= 730
            Layout.preferredHeight: 158
            radius: 16
            clip: true
            gradient: Gradient {
                GradientStop { position: 0.0; color: "#275143" }
                GradientStop { position: 1.0; color: "#153127" }
            }
            Rectangle {
                x: parent.width - 56
                y: -38
                width: 140
                height: 140
                radius: 70
                color: "transparent"
                border.width: 1.5
                border.color: "#33D7B377"
            }
            Rectangle {
                x: parent.width - 28
                y: -12
                width: 92
                height: 92
                radius: 46
                color: "transparent"
                border.width: 1.2
                border.color: "#26D7B377"
            }
            Column {
                anchors.fill: parent
                anchors.margins: 16
                spacing: 6
                Text {
                    text: "阅 读 手 记"
                    color: "#D7B377"
                    font.family: Theme.uiFont
                    font.pixelSize: 10
                    font.weight: Font.DemiBold
                    font.letterSpacing: 1.6
                }
                Text {
                    width: parent.width
                    text: "把时间交给文字，\n把世界留给自己。"
                    color: "#F7F0DF"
                    font.family: Theme.displayFont
                    font.pixelSize: 17
                    lineHeight: 1.3
                }
                Item { Layout.preferredHeight: 2 }
                Text {
                    text: "在读 " + root.readingCount + " 本  ·  已读完 " + root.finishedCount + " 本"
                    color: "#C9D5CC"
                    font.family: Theme.uiFont
                    font.pixelSize: 12
                }
                Text {
                    text: root.storageText
                    color: "#93A79C"
                    font.family: Theme.uiFont
                    font.pixelSize: 11
                }
            }
        }

        Item { Layout.preferredHeight: 12 }

        Text {
            Layout.alignment: Qt.AlignHCenter
            visible: root.height >= 530
            text: "墨阅 MoRead  " + Qt.application.version
            color: Theme.faint
            font.family: Theme.uiFont
            font.pixelSize: 10
        }
    }
}
