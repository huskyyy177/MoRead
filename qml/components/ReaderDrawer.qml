import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

Item {
    id: root
    anchors.fill: parent
    clip: true

    property var engine: null
    property var keyHints: ({})
    property string panel: ""
    property bool jumpWhenReady: false
    onPanelChanged: {
        jumpWhenReady = false
        if (panel === "search") Qt.callLater(resultList.revealMatch)
    }
    readonly property bool opened: panel.length > 0
    readonly property bool animateDrawer: GraphicsInfo.api !== GraphicsInfo.Software
    readonly property var tc: engine ? engine.themeColors : ({
        "paper": Qt.rgba(0.984, 0.965, 0.925, 1), "paperEdge": Qt.rgba(0.85, 0.81, 0.73, 1),
        "text": Qt.rgba(0.17, 0.15, 0.13, 1), "muted": Qt.rgba(0.56, 0.51, 0.44, 1),
        "accent": Qt.rgba(0.54, 0.35, 0.17, 1), "highlight": Qt.rgba(0.91, 0.77, 0.50, 1),
        "bg": Qt.rgba(0.91, 0.88, 0.82, 1), "dark": false
    })
    readonly property real drawerWidth: Math.min(416, parent ? parent.width - 64 : 416)
    readonly property color cardColor: tc.dark ? Qt.lighter(tc.paper, 1.28) : "#FFFFFF"
    readonly property color hoverColor: tc.dark ? Qt.lighter(tc.paper, 1.42) : "#F4EFE5"
    readonly property color borderColor: tc.dark ? Qt.lighter(tc.paper, 1.55) : "#E6DDCD"
    readonly property color accentTint: root.alpha(tc.accent, tc.dark ? 0.24 : 0.11)
    readonly property color accentBorder: root.alpha(tc.accent, 0.45)
    readonly property color faintText: tc.muted

    signal closeRequested()
    signal toast(string message, string iconName)
    signal noteEditRequested(string id, string note, string colorKey, string excerpt, string location)
    signal pdfToolsRequested()
    signal publicationRequested()
    signal checkUpdatesRequested()
    signal settingsRequested()
    signal annotationDeleteRequested(string id)

    function alpha(c, a) {
        return Qt.rgba(c.r, c.g, c.b, a)
    }

    function annotColor(key) {
        if (key === "green") return root.tc.dark ? "#7BC892" : "#2F8F5B"
        if (key === "blue") return root.tc.dark ? "#79B8EE" : "#2F75B8"
        if (key === "pink") return root.tc.dark ? "#EE8FAE" : "#C24E7B"
        return root.tc.dark ? "#E8C15C" : "#C08A18"
    }

    z: 40

    function panelTitle() {
        if (panel === "toc") return qsTranslate("MoRead", "目录")
        if (panel === "search") return qsTranslate("MoRead", "全文搜索")
        if (panel === "bookmarks") return qsTranslate("MoRead", "书签")
        if (panel === "annotations") return qsTranslate("MoRead", "标注与笔记")
        if (panel === "settings") return qsTranslate("MoRead", "排版与主题")
        return ""
    }

    function focusSearch() {
        searchField.forceActiveFocus()
        searchField.selectAll()
    }
    function searchFor(query, chapter) {
        searchDebounce.stop()
        searchField.text = query
        if (!root.engine) return
        if (chapter !== undefined) root.engine.searchFromChapter(query, chapter)
        else root.engine.setSearchQuery(query)
    }

    // Dim layer behind the drawer.
    Rectangle {
        anchors.fill: parent
        color: "#000000"
        opacity: root.opened ? (root.tc.dark ? 0.48 : 0.22) : 0.0
        visible: opacity > 0.01
        Behavior on opacity { enabled: root.animateDrawer; NumberAnimation { duration: 200 } }
        MouseArea {
            anchors.fill: parent
            onClicked: root.closeRequested()
        }
    }

    // Drawer surface.
    Rectangle {
        id: surface
        property real reveal: root.opened ? 1 : 0
        visible: reveal > 0
        y: 0
        height: parent.height
        width: root.drawerWidth
        x: parent.width - reveal * width
        color: root.tc.paper
        Behavior on reveal { enabled: root.animateDrawer; NumberAnimation { duration: 220; easing.type: Easing.OutCubic } }

        // Swallow clicks/wheel events inside the drawer so they do not reach the dim layer.
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onWheel: (wheel) => wheel.accepted = true
        }

        Rectangle {
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: 1
            color: root.borderColor
        }

        // Header.
        Item {
            id: drawerHeader
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.leftMargin: 24
            anchors.rightMargin: 18
            anchors.topMargin: 18
            height: 44

            Row {
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                spacing: 10
                Text {
                    text: root.panelTitle()
                    color: root.tc.text
                    font.family: Theme.displayFont
                    font.pixelSize: 24
                    font.weight: Font.DemiBold
                    anchors.verticalCenter: parent.verticalCenter
                }
                Rectangle {
                    visible: root.panel === "toc"
                    height: 22
                    width: tocCountText.implicitWidth + 16
                    radius: 11
                    color: root.accentTint
                    anchors.verticalCenter: parent.verticalCenter
                    Text {
                        id: tocCountText
                        anchors.centerIn: parent
                        text: root.engine ? root.engine.toc.length + qsTranslate("MoRead", " 章") : ""
                        color: root.tc.accent
                        font.family: Theme.uiFont
                        font.pixelSize: 11
                        font.weight: Font.DemiBold
                    }
                }
            }

            IconButton {
                visible: root.panel === "settings"
                anchors.right: parent.right
                anchors.rightMargin: 146
                anchors.verticalCenter: parent.verticalCenter
                icon: "settings_2"
                iconColor: root.tc.text
                buttonSize: 32
                iconSize: 17
                tooltip: qsTranslate("MoRead", "应用设置 (Ctrl+,)")
                onClicked: root.settingsRequested()
            }
            PillButton {
                objectName: "settingsCheckUpdates"
                visible: root.panel === "settings"
                anchors.right: parent.right
                anchors.rightMargin: 43
                anchors.verticalCenter: parent.verticalCenter
                compact: true
                text: qsTranslate("MoRead", "检查更新")
                accentColor: root.tc.dark ? Theme.accent : root.tc.accent
                onClicked: root.checkUpdatesRequested()
            }
            IconButton {
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                icon: "x"
                iconSize: 19
                iconColor: root.tc.text
                hoverBg: root.hoverColor
                tooltip: qsTranslate("MoRead", "关闭")
                onClicked: root.closeRequested()
            }
        }

        Rectangle {
            id: headerLine
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: drawerHeader.bottom
            anchors.topMargin: 12
            anchors.leftMargin: 22
            anchors.rightMargin: 22
            height: 1
            color: root.borderColor
        }

        Item {
            id: bodyArea
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: headerLine.bottom
            anchors.bottom: parent.bottom
            anchors.leftMargin: 18
            anchors.rightMargin: 14
            anchors.topMargin: 12
            anchors.bottomMargin: 10

            // =============================== TOC ===============================
            Item {
                anchors.fill: parent
                visible: root.panel === "toc"

                ListView {
                    id: tocList
                    anchors.fill: parent
                    anchors.rightMargin: 4
                    clip: true
                    spacing: 2
                    model: root.engine ? root.engine.toc : []
                    boundsBehavior: Flickable.StopAtBounds
                    cacheBuffer: 800

                    delegate: Rectangle {
                        id: tocRow
                        readonly property var entries: root.engine ? root.engine.toc : []
                        readonly property bool active: {
                            if (!root.engine || index < 0 || index >= entries.length) return false
                            var cur = entries[index]
                            var nextEntry = (index + 1 < entries.length) ? entries[index + 1] : null
                            var page = root.engine.currentPage
                            if (page < cur.pageIndex) return false
                            if (nextEntry && page >= nextEntry.pageIndex) return false
                            return true
                        }
                        width: ListView.view.width
                        height: 44
                        radius: 9
                        color: active ? root.accentTint : (tocMouse.containsMouse ? root.hoverColor : "transparent")
                        Behavior on color { ColorAnimation { duration: 110 } }

                        Row {
                            anchors.fill: parent
                            anchors.leftMargin: 12 + Math.min(4, Math.max(0, modelData.level || 0)) * 15
                            anchors.rightMargin: 12
                            spacing: 8

                            Rectangle {
                                visible: (modelData.level || 0) === 0
                                width: 5
                                height: 5
                                radius: 2.5
                                color: tocRow.active ? root.tc.accent : root.borderColor
                                anchors.verticalCenter: parent.verticalCenter
                            }

                            Text {
                                width: parent.width - 58
                                text: modelData.title
                                textFormat: Text.PlainText
                                color: tocRow.active ? root.tc.accent : root.tc.text
                                font.family: Theme.uiFont
                                font.pixelSize: 14
                                font.weight: tocRow.active ? Font.DemiBold : Font.Normal
                                elide: Text.ElideRight
                                maximumLineCount: 1
                                anchors.verticalCenter: parent.verticalCenter
                            }

                            Text {
                                text: String(modelData.page)
                                color: tocRow.active ? root.tc.accent : root.faintText
                                font.family: Theme.uiFont
                                font.pixelSize: 12
                                anchors.verticalCenter: parent.verticalCenter
                            }
                        }

                        MouseArea {
                            id: tocMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                root.engine.goToToc(modelData.index)
                                root.closeRequested()
                            }
                        }
                    }

                    ScrollBar.vertical: ScrollBar {
                        id: tocBar
                        policy: ScrollBar.AsNeeded
                        width: 8
                        contentItem: Rectangle { implicitWidth: 5; radius: 2.5; color: root.tc.muted; opacity: tocBar.active ? 0.6 : 0.25 }
                    }
                }

                Column {
                    visible: !root.engine || root.engine.toc.length === 0
                    anchors.centerIn: parent
                    spacing: 10
                    Icon { anchors.horizontalCenter: parent.horizontalCenter; name: "list_tree"; size: 36; color: root.faintText }
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: qsTranslate("MoRead", "这本书没有提供目录")
                        color: root.faintText
                        font.family: Theme.uiFont
                        font.pixelSize: 14
                    }
                }
            }

            // =============================== Search ===============================
            Item {
                anchors.fill: parent
                visible: root.panel === "search"

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 10

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 42
                        Layout.rightMargin: 6
                        radius: 12
                        color: root.cardColor
                        border.width: 1
                        border.color: searchField.activeFocus ? root.tc.accent : root.borderColor

                        Connections {
                            target: root.engine
                            function onSearchChanged() {
                                if (!root.engine)
                                    return
                                if (root.jumpWhenReady && (root.engine.searchCount > 0 || !root.engine.searching))
                                    Qt.callLater(searchField.jump)
                                if (root.panel === "search" && root.engine.currentSearchIndex >= 0)
                                    Qt.callLater(resultList.revealMatch)
                            }
                            function onBookChanged() {
                                searchDebounce.stop()
                                root.jumpWhenReady = false
                                searchField.text = root.engine.searchQuery
                            }
                        }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 6
                            spacing: 8
                            Icon {
                                name: "search"
                                size: 17
                                color: searchField.activeFocus ? root.tc.accent : root.tc.muted
                                Layout.alignment: Qt.AlignVCenter
                            }
                            TextField {
                                id: searchField
                                objectName: "bookSearchText"
                                function jump() {
                                    if (!root.jumpWhenReady || root.panel !== "search" || !root.engine)
                                        return
                                    root.jumpWhenReady = false
                                    if (root.engine.searchCount > 0 && text.trim() === root.engine.searchQuery) {
                                        root.engine.nextSearchResult()
                                        root.closeRequested()
                                    }
                                }
                                Layout.fillWidth: true
                                Layout.alignment: Qt.AlignVCenter
                                Layout.rightMargin: 4
                                background: null
                                padding: 0
                                leftPadding: 0
                                rightPadding: 0
                                topPadding: 0
                                bottomPadding: 0
                                verticalAlignment: TextInput.AlignVCenter
                                color: root.tc.text
                                selectionColor: root.tc.accent
                                selectedTextColor: "#FFFFFF"
                                font.family: Theme.uiFont
                                font.pixelSize: 14
                                placeholderText: qsTranslate("MoRead", "输入关键词，搜索全书")
                                placeholderTextColor: root.faintText
                                selectByMouse: true
                                clip: true
                                onTextEdited: {
                                    root.jumpWhenReady = false
                                    if (text.trim() !== root.engine.searchQuery)
                                        root.engine.clearSearch()
                                    searchDebounce.restart()
                                }
                                onAccepted: {
                                    searchDebounce.stop()
                                    root.engine.setSearchQuery(text)
                                    root.jumpWhenReady = true
                                    if (!root.engine.searching || root.engine.searchCount > 0) jump()
                                }
                                Keys.onEscapePressed: root.closeRequested()
                            }
                            IconButton {
                                visible: searchField.text.length > 0
                                icon: "x"
                                buttonSize: 28
                                iconSize: 14
                                iconColor: root.tc.muted
                                hoverBg: root.hoverColor
                                Layout.alignment: Qt.AlignVCenter
                                onClicked: {
                                    searchDebounce.stop()
                                    root.jumpWhenReady = false
                                    searchField.text = ""
                                    root.engine.clearSearch()
                                }
                            }
                        }
                    }

                    Timer {
                        id: searchDebounce
                        interval: 200
                        onTriggered: root.engine.setSearchQuery(searchField.text)
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.leftMargin: 4
                        Layout.rightMargin: 10
                        Layout.preferredHeight: 28
                        spacing: 6

                        Text {
                            Layout.fillWidth: true
                            text: {
                                if (!root.engine) return ""
                                if (searchField.text.trim().length === 0) return qsTranslate("MoRead", "在整本书中查找字词")
                                if (root.engine.searching) return qsTranslate("MoRead", "正在搜索 ") + root.engine.searchPercent + qsTranslate("MoRead", "% · 已找到 ") + root.engine.searchCount + qsTranslate("MoRead", " 处")
                                if (searchDebounce.running) return qsTranslate("MoRead", "准备搜索…")
                                if (root.engine.moreSearchResults) return qsTranslate("MoRead", "已显示 ") + root.engine.searchCount + qsTranslate("MoRead", " 处，向下查看更多")
                                if (root.engine.searchCount > 0) return qsTranslate("MoRead", "找到 ") + root.engine.searchCount + qsTranslate("MoRead", " 处匹配")
                                return root.engine.searching ? qsTranslate("MoRead", "正在搜索…") : qsTranslate("MoRead", "未找到相关内容")
                            }
                            color: root.tc.muted
                            font.family: Theme.uiFont
                            font.pixelSize: 12
                        }
                        IconButton {
                            visible: root.engine && root.engine.searchCount > 0
                            icon: "chevron_up"
                            buttonSize: 28
                            iconSize: 15
                            iconColor: root.tc.text
                            hoverBg: root.hoverColor
                            tooltip: qsTranslate("MoRead", "上一处")
                            Layout.alignment: Qt.AlignVCenter
                            onClicked: root.engine.prevSearchResult()
                        }
                        IconButton {
                            visible: root.engine && root.engine.searchCount > 0
                            icon: "chevron_down"
                            buttonSize: 28
                            iconSize: 15
                            iconColor: root.tc.text
                            hoverBg: root.hoverColor
                            tooltip: qsTranslate("MoRead", "下一处")
                            Layout.alignment: Qt.AlignVCenter
                            onClicked: root.engine.nextSearchResult()
                        }
                    }

                    ListView {
                        id: resultList
                        function revealMatch() {
                            if (root.engine && root.engine.currentSearchIndex >= 0 && root.engine.currentSearchIndex < count)
                                positionViewAtIndex(root.engine.currentSearchIndex, ListView.Contain)
                        }
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.rightMargin: 6
                        clip: true
                        spacing: 8
                        model: root.engine ? root.engine.searchResults : []
                        footer: Item {
                            width: resultList.width
                            height: root.engine && root.engine.moreSearchResults ? 54 : 0
                            visible: height > 0
                            PillButton {
                                anchors.centerIn: parent
                                compact: true
                                outline: true
                                text: qsTranslate("MoRead", "加载更多匹配")
                                onClicked: {
                                    var at = resultList.contentY
                                    root.engine.loadMoreSearchResults()
                                    Qt.callLater(function() { resultList.contentY = at })
                                }
                            }
                        }
                        visible: root.engine && root.engine.searchCount > 0
                        boundsBehavior: Flickable.StopAtBounds
                        cacheBuffer: 500

                        delegate: Rectangle {
                            width: ListView.view.width
                            height: resultCol.implicitHeight + 22
                            radius: 11
                            color: (root.engine && root.engine.currentSearchIndex === modelData.index)
                                   ? root.accentTint
                                   : (resMouse.containsMouse ? root.hoverColor : root.cardColor)
                            border.width: 1
                            border.color: (root.engine && root.engine.currentSearchIndex === modelData.index)
                                          ? root.accentBorder
                                          : root.borderColor

                            Column {
                                id: resultCol
                                x: 13
                                y: 11
                                width: parent.width - 26
                                spacing: 5
                                Row {
                                    width: parent.width
                                    spacing: 8
                                    Text {
                                        width: parent.width - pageTag.width - 8
                                        text: modelData.chapterTitle
                                        textFormat: Text.PlainText
                                        color: modelData.index === root.engine.currentSearchIndex ? root.tc.accent : root.tc.text
                                        font.family: Theme.uiFont
                                        font.pixelSize: 12
                                        font.weight: Font.DemiBold
                                        elide: Text.ElideRight
                                        maximumLineCount: 1
                                    }
                                    Text {
                                        id: pageTag
                                        text: "P." + modelData.page
                                        color: root.faintText
                                        font.family: Theme.uiFont
                                        font.pixelSize: 11
                                    }
                                }
                                Text {
                                    width: parent.width
                                    textFormat: Text.PlainText
                                    text: modelData.snippet
                                    color: root.tc.text
                                    font.family: Theme.uiFont
                                    font.pixelSize: 13
                                    lineHeight: 1.45
                                    wrapMode: Text.Wrap
                                    maximumLineCount: 3
                                    elide: Text.ElideRight
                                }
                            }

                            MouseArea {
                                id: resMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    root.engine.goToSearchResult(modelData.index)
                                    root.closeRequested()
                                }
                            }
                        }

                        ScrollBar.vertical: ScrollBar {
                            id: resBar
                            policy: ScrollBar.AsNeeded
                            width: 8
                            contentItem: Rectangle { implicitWidth: 5; radius: 2.5; color: root.tc.muted; opacity: resBar.active ? 0.6 : 0.25 }
                        }
                    }

                    // Help state when there are no results yet.
                    Item {
                        visible: root.engine && root.engine.searchCount === 0
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Column {
                            anchors.centerIn: parent
                            width: parent.width - 30
                            spacing: 10
                            Icon {
                                anchors.horizontalCenter: parent.horizontalCenter
                                name: root.engine && root.engine.fixedLayout && !root.engine.searching && searchField.text.trim().length > 0 ? "layers" : "search"
                                size: 34
                                color: root.faintText
                            }
                            Text {
                                width: parent.width
                                horizontalAlignment: Text.AlignHCenter
                                text: {
                                    if (root.engine && root.engine.searching) return qsTranslate("MoRead", "搜索中，可以随时修改关键词")
                                    if (searchDebounce.running) return ""
                                    if (root.engine && root.engine.comic) return qsTranslate("MoRead", "漫画没有可搜索的文字层")
                                    if (searchField.text.trim().length > 0) return qsTranslate("MoRead", "换一个词试试，或检查是否有错别字")
                                    if (root.engine && root.engine.fixedLayout) return qsTranslate("MoRead", "搜索文档文字层")
                                    return qsTranslate("MoRead", "输入关键词后，这里会列出全书的匹配段落")
                                }
                                color: root.faintText
                                font.family: Theme.uiFont
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                                lineHeight: 1.5
                            }
                        }
                    }
                }
            }

            // =============================== Bookmarks ===============================
            Item {
                anchors.fill: parent
                visible: root.panel === "bookmarks"

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 12

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.rightMargin: 6
                        Layout.preferredHeight: 44
                        radius: 12
                        color: addBmMouse.containsMouse ? root.accentTint : "transparent"
                        border.width: 1
                        border.color: root.accentBorder
                        Behavior on color { ColorAnimation { duration: 120 } }

                        Row {
                            anchors.centerIn: parent
                            spacing: 8
                            Icon {
                                name: root.engine && root.engine.bookmarked ? "bookmark_check" : "bookmark_plus"
                                size: 17
                                color: root.tc.accent
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            Text {
                                text: root.engine && root.engine.bookmarked ? qsTranslate("MoRead", "移除当前页书签") : qsTranslate("MoRead", "为当前页添加书签")
                                color: root.tc.accent
                                font.family: Theme.uiFont
                                font.pixelSize: 13
                                font.weight: Font.DemiBold
                                anchors.verticalCenter: parent.verticalCenter
                            }
                        }

                        MouseArea {
                            id: addBmMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.engine.toggleBookmark()
                        }
                    }

                    ListView {
                        id: bmList
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.rightMargin: 6
                        clip: true
                        spacing: 8
                        model: root.engine ? root.engine.bookmarks : []
                        boundsBehavior: Flickable.StopAtBounds

                        delegate: Rectangle {
                            width: ListView.view.width
                            height: bmCol.implicitHeight + 24
                            radius: 12
                            color: bmMouse.containsMouse ? root.hoverColor : root.cardColor
                            border.width: 1
                            border.color: root.borderColor
                            Behavior on color { ColorAnimation { duration: 110 } }

                            Column {
                                id: bmCol
                                x: 14
                                y: 12
                                width: parent.width - 58
                                spacing: 7
                                Text {
                                    width: parent.width
                                    text: "“" + (modelData.excerpt || qsTranslate("MoRead", "未命名页")) + "”"
                                    textFormat: Text.PlainText
                                    color: root.tc.text
                                    font.family: Theme.displayFont
                                    font.pixelSize: 15
                                    lineHeight: 1.4
                                    wrapMode: Text.Wrap
                                    maximumLineCount: 2
                                    elide: Text.ElideRight
                                }
                                Text {
                                    text: qsTranslate("MoRead", "第 %1 页").arg(modelData.page) + "  ·  " + Theme.formatBookmarkTime(modelData.createdAt)
                                    color: root.faintText
                                    font.family: Theme.uiFont
                                    font.pixelSize: 12
                                }
                            }

                            MouseArea {
                                id: bmMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    root.engine.goToBookmark(index)
                                    root.closeRequested()
                                }
                            }

                            IconButton {
                                anchors.right: parent.right
                                anchors.rightMargin: 6
                                anchors.verticalCenter: parent.verticalCenter
                                icon: "trash"
                                buttonSize: 32
                                iconSize: 15
                                iconColor: root.tc.muted
                                hoverBg: root.hoverColor
                                danger: true
                                tooltip: qsTranslate("MoRead", "删除书签")
                                onClicked: root.engine.removeBookmark(index)
                            }
                        }

                        ScrollBar.vertical: ScrollBar {
                            id: bmBar
                            policy: ScrollBar.AsNeeded
                            width: 8
                            contentItem: Rectangle { implicitWidth: 5; radius: 2.5; color: root.tc.muted; opacity: bmBar.active ? 0.6 : 0.25 }
                        }
                    }

                    Item {
                        visible: !root.engine || root.engine.bookmarks.length === 0
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Column {
                            anchors.centerIn: parent
                            width: parent.width - 30
                            spacing: 10
                            Icon { anchors.horizontalCenter: parent.horizontalCenter; name: "bookmark"; size: 34; color: root.faintText }
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: qsTranslate("MoRead", "还没有书签")
                                color: root.tc.text
                                font.family: Theme.uiFont
                                font.pixelSize: 14
                                font.weight: Font.DemiBold
                            }
                            Text {
                                width: parent.width
                                horizontalAlignment: Text.AlignHCenter
                                text: qsTranslate("MoRead", "遇到想反复回看的段落，点击上方按钮或右上角的书签图标，把这一页收藏起来。")
                                color: root.faintText
                                font.family: Theme.uiFont
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                                lineHeight: 1.5
                            }
                        }
                    }
                }
            }

            // =============================== Annotations ===============================
            Item {
                anchors.fill: parent
                visible: root.panel === "annotations"

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 12

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.rightMargin: 6
                        Layout.preferredHeight: 44
                        radius: 12
                        color: root.accentTint
                        border.width: 1
                        border.color: root.accentBorder

                        Row {
                            anchors.centerIn: parent
                            spacing: 8
                            Icon {
                                name: "highlighter"
                                size: 16
                                color: root.tc.accent
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            Text {
                                width: 300
                                text: qsTranslate("MoRead", "共 ") + (root.engine ? root.engine.annotationCount : 0) + qsTranslate("MoRead", " 处标注 · 拖选文字 / 区域，或用画笔手绘")
                                color: root.tc.accent
                                font.family: Theme.uiFont
                                font.pixelSize: 12
                                elide: Text.ElideRight
                                anchors.verticalCenter: parent.verticalCenter
                            }
                        }
                    }

                    PillButton {
                        visible: root.engine && root.engine.isPdf
                        compact: true
                        text: qsTranslate("MoRead", "PDF 内嵌批注 · ") + (root.engine ? root.engine.embeddedNotes.length : 0) + qsTranslate("MoRead", "   /   写回 PDF")
                        icon: "pdf_edit"
                        Layout.alignment: Qt.AlignHCenter
                        onClicked: root.pdfToolsRequested()
                    }
                    ListView {
                        id: annotList
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.rightMargin: 6
                        clip: true
                        spacing: 8
                        model: root.engine ? root.engine.annotations : []
                        boundsBehavior: Flickable.StopAtBounds

                        delegate: Rectangle {
                            width: ListView.view.width
                            height: annotCol.implicitHeight + 24
                            radius: 12
                            color: annotMouse.containsMouse ? root.hoverColor : root.cardColor
                            border.width: 1
                            border.color: root.borderColor
                            Behavior on color { ColorAnimation { duration: 110 } }

                            Rectangle {
                                x: 0
                                y: 12
                                width: 4
                                height: parent.height - 24
                                radius: 2
                                color: root.annotColor(modelData.color || "yellow")
                            }

                            Column {
                                id: annotCol
                                x: 16
                                y: 12
                                width: parent.width - 58
                                spacing: 7

                                Row {
                                    spacing: 8
                                    Rectangle {
                                        height: 20
                                        width: annotTypeText.implicitWidth + 14
                                        radius: 10
                                        color: root.alpha(root.annotColor(modelData.color || "yellow"), 0.16)
                                        Text {
                                            id: annotTypeText
                                            anchors.centerIn: parent
                                            text: modelData.typeLabel || qsTranslate("MoRead", "高亮")
                                            color: root.annotColor(modelData.color || "yellow")
                                            font.family: Theme.uiFont
                                            font.pixelSize: 10
                                            font.weight: Font.DemiBold
                                        }
                                    }
                                    Text {
                                        text: modelData.location || ""
                                        color: root.faintText
                                        font.family: Theme.uiFont
                                        font.pixelSize: 11
                                        anchors.verticalCenter: parent.verticalCenter
                                    }
                                }

                                Text {
                                    width: parent.width
                                    visible: (modelData.text || "").length > 0
                                    text: "“" + (modelData.text || "") + "”"
                                    textFormat: Text.PlainText
                                    color: root.tc.text
                                    font.family: Theme.displayFont
                                    font.pixelSize: 14
                                    lineHeight: 1.4
                                    wrapMode: Text.Wrap
                                    maximumLineCount: 3
                                    elide: Text.ElideRight
                                }

                                Row {
                                    visible: modelData.hasNote === true
                                    spacing: 6
                                    Icon {
                                        name: "corner_down_right"
                                        size: 14
                                        color: root.tc.accent
                                        anchors.verticalCenter: parent.verticalCenter
                                    }
                                    Text {
                                        width: parent.parent.width - 22
                                        text: modelData.note || ""
                                        textFormat: Text.PlainText
                                        color: root.tc.text
                                        font.family: Theme.uiFont
                                        font.pixelSize: 12
                                        lineHeight: 1.45
                                        wrapMode: Text.Wrap
                                        maximumLineCount: 4
                                        elide: Text.ElideRight
                                    }
                                }
                            }

                            MouseArea {
                                id: annotMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    root.engine.goToAnnotation(modelData.id)
                                    root.closeRequested()
                                }
                            }

                            Column {
                                anchors.right: parent.right
                                anchors.rightMargin: 6
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 2
                                IconButton {
                                    icon: "type"
                                    objectName: "editAnnotation_" + modelData.id
                                    buttonSize: 30
                                    iconSize: 15
                                    iconColor: root.tc.muted
                                    hoverBg: root.hoverColor
                                    tooltip: qsTranslate("MoRead", "编辑笔记")
                                    onClicked: root.noteEditRequested(modelData.id, modelData.note || "",
                                                                      modelData.color || "yellow",
                                                                      modelData.text || "", modelData.location || "")
                                }
                                IconButton {
                                    icon: "trash"
                                    buttonSize: 30
                                    iconSize: 15
                                    iconColor: root.tc.muted
                                    hoverBg: root.hoverColor
                                    danger: true
                                    tooltip: qsTranslate("MoRead", "删除标注")
                                    objectName: "deleteAnnotation_" + modelData.id
                                    onClicked: root.annotationDeleteRequested(modelData.id)
                                }
                            }
                        }

                        ScrollBar.vertical: ScrollBar {
                            id: annotBar
                            policy: ScrollBar.AsNeeded
                            width: 8
                            contentItem: Rectangle {
                                implicitWidth: 5
                                radius: 2.5
                                color: root.tc.muted
                                opacity: annotBar.active ? 0.6 : 0.25
                            }
                        }
                    }

                    Item {
                        visible: !root.engine || root.engine.annotations.length === 0
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Column {
                            anchors.centerIn: parent
                            width: parent.width - 30
                            spacing: 10
                            Icon {
                                anchors.horizontalCenter: parent.horizontalCenter
                                name: "highlighter"
                                size: 34
                                color: root.faintText
                            }
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: qsTranslate("MoRead", "还没有标注")
                                color: root.tc.text
                                font.family: Theme.uiFont
                                font.pixelSize: 14
                                font.weight: Font.DemiBold
                            }
                            Text {
                                width: parent.width
                                horizontalAlignment: Text.AlignHCenter
                                text: qsTranslate("MoRead", "在正文中按住鼠标拖动选择文字，松开后即可高亮、划线、写笔记或复制；PDF 还支持文字级划选（按住 Shift 拖动则框选页面区域）。点击顶栏的羽毛图标开启画笔，可在页面上自由手绘。")
                                color: root.faintText
                                font.family: Theme.uiFont
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                                lineHeight: 1.5
                            }
                        }
                    }
                }
            }

            // =============================== Settings ===============================
            Flickable {
                id: settingsFlick
                objectName: "settingsList"
                anchors.fill: parent
                visible: root.panel === "settings"
                clip: true
                contentWidth: width
                contentHeight: settingsCol.implicitHeight + 28
                boundsBehavior: Flickable.StopAtBounds
                flickableDirection: Flickable.VerticalFlick

                Column {
                    id: settingsCol
                    x: 4
                    y: 6
                    width: settingsFlick.width - 16
                    spacing: 0

                    // ---- PDF options ----
                    Text {
                        visible: root.engine && root.engine.fixedLayout
                        text: qsTranslate("MoRead", "版面与图像")
                        color: root.tc.text
                        font.family: Theme.uiFont
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                    }
                    Item { width: 1; height: 8; visible: root.engine && root.engine.fixedLayout }
                    Row {
                        visible: root.engine && root.engine.fixedLayout
                        width: parent.width
                        spacing: 8
                        Repeater {
                            model: [
                                { "key": "fitWidth", "label": qsTranslate("MoRead", "适合宽度") },
                                { "key": "fitHeight", "label": qsTranslate("MoRead", "适合高度") },
                                { "key": "fitPage", "label": qsTranslate("MoRead", "适合整页") }
                            ]
                            delegate: Rectangle {
                                objectName: "fixed_" + modelData.key
                                readonly property bool selected: root.engine ? (modelData.key === "fitWidth" ? root.engine.fitWidth
                                                                                 : (modelData.key === "fitHeight" ? root.engine.fitHeight
                                                                                 : (!root.engine.fitWidth && !root.engine.fitHeight && root.engine.zoomPercent === 100))) : false
                                width: (settingsCol.width - 16) / 3
                                height: 36
                                radius: 10
                                color: selected ? root.tc.accent : (pdfOptMouse.containsMouse ? root.hoverColor : "transparent")
                                border.width: 1
                                border.color: selected ? root.tc.accent : root.borderColor
                                Text {
                                    anchors.centerIn: parent
                                    text: modelData.label
                                    color: selected ? "#FBF6EA" : root.tc.text
                                    font.family: Theme.uiFont
                                    font.pixelSize: 12
                                    font.weight: selected ? Font.DemiBold : Font.Normal
                                }
                                MouseArea {
                                    id: pdfOptMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        if (modelData.key === "fitWidth") root.engine.setFitWidth(!root.engine.fitWidth)
                                        else if (modelData.key === "fitHeight") root.engine.setFitHeight(!root.engine.fitHeight)
                                        else root.engine.fitPage()
                                    }
                                }
                            }
                        }
                    }
                    Item { width: 1; height: 10; visible: root.engine && root.engine.fixedLayout }
                    Column {
                        visible: root.engine && root.engine.fixedLayout && root.engine.formatLabel === "PDF"
                        width: parent.width
                        spacing: 12
                        Repeater {
                            model: [
                                { "key": "crop", "label": qsTranslate("MoRead", "自动裁白边"), "hint": qsTranslate("MoRead", "裁掉页面四周的空白区域") },
                                { "key": "dark", "label": qsTranslate("MoRead", "PDF 深色阅读"), "hint": qsTranslate("MoRead", "反转页面颜色，减轻夜间阅读时的眩光") }
                            ]
                            delegate: Row {
                                width: settingsCol.width
                                spacing: 10
                                Column {
                                    width: parent.width - 56
                                    spacing: 2
                                    Text {
                                        text: modelData.label
                                        color: root.tc.text
                                        font { family: Theme.uiFont; pixelSize: 13; weight: Font.Medium }
                                    }
                                    Text {
                                        width: parent.width
                                        text: modelData.hint
                                        color: root.faintText
                                        font { family: Theme.uiFont; pixelSize: 12 }
                                        wrapMode: Text.Wrap
                                    }
                                }
                                ToggleSwitch {
                                    objectName: "fixed_" + modelData.key
                                    anchors.verticalCenter: parent.verticalCenter
                                    checked: root.engine && (modelData.key === "crop" ? root.engine.cropMargins : root.engine.pdfDark)
                                    activeColor: root.tc.accent
                                    offColor: root.borderColor
                                    knobColor: root.cardColor
                                    onToggled: {
                                        if (modelData.key === "crop") root.engine.setCropMargins(!root.engine.cropMargins)
                                        else root.engine.setPdfDark(!root.engine.pdfDark)
                                    }
                                }
                            }
                        }
                    }
                    Item { width: 1; height: 24; visible: root.engine && root.engine.fixedLayout }

                    // ---- Theme ----
                    Text {
                        text: qsTranslate("MoRead", "阅读主题")
                        color: root.tc.text
                        font.family: Theme.uiFont
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                    }
                    Item { width: 1; height: 12 }
                    Grid {
                        columns: 3
                        columnSpacing: 10
                        rowSpacing: 12
                        width: parent.width
                        Repeater {
                            model: root.engine ? root.engine.themeList : []
                            delegate: Item {
                                id: themeCell
                                readonly property bool selected: root.engine && root.engine.theme === modelData.id
                                width: (settingsCol.width - 20) / 3
                                height: 82
                                Rectangle {
                                    id: swatch
                                    width: parent.width
                                    height: 56
                                    radius: 11
                                    color: modelData.paper
                                    border.width: themeCell.selected ? 2.4 : 1
                                    border.color: themeCell.selected ? root.tc.accent : (modelData.dark ? "#55FFFFFF" : "#301F1A12")
                                    Behavior on border.width { NumberAnimation { duration: 110 } }
                                    Text {
                                        anchors.centerIn: parent
                                        text: qsTranslate("MoRead", "文")
                                        color: modelData.text
                                        font.family: Theme.displayFont
                                        font.pixelSize: 24
                                        font.weight: Font.DemiBold
                                    }
                                    Rectangle {
                                        visible: themeCell.selected
                                        anchors.right: parent.right
                                        anchors.bottom: parent.bottom
                                        anchors.margins: 5
                                        width: 18
                                        height: 18
                                        radius: 9
                                        color: root.tc.accent
                                        Icon { anchors.centerIn: parent; name: "check"; size: 11; color: "#FBF6EA"; strokeWidth: 2.4 }
                                    }
                                }
                                Text {
                                    anchors.top: swatch.bottom
                                    anchors.topMargin: 5
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    text: modelData.name
                                    color: themeCell.selected ? root.tc.text : root.tc.muted
                                    font.family: Theme.uiFont
                                    font.pixelSize: 12
                                    font.weight: themeCell.selected ? Font.DemiBold : Font.Normal
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: root.engine.setTheme(modelData.id)
                                }
                            }
                        }
                    }

                    Item { width: 1; height: 22 }

                    Column {
                        objectName: "reflowTypography"
                        width: parent.width
                        visible: root.engine && !root.engine.fixedLayout
                        // ---- Font family ----
                        Text {
                            text: qsTranslate("MoRead", "正文字体")
                            color: root.tc.text
                            font.family: Theme.uiFont
                            font.pixelSize: 14
                            font.weight: Font.DemiBold
                        }
                        Item { width: 1; height: 12 }
                        Row {
                            width: parent.width
                            spacing: 9
                            Repeater {
                                model: [
                                    { "key": "serif", "label": qsTranslate("MoRead", "宋体"), "family": "STSong" },
                                    { "key": "sans", "label": qsTranslate("MoRead", "黑体"), "family": "Microsoft YaHei UI" },
                                    { "key": "kai", "label": qsTranslate("MoRead", "楷体"), "family": "KaiTi" },
                                    { "key": "system", "label": qsTranslate("MoRead", "系统"), "family": "Microsoft YaHei UI" }
                                ]
                                delegate: Rectangle {
                                    id: fontCell
                                    readonly property bool selected: root.engine && root.engine.fontChoice === modelData.key
                                    width: (settingsCol.width - 27) / 4
                                    height: 58
                                    radius: 11
                                    color: selected ? root.tc.accent : (fontMouse.containsMouse ? root.hoverColor : root.cardColor)
                                    border.width: selected ? 0 : 1
                                    border.color: root.borderColor
                                    Behavior on color { ColorAnimation { duration: 120 } }

                                    Column {
                                        anchors.centerIn: parent
                                        spacing: 1
                                        Text {
                                            anchors.horizontalCenter: parent.horizontalCenter
                                            text: qsTranslate("MoRead", "字")
                                            color: fontCell.selected ? "#FBF6EA" : root.tc.text
                                            font.family: modelData.family
                                            font.pixelSize: 20
                                        }
                                        Text {
                                            anchors.horizontalCenter: parent.horizontalCenter
                                            text: modelData.label
                                            color: fontCell.selected ? "#DCE8E1" : root.tc.muted
                                            font.family: Theme.uiFont
                                            font.pixelSize: 11
                                        }
                                    }
                                    MouseArea {
                                        id: fontMouse
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: root.engine.setFontChoice(modelData.key)
                                    }
                                }
                            }
                        }

                        Item { width: 1; height: 22 }

                        // ---- Font size ----
                        Row {
                            width: parent.width
                            Text {
                                text: qsTranslate("MoRead", "字号")
                                color: root.tc.text
                                font.family: Theme.uiFont
                                font.pixelSize: 14
                                font.weight: Font.DemiBold
                            }
                            Item { width: parent.width - 150; height: 1 }
                            Text {
                                text: Math.round(fontSizeSlider.value) + " px"
                                color: root.tc.accent
                                font.family: Theme.uiFont
                                font.pixelSize: 12
                                font.weight: Font.DemiBold
                            }
                        }
                        Item { width: 1; height: 6 }
                        Row {
                            width: parent.width
                            spacing: 6
                            IconButton {
                                icon: "minus"
                                buttonSize: 34
                                iconSize: 16
                                iconColor: root.tc.text
                                hoverBg: root.hoverColor
                                anchors.verticalCenter: parent.verticalCenter
                                onClicked: root.engine.setFontSize(root.engine.fontSize - 1)
                            }
                            AppSlider {
                                id: fontSizeSlider
                                width: parent.width - 80
                                anchors.verticalCenter: parent.verticalCenter
                                from: 14
                                to: 32
                                stepSize: 1
                                accentColor: root.tc.accent
                                trackColor: root.borderColor
                                thumbColor: root.cardColor
                                thumbBorder: root.tc.accent
                                onPressedChanged: { if (!pressed) root.engine.setFontSize(Math.round(value)) }
                            }
                            IconButton {
                                icon: "plus"
                                buttonSize: 34
                                iconSize: 16
                                iconColor: root.tc.text
                                hoverBg: root.hoverColor
                                anchors.verticalCenter: parent.verticalCenter
                                onClicked: root.engine.setFontSize(root.engine.fontSize + 1)
                            }
                        }
                        Binding { target: fontSizeSlider; property: "value"; value: root.engine ? root.engine.fontSize : 19; when: !fontSizeSlider.pressed }

                        Item { width: 1; height: 18 }

                        // ---- Line height ----
                        Row {
                            width: parent.width
                            Text {
                                text: qsTranslate("MoRead", "行间距")
                                color: root.tc.text
                                font.family: Theme.uiFont
                                font.pixelSize: 14
                                font.weight: Font.DemiBold
                            }
                            Item { width: parent.width - 150; height: 1 }
                            Text {
                                text: lineHeightSlider.value.toFixed(2)
                                color: root.tc.accent
                                font.family: Theme.uiFont
                                font.pixelSize: 12
                                font.weight: Font.DemiBold
                            }
                        }
                        Item { width: 1; height: 4 }
                        AppSlider {
                            id: lineHeightSlider
                            width: parent.width - 12
                            from: 1.25
                            to: 2.20
                            stepSize: 0.05
                            accentColor: root.tc.accent
                            trackColor: root.borderColor
                            thumbColor: root.cardColor
                            thumbBorder: root.tc.accent
                            onPressedChanged: { if (!pressed) root.engine.setLineHeight(value) }
                        }
                        Binding { target: lineHeightSlider; property: "value"; value: root.engine ? root.engine.lineHeight : 1.72; when: !lineHeightSlider.pressed }

                        Item { width: 1; height: 18 }

                        // ---- Margins ----
                        Text {
                            text: qsTranslate("MoRead", "页边距")
                            color: root.tc.text
                            font.family: Theme.uiFont
                            font.pixelSize: 14
                            font.weight: Font.DemiBold
                        }
                        Item { width: 1; height: 10 }
                        Row {
                            width: parent.width
                            spacing: 8
                            Repeater {
                                model: [qsTranslate("MoRead", "窄"), qsTranslate("MoRead", "适中"), qsTranslate("MoRead", "宽")]
                                delegate: Rectangle {
                                    readonly property bool selected: root.engine && root.engine.marginLevel === index
                                    width: (settingsCol.width - 16) / 3
                                    height: 36
                                    radius: 10
                                    color: selected ? root.accentTint : (marginMouse.containsMouse ? root.hoverColor : "transparent")
                                    border.width: 1
                                    border.color: selected ? root.accentBorder : root.borderColor
                                    Text {
                                        anchors.centerIn: parent
                                        text: modelData
                                        color: selected ? root.tc.accent : root.tc.text
                                        font.family: Theme.uiFont
                                        font.pixelSize: 12
                                        font.weight: selected ? Font.DemiBold : Font.Normal
                                    }
                                    MouseArea {
                                        id: marginMouse
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: root.engine.setMarginLevel(index)
                                    }
                                }
                            }
                        }

                        Item { width: 1; height: 22 }
                    }

                    // ---- Layout switches ----
                    Text {
                        text: qsTranslate("MoRead", "页面与动效")
                        color: root.tc.text
                        font.family: Theme.uiFont
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                    }
                    Item { width: 1; height: 8 }

                    Row {
                        visible: !!root.engine
                        width: parent.width
                        spacing: 10
                        height: 42
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - 56
                            text: qsTranslate("MoRead", "从右向左翻页")
                            color: root.tc.text
                            font { family: Theme.uiFont; pixelSize: 13; weight: Font.Medium }
                        }
                        ToggleSwitch {
                            objectName: "rtlPagesSwitch"
                            anchors.verticalCenter: parent.verticalCenter
                            checked: !!root.engine && root.engine.rightToLeftPages
                            activeColor: root.tc.accent
                            offColor: root.borderColor
                            knobColor: root.cardColor
                            onToggled: root.engine.setRightToLeftPages(!root.engine.rightToLeftPages)
                        }
                    }
                    Row {
                        visible: !!root.engine && root.engine.comic
                        width: parent.width
                        spacing: 10
                        height: 42
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - 56
                            text: qsTranslate("MoRead", "长图模式")
                            color: root.tc.text
                            font { family: Theme.uiFont; pixelSize: 13; weight: Font.Medium }
                        }
                        ToggleSwitch {
                            objectName: "stripSwitch"
                            anchors.verticalCenter: parent.verticalCenter
                            checked: !!root.engine && root.engine.stripMode
                            activeColor: root.tc.accent
                            offColor: root.borderColor
                            knobColor: root.cardColor
                            onToggled: root.engine.setStripMode(!root.engine.stripMode)
                        }
                    }
                    Row {
                        width: parent.width
                        spacing: 10
                        Column {
                            width: parent.width - 56
                            spacing: 2
                            Text {
                                text: qsTranslate("MoRead", "双页排版")
                                color: root.tc.text
                                font.family: Theme.uiFont
                                font.pixelSize: 13
                                font.weight: Font.Medium
                            }
                            Text {
                                width: parent.width
                                text: root.engine && root.engine.stripMode ? qsTranslate("MoRead", "切换双页将退出长图模式") : root.engine && root.engine.dualPage && !root.engine.activeDual
                                      ? qsTranslate("MoRead", "当前窗口较窄，拉宽窗口后将自动并排显示两页")
                                      : qsTranslate("MoRead", "宽屏时像摊开的书一样并排显示两页")
                                color: root.faintText
                                font.family: Theme.uiFont
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                            }
                        }
                        ToggleSwitch {
                            anchors.verticalCenter: parent.verticalCenter
                            checked: root.engine ? root.engine.dualPage && !root.engine.stripMode : false
                            activeColor: root.tc.accent
                            offColor: root.borderColor
                            knobColor: root.cardColor
                            onToggled: root.engine.setDualPage(root.engine.stripMode || !root.engine.dualPage)
                        }
                    }

                    Item { width: 1; height: 14 }

                    Row {
                        width: parent.width
                        spacing: 10
                        Column {
                            width: parent.width - 56
                            spacing: 2
                            Text {
                                text: qsTranslate("MoRead", "翻页动画")
                                color: root.tc.text
                                font.family: Theme.uiFont
                                font.pixelSize: 13
                                font.weight: Font.Medium
                            }
                            Text {
                                width: parent.width
                                text: qsTranslate("MoRead", "翻页时使用柔和的滑动过渡")
                                color: root.faintText
                                font.family: Theme.uiFont
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                            }
                        }
                        ToggleSwitch {
                            anchors.verticalCenter: parent.verticalCenter
                            checked: root.engine ? root.engine.pageAnimation : true
                            activeColor: root.tc.accent
                            offColor: root.borderColor
                            knobColor: root.cardColor
                            onToggled: root.engine.setPageAnimation(!root.engine.pageAnimation)
                        }
                    }

                    Item { width: 1; height: 14 }

                    Row {
                        width: parent.width
                        spacing: 10
                        Column {
                            width: parent.width - 56
                            spacing: 2
                            Text {
                                text: qsTranslate("MoRead", "连续滚动")
                                color: root.tc.text
                                font.family: Theme.uiFont
                                font.pixelSize: 13
                                font.weight: Font.Medium
                            }
                            Text {
                                width: parent.width
                                text: qsTranslate("MoRead", "空格和翻页键按屏滚动，保留少量上文。滚轮始终可用。")
                                color: root.faintText
                                font.family: Theme.uiFont
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                            }
                        }
                        ToggleSwitch {
                            anchors.verticalCenter: parent.verticalCenter
                            checked: root.engine ? root.engine.continuous : false
                            activeColor: root.tc.accent
                            offColor: root.borderColor
                            knobColor: root.cardColor
                            onToggled: root.engine.setContinuous(!root.engine.continuous)
                        }
                    }

                    Column {
                        width: parent.width
                        visible: !!root.engine && root.engine.bookFontsOffered
                        spacing: 6
                        Text {
                            width: parent.width
                            wrapMode: Text.Wrap
                            color: root.tc.muted
                            font { family: Theme.uiFont; pixelSize: 12 }
                            text: qsTranslate("MoRead", "启用后，主进程会加载这本书的字体。请仅对可信文件使用，关闭本书后授权失效。")
                        }
                        PillButton {
                            objectName: "trustCurrentBookFonts"
                            compact: true
                            text: qsTranslate("MoRead", "信任本书并加载字体")
                            onClicked: if (!root.engine.allowCurrentBookFonts())
                                root.toast(qsTranslate("MoRead", "未能启用书内字体"), "info")
                        }
                    }
                    Column {
                        width: parent.width
                        visible: !!root.engine && root.engine.publication.supported
                        spacing: 8
                        PillButton {
                            objectName: "publisherLayout"
                            compact: true
                            text: qsTranslate("MoRead", "EPUB 原书排版 · CSS")
                            onClicked: root.publicationRequested()
                        }
                        Text {
                            width: parent.width
                            wrapMode: Text.Wrap
                            color: root.tc.muted
                            font { family: Theme.uiFont; pixelSize: 12 }
                            text: qsTranslate("MoRead", "在阅读页查看原书样式。正文位置能准确对应时自动同步。分栏或窄窗口会单独打开。")
                        }
                    }
                    Column {
                        width: parent.width
                        visible: root.engine && !root.engine.fixedLayout
                        spacing: 9
                        Item { width: 1; height: 7 }
                        Text {
                            text: qsTranslate("MoRead", "书写方向")
                            color: root.tc.text
                            font { family: Theme.uiFont; pixelSize: 14; weight: Font.DemiBold }
                        }
                        Row {
                            spacing: 5
                            Repeater {
                                model: [{id:"auto", label:qsTranslate("MoRead", "跟随原书")}, {id:"horizontal", label:qsTranslate("MoRead", "横排")},
                                        {id:"vertical", label:qsTranslate("MoRead", "竖排右起")}, {id:"vertical-lr", label:qsTranslate("MoRead", "竖排左起")}]
                                delegate: Rectangle {
                                    width: (settingsCol.width - 15) / 4
                                    height: 34
                                    radius: 9
                                    readonly property bool chosen: root.engine && root.engine.writingMode === modelData.id
                                    color: chosen ? root.tc.accent : root.cardColor
                                    activeFocusOnTab: true
                                    border.color: activeFocus ? Theme.gold : root.borderColor
                                    border.width: chosen && !activeFocus ? 0 : 1
                                    Accessible.role: Accessible.RadioButton
                                    Accessible.checked: chosen
                                    Accessible.name: modelData.label
                                    Accessible.onPressAction: root.engine.setWritingMode(modelData.id)
                                    Keys.onReturnPressed: root.engine.setWritingMode(modelData.id)
                                    Text {
                                        anchors.centerIn: parent
                                        text: modelData.label
                                        color: parent.chosen ? root.tc.paper : root.tc.text
                                        font { family: Theme.uiFont; pixelSize: 12 }
                                    }
                                    MouseArea {
                                        objectName: "writing_" + modelData.id
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: root.engine.setWritingMode(modelData.id)
                                    }
                                }
                            }
                        }
                        Text {
                            width: parent.width
                            wrapMode: Text.Wrap
                            text: qsTranslate("MoRead", "竖排可选择从左或从右起列。含表格的章节保留横排。")
                            color: root.tc.muted
                            font { family: Theme.uiFont; pixelSize: 11 }
                        }
                        Text {
                            text: qsTranslate("MoRead", "本书自定义 CSS")
                            color: root.tc.text
                            font { family: Theme.uiFont; pixelSize: 14; weight: Font.DemiBold }
                        }
                        ScrollView {
                            width: parent.width
                            height: 100
                            clip: true
                            background: Rectangle { radius: 8; color: root.cardColor; border.color: root.borderColor }
                            TextArea {
                                id: cssBox
                                objectName: "bookStyleEditor"
                                color: root.tc.text
                                placeholderText: "p { text-indent: 0; }\nh2 { color: #38745b; }"
                                placeholderTextColor: root.tc.muted
                                text: root.engine ? root.engine.customCss : ""
                                textFormat: TextEdit.PlainText
                                selectByMouse: true
                                wrapMode: Text.Wrap
                                padding: 9
                                Accessible.name: qsTranslate("MoRead", "本书 CSS")
                                font { family: "Consolas"; pixelSize: 13 }
                            }
                        }
                        Row {
                            spacing: 8
                            PillButton {
                                compact: true
                                text: qsTranslate("MoRead", "应用样式")
                                objectName: "applyBookStyle"
                                onClicked: root.engine.setCustomCss(cssBox.text)
                            }
                            PillButton {
                                compact: true
                                primary: false
                                outline: true
                                text: qsTranslate("MoRead", "恢复默认")
                                onClicked: { cssBox.text = ""; root.engine.setCustomCss("") }
                            }
                        }
                    }

                    Column {
                        objectName: "importedFonts"
                        width: parent.width
                        visible: root.engine && !root.engine.fixedLayout
                        // ---- Custom fonts ----
                        Item { width: 1; height: 22 }
                        Row {
                            width: parent.width
                            Text {
                                text: qsTranslate("MoRead", "自定义字体")
                                color: root.tc.text
                                font.family: Theme.uiFont
                                font.pixelSize: 14
                                font.weight: Font.DemiBold
                            }
                            Item { width: parent.width - 190; height: 1 }
                            Rectangle {
                                width: 86
                                height: 28
                                radius: 14
                                color: importFontMouse.containsMouse ? root.hoverColor : "transparent"
                                border.width: 1
                                border.color: root.borderColor
                                Text {
                                    anchors.centerIn: parent
                                    text: qsTranslate("MoRead", "导入字体")
                                    color: root.tc.accent
                                    font.family: Theme.uiFont
                                    font.pixelSize: 12
                                    font.weight: Font.DemiBold
                                }
                                MouseArea {
                                    id: importFontMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: fontDialog.open()
                                }
                            }
                        }
                        Item { width: 1; height: 8 }
                        Text {
                            visible: !root.engine || root.engine.customFonts.length === 0
                            width: parent.width
                            text: qsTranslate("MoRead", "支持导入 .ttf / .otf / .ttc 字体文件，导入后会出现在下方列表")
                            color: root.faintText
                            font.family: Theme.uiFont
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }
                        Flow {
                            width: parent.width
                            spacing: 8
                            Repeater {
                                model: root.engine ? root.engine.customFonts : []
                                delegate: Rectangle {
                                    readonly property bool selected: root.engine && root.engine.fontChoice === modelData.family
                                    width: Math.min(settingsCol.width - 8, customFontText.implicitWidth + 28)
                                    height: 34
                                    radius: 10
                                    color: selected ? root.tc.accent : (selfontMouse.containsMouse ? root.hoverColor : "transparent")
                                    border.width: 1
                                    border.color: selected ? root.tc.accent : root.borderColor
                                    Text {
                                        id: customFontText
                                        anchors.centerIn: parent
                                        text: modelData.family
                                        color: selected ? "#FBF6EA" : root.tc.text
                                        font.family: modelData.family
                                        font.pixelSize: 13
                                        elide: Text.ElideRight
                                        width: Math.min(implicitWidth, settingsCol.width - 40)
                                    }
                                    MouseArea {
                                        id: selfontMouse
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: root.engine.setFontChoice(modelData.family)
                                    }
                                }
                            }
                        }
                    }

                    // ---- Annotation export ----
                    Item { width: 1; height: 22 }
                    Text {
                        text: qsTranslate("MoRead", "导出笔记、边注和书签")
                        color: root.tc.text
                        font.family: Theme.uiFont
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                    }
                    Item { width: 1; height: 8 }
                    Row {
                        width: parent.width
                        spacing: 8
                        Repeater {
                            model: [
                                { "key": "md", "label": qsTranslate("MoRead", "导出 Markdown") },
                                { "key": "json", "label": qsTranslate("MoRead", "导出 JSON") }
                            ]
                            delegate: Rectangle {
                                width: (settingsCol.width - 8) / 2
                                height: 38
                                radius: 10
                                color: expMouse.containsMouse ? root.hoverColor : "transparent"
                                border.width: 1
                                border.color: root.borderColor
                                Row {
                                    anchors.centerIn: parent
                                    spacing: 6
                                    Icon { name: "file_text"; size: 15; color: root.tc.text; anchors.verticalCenter: parent.verticalCenter }
                                    Text {
                                        text: modelData.label
                                        color: root.tc.text
                                        font.family: Theme.uiFont
                                        font.pixelSize: 12
                                        font.weight: Font.DemiBold
                                        anchors.verticalCenter: parent.verticalCenter
                                    }
                                }
                                MouseArea {
                                    id: expMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: root.engine.exportAnnotations(modelData.key)
                                }
                            }
                        }
                    }

                    Item { width: 1; height: 22 }
                    PillButton {
                        compact: true
                        text: qsTranslate("MoRead", "应用设置 · 侧栏、翻译与缓存")
                        icon: "settings_2"
                        onClicked: root.settingsRequested()
                    }
                    // ---- Custom shortcuts ----
                    Item { width: 1; height: 22 }
                    Row {
                        width: parent.width
                        Text {
                            text: qsTranslate("MoRead", "自定义快捷键")
                            color: root.tc.text
                            font.family: Theme.uiFont
                            font.pixelSize: 14
                            font.weight: Font.DemiBold
                        }
                        Item { width: parent.width - 300; height: 1 }
                        Text {
                            text: qsTranslate("MoRead", "输入按键序列后回车保存")
                            color: root.faintText
                            font.family: Theme.uiFont
                            font.pixelSize: 11
                        }
                    }
                    Item { width: 1; height: 10 }
                    Repeater {
                        model: root.engine ? root.engine.shortcutList : []
                        delegate: Item {
                            width: settingsCol.width
                            height: 42
                            Text {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: modelData.label
                                color: root.tc.text
                                font.family: Theme.uiFont
                                font.pixelSize: 12
                            }
                            Rectangle {
                                anchors.right: parent.right
                                width: 138
                                height: 30
                                radius: 8
                                color: root.cardColor
                                border.width: 1
                                border.color: keyField.activeFocus ? root.tc.accent : root.borderColor
                                TextInput {
                                    id: keyField
                                    anchors.fill: parent
                                    anchors.leftMargin: 10
                                    anchors.rightMargin: 10
                                    verticalAlignment: TextInput.AlignVCenter
                                    horizontalAlignment: TextInput.AlignHCenter
                                    text: modelData.sequence
                                    color: root.tc.text
                                    font.family: Theme.uiFont
                                    font.pixelSize: 12
                                    selectByMouse: true
                                    onEditingFinished: {
                                        if (text !== modelData.sequence && !root.engine.setShortcut(modelData.action, text))
                                            text = modelData.sequence
                                    }
                                }
                            }
                        }
                    }

                    Item { width: 1; height: 26 }

                    Rectangle {
                        width: parent.width
                        height: 40
                        radius: 20
                        color: resetMouse.containsMouse ? root.hoverColor : "transparent"
                        border.width: 1
                        border.color: root.borderColor
                        Row {
                            anchors.centerIn: parent
                            spacing: 8
                            Icon { name: "rotate_ccw"; size: 16; color: root.tc.text; anchors.verticalCenter: parent.verticalCenter }
                            Text {
                                text: qsTranslate("MoRead", "恢复默认排版")
                                color: root.tc.text
                                font.family: Theme.uiFont
                                font.pixelSize: 13
                                font.weight: Font.DemiBold
                                anchors.verticalCenter: parent.verticalCenter
                            }
                        }
                        MouseArea {
                            id: resetMouse
                            objectName: "resetLayout"
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.engine.resetTypography()
                        }
                    }

                    Item { width: 1; height: 16 }

                    Text {
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        textFormat: Text.PlainText
                        text: (root.keyHints.prevPage || "Left").replace(/Left$/, "←") + " "
                              + (root.keyHints.nextPage || "Right").replace(/Right$/, "→")
                              + qsTranslate("MoRead", " 翻页  ·  ") + (root.keyHints.bookmark || "Ctrl+B")
                              + qsTranslate("MoRead", " 书签  ·  ") + (root.keyHints.search || "Ctrl+F") + qsTranslate("MoRead", " 搜索  ·  F11 全屏")
                        color: root.faintText
                        font.family: Theme.uiFont
                        font.pixelSize: 11
                    }
                }

                ScrollBar.vertical: ScrollBar {
                    id: setBar
                    policy: ScrollBar.AsNeeded
                    width: 8
                    contentItem: Rectangle { implicitWidth: 5; radius: 2.5; color: root.tc.muted; opacity: setBar.active ? 0.6 : 0.25 }
                }
            }
        }
    }

    FileDialog {
        id: fontDialog
        title: qsTranslate("MoRead", "选择要导入的字体文件")
        fileMode: FileDialog.OpenFile
        nameFilters: [qsTranslate("MoRead", "字体文件 (*.ttf *.otf *.ttc)")]
        onAccepted: {
            if (root.engine)
                root.engine.importFontFile(selectedFile.toString().replace(/^file:\/\/\//, ""))
        }
    }

    component ToggleSwitch: Rectangle {
        id: sw
        property bool checked: false
        property color activeColor: "#1E4B3D"
        property color offColor: "#D8D0C0"
        property color knobColor: "#FFFFFF"
        signal toggled()
        width: 44
        height: 24
        radius: 12
        color: sw.checked ? sw.activeColor : sw.offColor
        Behavior on color { ColorAnimation { duration: 130 } }
        Rectangle {
            y: 3
            width: 18
            height: 18
            radius: 9
            color: sw.knobColor
            x: sw.checked ? sw.width - width - 3 : 3
            Behavior on x { NumberAnimation { duration: 150; easing.type: Easing.OutCubic } }
        }
        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: sw.toggled()
        }
    }
}
