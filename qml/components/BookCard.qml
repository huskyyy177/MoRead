import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: root
    property string bookId: ""
    property string title: ""
    property string author: ""
    property string formatLabel: ""
    property string formatKey: ""
    property url coverUrl
    property real progress: 0
    property int progressPercent: 0
    property bool started: false
    property bool favorite: false
    property string lastReadText: qsTranslate("MoRead", "尚未阅读")
    property int bookmarkCount: 0
    property int wordCount: 0
    property bool missing: false
    property bool selectionMode: false
    property bool selected: false
    signal selectionRequested(string id)
    property bool linkMode: false
    readonly property bool hovered: hoverHandler.hovered
    readonly property string readAction: missing ? qsTranslate("MoRead", "重新定位原文件…") : progress >= 1 ? qsTranslate("MoRead", "打开图书")
                                               : started ? qsTranslate("MoRead", "继续阅读") : qsTranslate("MoRead", "开始阅读")

    signal openRequested(string id)
    signal favoriteRequested(string id)
    signal revealRequested(string id)
    signal removeRequested(string id)
    signal editRequested(string id)
    signal inspectionRequested(string id)
    signal organizeRequested(string id)
    signal coverRequested(string id)
    signal newWindowRequested(string id)

    width: 206
    height: 360

    activeFocusOnTab: true
    Accessible.role: Accessible.ListItem
    Accessible.name: [title, author, formatLabel, started ? progressPercent + "%" : lastReadText].filter(Boolean).join(" · ")
    Accessible.description: readAction + " · " + qsTranslate("MoRead", "按菜单键打开图书操作")
    Accessible.selectable: selectionMode
    Accessible.selected: selected
    Accessible.onPressAction: activate()
    function activate() {
        if (selectionMode) selectionRequested(bookId)
        else openRequested(bookId)
    }
    Keys.onReturnPressed: activate()
    Keys.onEnterPressed: activate()
    Keys.onSpacePressed: activate()
    Keys.onMenuPressed: if (!selectionMode) bookMenu.popup(root, width / 2, height / 2)
    Keys.onPressed: event => {
        if (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier) && !selectionMode) {
            bookMenu.popup(root, width / 2, height / 2)
            event.accepted = true
        }
    }
    Rectangle {
        anchors.fill: parent
        anchors.margins: -2
        color: "transparent"
        border.width: root.activeFocus ? 2 : 0
        border.color: Theme.accent
        radius: 12
    }

    // HoverHandler keeps the hover state alive while the cursor is over the
    // favourite / more buttons (a MouseArea underneath would otherwise lose it).
    HoverHandler { id: hoverHandler }

    // Click anywhere on the card to read.
    MouseArea {
        id: mouse
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onClicked: (event) => {
            if (event.button === Qt.RightButton) {
                if (!root.selectionMode) bookMenu.popup(root, event.x, event.y)
            } else if (root.selectionMode || (event.modifiers & Qt.ControlModifier)) {
                root.selectionRequested(root.bookId)
            } else {
                root.openRequested(root.bookId)
            }
        }
    }

    Item {
        id: coverWrap
        x: (root.width - width) / 2
        y: root.hovered ? -5 : 0
        width: 186
        height: 262
        Behavior on y { NumberAnimation { duration: 170; easing.type: Easing.OutCubic } }

        CoverImage {
            anchors.fill: parent
            source: root.coverUrl
            fallbackTitle: root.title
            radius: 10
            shadow: root.hovered
        }

        Rectangle {
            visible: root.selectionMode
            anchors.fill: parent
            color: root.selected ? "#25246955" : "transparent"
            radius: 10
            border.color: root.selected ? Theme.accent : Theme.line
            border.width: root.selected ? 3 : 1
            Rectangle {
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 10
                width: 26
                height: 26
                radius: 13
                color: root.selected ? Theme.accent : Theme.surface
                border.width: 1
                border.color: root.selected ? "#FFFFFF" : Theme.line
                Icon { visible: root.selected; anchors.centerIn: parent; name: "check"; size: 16; color: "#FFFFFF" }
            }
        }

        // Format badge.
        Rectangle {
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.margins: 10
            height: 22
            width: fmtText.implicitWidth + 16
            radius: 11
            color: "#C71A2620"
            Text {
                id: fmtText
                anchors.centerIn: parent
                text: root.formatLabel.toUpperCase()
                color: "#FBF6EA"
                font.family: Theme.uiFont
                font.pixelSize: 10
                font.weight: Font.DemiBold
                font.letterSpacing: 0.7
            }
        }

        // Missing file / linked-source badges.
        Rectangle {
            visible: root.missing || root.linkMode
            anchors.left: parent.left
            anchors.bottom: parent.bottom
            anchors.margins: 10
            height: 20
            width: badgeText.implicitWidth + 14
            radius: 10
            color: root.missing ? "#D9A33A2B" : "#B31A2620"
            Text {
                id: badgeText
                anchors.centerIn: parent
                text: root.missing ? qsTranslate("MoRead", "文件丢失") : qsTranslate("MoRead", "引用原文件")
                color: "#FBF6EA"
                font.family: Theme.uiFont
                font.pixelSize: 9
                font.weight: Font.DemiBold
            }
        }

        // Favorite quick toggle.
        Rectangle {
            id: favBtn
            activeFocusOnTab: true
            Accessible.role: Accessible.Button
            Accessible.name: (root.favorite ? qsTranslate("MoRead", "取消收藏") : qsTranslate("MoRead", "加入收藏")) + " · " + root.title
            Accessible.onPressAction: root.favoriteRequested(root.bookId)
            Keys.onReturnPressed: root.favoriteRequested(root.bookId)
            Keys.onSpacePressed: root.favoriteRequested(root.bookId)
            border.width: activeFocus ? 2 : 0
            border.color: Theme.gold
            visible: !root.selectionMode && (root.favorite || root.hovered || root.activeFocus || activeFocus || moreBtn.activeFocus)
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 8
            width: 30
            height: 30
            radius: 15
            color: root.favorite ? "#FFF9EC" : (favMouse.containsMouse ? "#EE1D2B25" : "#CC1D2B25")
            Icon {
                anchors.centerIn: parent
                name: "star"
                size: 15
                filled: root.favorite
                color: root.favorite ? Theme.gold : "#FBF6EA"
            }
            MouseArea {
                id: favMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: root.favoriteRequested(root.bookId)
            }
        }

        // More actions.
        Rectangle {
            id: moreBtn
            visible: (root.hovered || activeFocus || root.activeFocus || favBtn.activeFocus) && !root.selectionMode
            activeFocusOnTab: true
            Accessible.role: Accessible.Button
            Accessible.name: qsTranslate("MoRead", "更多") + " · " + root.title
            Accessible.onPressAction: bookMenu.popup(moreBtn, 0, height + 4)
            Keys.onReturnPressed: bookMenu.popup(moreBtn, 0, height + 4)
            Keys.onSpacePressed: bookMenu.popup(moreBtn, 0, height + 4)
            border.width: activeFocus ? 2 : 0
            border.color: Theme.gold
            anchors.right: parent.right
            anchors.top: favBtn.bottom
            anchors.topMargin: 6
            anchors.rightMargin: 8
            width: 30
            height: 30
            radius: 15
            color: moreMouse.containsMouse ? "#EE1D2B25" : "#CC1D2B25"
            Icon {
                anchors.centerIn: parent
                name: "more_horizontal"
                size: 16
                color: "#FBF6EA"
            }
            MouseArea {
                id: moreMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: bookMenu.popup(moreBtn, 0, moreBtn.height + 4)
            }
        }

        // Hover call-to-action.
        Rectangle {
            visible: root.hovered && !root.selectionMode
            opacity: root.hovered ? 1.0 : 0.0
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 16
            width: Math.min(coverWrap.width - 6, Math.max(102, content.implicitWidth + 22))
            height: 32
            radius: 16
            color: "#ED173C31"
            border.width: 1
            border.color: "#55FFFFFF"
            Behavior on opacity { NumberAnimation { duration: 140 } }
            Row {
                id: content
                anchors.centerIn: parent
                spacing: 6
                Icon { name: "book_open"; size: 15; color: "#FBF6EA"; anchors.verticalCenter: parent.verticalCenter }
                Text {
                    text: root.readAction
                    color: "#FBF6EA"
                    font.family: Theme.uiFont
                    font.pixelSize: 12
                    font.weight: Font.DemiBold
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
        }
    }

    Column {
        anchors.top: coverWrap.bottom
        anchors.topMargin: 12
        x: coverWrap.x + 4
        width: coverWrap.width - 8
        spacing: 4

        Text {
            width: parent.width
            text: root.title
            textFormat: Text.PlainText
            color: Theme.ink
            font.family: Theme.uiFont
            font.pixelSize: 16
            font.weight: Font.DemiBold
            elide: Text.ElideRight
            maximumLineCount: 1
        }

        Text {
            width: parent.width
            text: root.author
            textFormat: Text.PlainText
            color: Theme.muted
            font.family: Theme.uiFont
            font.pixelSize: 12
            elide: Text.ElideRight
            maximumLineCount: 1
        }

        Item {
            width: parent.width
            height: 20
            Text {
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                text: root.lastReadText
                color: Theme.muted
                font.family: Theme.uiFont
                font.pixelSize: 12
            }
            Text {
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                visible: root.progress > 0
                text: root.progressPercent + "%"
                color: root.progress >= 1 ? Theme.gold : Theme.accent
                font.family: Theme.uiFont
                font.pixelSize: 12
                font.weight: Font.DemiBold
            }
        }

        Rectangle {
            width: parent.width
            height: 3
            radius: 1.5
            color: Theme.line
            Rectangle {
                width: Math.max(0, Math.min(1, root.progress)) * parent.width
                height: parent.height
                radius: 1.5
                color: root.progress >= 1 ? Theme.gold : Theme.accent
            }
        }
    }

    Action {
        id: actRead
        text: root.readAction
        property string iconName: "book_open"
        onTriggered: root.openRequested(root.bookId)
    }
    Action {
        id: actFavorite
        text: root.favorite ? qsTranslate("MoRead", "取消收藏") : qsTranslate("MoRead", "加入收藏")
        property string iconName: "star"
        onTriggered: root.favoriteRequested(root.bookId)
    }
    Action {
        id: actInspect
        enabled: !root.missing
        text: qsTranslate("MoRead", "文档检查…")
        property string iconName: "scan_text"
        onTriggered: root.inspectionRequested(root.bookId)
    }
    Action {
        id: actEdit
        text: qsTranslate("MoRead", "编辑书籍信息…")
        property string iconName: "file_text"
        onTriggered: root.editRequested(root.bookId)
    }
    Action {
        id: actOrganize
        text: qsTranslate("MoRead", "分类与标签…")
        property string iconName: "layers"
        onTriggered: root.organizeRequested(root.bookId)
    }
    Action {
        id: actCover
        text: qsTranslate("MoRead", "更换封面…")
        property string iconName: "eye"
        onTriggered: root.coverRequested(root.bookId)
    }
    Action {
        id: actNewWindow
        enabled: !root.missing
        text: qsTranslate("MoRead", "在新窗口打开")
        property string iconName: "copy"
        onTriggered: root.newWindowRequested(root.bookId)
    }
    Action {
        id: actReveal
        enabled: !root.missing
        text: qsTranslate("MoRead", "在文件夹中显示")
        property string iconName: "folder_open"
        onTriggered: root.revealRequested(root.bookId)
    }
    Action {
        id: actRemove
        text: qsTranslate("MoRead", "移出书架")
        property string iconName: "trash"
        property bool danger: true
        onTriggered: root.removeRequested(root.bookId)
    }

    Menu {
        id: bookMenu
        objectName: "bookMenu_" + root.bookId
        width: 178
        topPadding: 6
        bottomPadding: 6
        leftPadding: 6
        rightPadding: 6
        background: Rectangle {
            color: Theme.surface
            radius: 12
            border.width: 1
            border.color: Theme.line
        }
        delegate: MenuItem {
            id: mi
            objectName: "bookAction_" + text
            opacity: enabled ? 1 : 0.45
            implicitHeight: 36
            implicitWidth: 166
            contentItem: Row {
                spacing: 10
                leftPadding: 8
                anchors.verticalCenter: parent.verticalCenter
                Icon {
                    name: mi.action && mi.action.iconName ? mi.action.iconName : "chevron_right"
                    size: 16
                    color: mi.action && mi.action.danger ? Theme.danger : Theme.inkSoft
                    anchors.verticalCenter: parent.verticalCenter
                }
                Text {
                    text: mi.text
                    color: mi.action && mi.action.danger ? Theme.danger : Theme.ink
                    font.family: Theme.uiFont
                    font.pixelSize: 13
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
            background: Rectangle {
                radius: 8
                color: mi.highlighted ? Theme.bgDeep : "transparent"
            }
        }
    }

    Component.onCompleted: {
        bookMenu.addAction(actRead)
        bookMenu.addAction(actFavorite)
        bookMenu.addAction(actInspect)
        bookMenu.addAction(actEdit)
        bookMenu.addAction(actOrganize)
        bookMenu.addAction(actCover)
        bookMenu.addAction(actNewWindow)
        bookMenu.addAction(actReveal)
        bookMenu.addAction(actRemove)
    }
}
