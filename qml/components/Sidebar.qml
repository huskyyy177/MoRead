import QtQuick
import QtQuick.Controls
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
    readonly property bool rail: library.preferences.compactShelf
    readonly property bool narrow: width < 212
    readonly property bool shortView: height < 660
    property bool formatsOpen: height >= 866 || root.formatFilter !== "all"
    clip: true
    signal collectionRequested(string key)
    signal formatRequested(string key)
    signal settingsRequested()
    signal dictionaryRequested()
    signal inspectionRequested()
    signal studyRequested()
    color: "#EDECE3"
    readonly property color secondary: "#68776D"
    readonly property var formats: [
        ["all", qsTranslate("MoRead", "全部格式"), "layers"], ["epub", "EPUB", "book_open"], ["pdf", "PDF", "pdf_edit"],
        ["txt", "TXT", "file_text"], ["kindle", qsTranslate("MoRead", "Kindle 系列"), "book_marked"], ["other", qsTranslate("MoRead", "其他格式"), "book_copy"]
    ]
    Rectangle { anchors.right: parent.right; width: 1; height: parent.height; color: "#DCDDD1" }

    component SideAction: AbstractButton {
        id: action
        required property string glyph
        property int count: -1
        property bool current: false
        property bool small: false
        implicitHeight: small ? (root.shortView ? 30 : 34) : (root.shortView ? 36 : 42)
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        onActiveFocusChanged: {
            if (!activeFocus || parent !== nav) return
            if (y < flick.contentY) flick.contentY = y
            if (y + height > flick.contentY + flick.height) flick.contentY = y + height - flick.height
        }
        hoverEnabled: true
        Accessible.name: text
        Accessible.selected: current
        ToolTip.visible: hovered && (root.rail || root.narrow)
        ToolTip.text: Accessible.name
        ToolTip.delay: 300
        leftPadding: root.rail ? 0 : (root.narrow ? 11 : 14)
        rightPadding: leftPadding
        background: Rectangle {
            radius: 10
            color: action.current ? (action.small ? "#DCE5D9" : Theme.accent)
                                    : action.hovered ? "#F9F8F1" : "transparent"
            border.width: action.visualFocus ? 2 : 0
            border.color: Theme.gold
            Behavior on color { ColorAnimation { duration: 110 } }
        }
        contentItem: RowLayout {
            spacing: root.narrow ? 9 : 12
            Item { visible: root.rail; Layout.fillWidth: true }
            Icon {
                name: action.glyph
                size: action.small ? 15 : 18
                color: action.current ? (action.small ? Theme.accent : "#F8F6EB") : action.hovered ? Theme.accent : root.secondary
                strokeWidth: action.current ? 2 : 1.75
            }
            Item { visible: root.rail; Layout.fillWidth: true }
            Text {
                visible: !root.rail
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                text: action.text
                color: action.current ? (action.small ? Theme.accent : "white") : Theme.inkSoft
                font { family: Theme.uiFont; pixelSize: action.small ? 13 : 14; weight: action.current ? Font.DemiBold : Font.Medium }
                elide: Text.ElideRight
            }
            Text {
                visible: !root.rail && action.count >= 0
                text: action.count < 0 ? "" : String(action.count)
                color: action.current ? "#DAE8D7" : root.secondary
                font { family: Theme.uiFont; pixelSize: 12 }
            }
            Icon { visible: action.current && action.small && !root.rail; name: "check"; size: 15; color: Theme.accent }
        }
        HoverHandler { cursorShape: Qt.PointingHandCursor }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: root.rail ? 10 : (root.narrow ? 12 : 16)
        anchors.rightMargin: anchors.leftMargin + 1
        anchors.topMargin: root.shortView ? 12 : 24
        anchors.bottomMargin: root.shortView ? 10 : 17
        spacing: root.shortView ? 8 : 14
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: root.rail ? 0 : root.narrow ? 1 : 5
            Layout.minimumWidth: 0
            spacing: root.narrow ? 5 : 9
            Rectangle {
                visible: !root.rail
                width: 36; height: 36; radius: 11
                color: Theme.accent
                Icon { anchors.centerIn: parent; name: "book_open"; size: 21; color: "#FFF5D3" }
            }
            ColumnLayout {
                visible: !root.rail
                Layout.fillWidth: true
                spacing: -1
                Text { text: qsTranslate("MoRead", "墨阅"); color: Theme.ink; font { family: Theme.displayFont; pixelSize: Theme.english ? (root.narrow ? 16 : 20) : 23; weight: Font.DemiBold; letterSpacing: Theme.english ? 0 : 2 } }
                Text { visible: !Theme.english || library.lite; text: library.lite ? (Theme.english ? "Lite" : "MoRead Lite") : "MoRead"; color: root.secondary; font { family: Theme.uiFont; pixelSize: 11; letterSpacing: 1 } }
            }
            IconButton {
                objectName: "collapseShelf"
                Layout.alignment: Qt.AlignHCenter
                icon: root.rail ? "chevron_right" : "menu"
                buttonSize: 34; iconSize: 18; radius: 9
                hoverBg: Theme.surface; iconColor: root.secondary
                tooltip: root.rail ? qsTranslate("MoRead", "展开书架侧栏") : qsTranslate("MoRead", "收起书架侧栏")
                onClicked: library.setPreference("compactShelf", !root.rail)
            }
        }
        Flickable {
            id: flick
            Layout.minimumHeight: 0
            Layout.minimumWidth: 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            contentWidth: width
            contentHeight: nav.implicitHeight + 2
            ScrollBar.vertical: ScrollBar { width: 5; policy: flick.contentHeight > flick.height ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff }
            ColumnLayout {
                id: nav
                width: parent.width
                spacing: root.shortView ? 2 : 4
                Text {
                    visible: !root.rail
                    Layout.leftMargin: 13; Layout.topMargin: root.shortView ? 1 : 8; Layout.bottomMargin: 5
                    text: qsTranslate("MoRead", "书架"); color: root.secondary
                    font { family: Theme.uiFont; pixelSize: 12; weight: Font.Medium; letterSpacing: 1 }
                }
                Repeater {
                    model: [["all", qsTranslate("MoRead", "全部书籍"), "library_big", root.allCount], ["recent", qsTranslate("MoRead", "最近阅读"), "clock", root.recentCount],
                            ["favorites", qsTranslate("MoRead", "我的收藏"), "heart", root.favoriteCount], ["reading", qsTranslate("MoRead", "正在读"), "book_open", root.readingCount],
                            ["finished", qsTranslate("MoRead", "已读完"), "circle_check", root.finishedCount]]
                    delegate: SideAction {
                        required property var modelData
                        objectName: "nav_" + modelData[0]
                        glyph: modelData[2]; text: modelData[1]; count: modelData[3]
                        current: root.collection === modelData[0]
                        onClicked: root.collectionRequested(modelData[0])
                    }
                }
                Rectangle { Layout.topMargin: 9; Layout.bottomMargin: 5; Layout.fillWidth: true; Layout.leftMargin: 9; Layout.rightMargin: 9; height: 1; color: "#D7DACD" }
                AbstractButton {
                    id: formatsHeader
                    visible: !root.rail
                    Layout.fillWidth: true
                    implicitHeight: 27
                    Accessible.name: qsTranslate("MoRead", "展开或收起格式筛选")
                    contentItem: RowLayout {
                        Text { Layout.leftMargin: 13; Layout.fillWidth: true; text: qsTranslate("MoRead", "文件格式"); color: root.secondary; font { family: Theme.uiFont; pixelSize: 12; weight: Font.Medium } }
                        Icon {
                            visible: formatsHeader.y >= flick.contentY && formatsHeader.y + formatsHeader.height <= flick.contentY + flick.height
                            Layout.rightMargin: 13; name: root.formatsOpen ? "chevron_down" : "chevron_right"; size: 16; color: root.secondary
                        }
                    }
                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                    onClicked: root.formatsOpen = !root.formatsOpen
                }
                Repeater {
                    model: root.formatsOpen || root.rail ? root.formats : []
                    delegate: SideAction {
                        required property var modelData
                        objectName: "format_" + modelData[0]
                        small: true; glyph: modelData[2]; text: modelData[1]
                        current: root.formatFilter === modelData[0]
                        onClicked: root.formatRequested(modelData[0])
                    }
                }
            }
        }
        ColumnLayout {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            spacing: 3
            Rectangle { Layout.fillWidth: true; height: 1; color: "#D7DACD"; Layout.bottomMargin: 5 }
            SideAction {
                objectName: "shelfInspect"; glyph: "scan_text"
                text: Theme.english && root.narrow ? "Inspect" : qsTranslate("MoRead", "文档检查")
                Accessible.name: qsTranslate("MoRead", "文档检查")
                onClicked: root.inspectionRequested()
            }
            SideAction {
                objectName: "openStudy"; glyph: "book_marked"
                text: Theme.english && root.narrow ? "Notes & refs" : qsTranslate("MoRead", "笔记与文献")
                Accessible.name: qsTranslate("MoRead", "笔记与文献")
                enabled: !library.loadError; onClicked: root.studyRequested()
            }
            SideAction { objectName: "shelfDictionary"; glyph: "languages"; text: Theme.english ? "Dictionary" : (library.lite ? qsTranslate("MoRead", "离线词典") : qsTranslate("MoRead", "词典与翻译")); Accessible.name: (library.lite ? qsTranslate("MoRead", "离线词典") : qsTranslate("MoRead", "词典与翻译")); onClicked: root.dictionaryRequested() }
            SideAction { objectName: "startSettings"; glyph: "settings_2"; text: qsTranslate("MoRead", "设置"); onClicked: root.settingsRequested() }
            Text {
                visible: !root.rail && root.height > 740
                Layout.leftMargin: 13
                Layout.topMargin: 4
                text: root.storageText
                font { family: Theme.uiFont; pixelSize: 11 }
                color: root.secondary
            }
        }
    }
}
