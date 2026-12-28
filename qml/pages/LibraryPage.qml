import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import "../components"

Item {
    id: root
    objectName: "libraryPage"

    property var releaseBooks: (ids) => true
    signal openBookRequested(string bookId)
    signal studyJumpRequested(var entry)
    signal searchMatchRequested(string bookId, string query, int chapter)
    signal importRequested(var urls, bool linked, bool openFirst)
    signal checkUpdatesRequested()
    signal settingsRequested()
    signal inspectionRequested(string path)
    function openDictionary() { root.ftsOpen = false; study.open(2) }
    property bool updateOpen: false
    signal toast(string message, string iconName)

    property var pendingRemoveIds: []
    property string missingId: ""
    property string pendingRemoveTitle: ""
    property string editId: ""
    property bool canReconnectAssets: false
    property string organizeId: ""
    property bool ftsOpen: false
    property bool findingText: false
    onFtsOpenChanged: if (!ftsOpen) {
        ftsTimer.stop()
        findingText = false
        library.requestSearch("")
    }
    property var ftsResults: []
    property bool batchMode: false
    property var selectedIds: []
    readonly property int selectedCount: selectedIds.length
    readonly property bool dialogVisible: editDialog.visible || organizeDialog.visible || removeDialog.visible
                                          || restoreConfirm.visible || newCollectionDialog.visible || categoryDialog.visible
                                          || study.opened || catalogCenter.opened || moreMenu.visible || updateOpen
    CatalogCenter {
        id: catalogCenter
        releaseBooks: (ids) => root.releaseBooks(ids)
    }
    StudyCenter {
        id: study
        onJumpRequested: (entry) => root.studyJumpRequested(entry)
    }
    property var editTitle: null
    property var editAuthor: null
    property var editPublisher: null
    property var editIsbn: null
    property var editLanguage: null

    function toggleSelection(id) {
        ftsOpen = false
        batchMode = true
        var ids = selectedIds.slice()
        var i = ids.indexOf(id)
        if (i < 0) ids.push(id)
        else ids.splice(i, 1)
        selectedIds = ids
        root.forceActiveFocus()
    }

    function endSelection() {
        batchMode = false
        selectedIds = []
    }

    function confirmRemove(ids) {
        if (!ids || ids.length === 0) return
        pendingRemoveIds = ids.slice()
        pendingRemoveTitle = ids.length === 1 ? "《" + (library.getBook(ids[0]).title || "") + "》"
                                               : qsTranslate("MoRead", "已选择 ") + ids.length + qsTranslate("MoRead", " 本书")
        removeDialog.open()
    }

    function readBook(id) {
        var b = library.getBook(id)
        if (b.missing) {
            missingId = id
            missingDialog.title = qsTranslate("MoRead", "重新定位《") + b.title + qsTranslate("MoRead", "》的原文件")
            missingDialog.open()
        } else {
            root.openBookRequested(id)
        }
    }

    function localPath(url) {
        var s = url.toString()
        s = s.replace(/^file:\/\//, "")
        try { s = decodeURIComponent(s) } catch (e) {}
        if (/^\/[A-Za-z]:\//.test(s))
            s = s.substring(1)
        return s
    }

    function toggleFts() {
        ftsOpen = !ftsOpen
        if (ftsOpen) {
            runFts()
            Qt.callLater(function() { ftsInput.forceActiveFocus(); ftsInput.selectAll() })
        }
    }

    Connections {
        target: library
        function onFavoriteSaved(favorite) {
            root.toast(favorite ? qsTranslate("MoRead", "已加入收藏") : qsTranslate("MoRead", "已取消收藏"), "star")
        }
        function onIndexChanged() {
            if (root.ftsOpen) ftsTimer.restart()
        }
        function onSearchCompleted(query, entries) {
            if (!root.ftsOpen || query !== ftsInput.text.trim()) return
            root.ftsResults = entries
            root.findingText = false
        }
        function onLibraryChanged() {
            if (root.ftsOpen) ftsTimer.restart()
        }
    }

    function runFts() {
        var q = ftsInput.text.trim()
        ftsTimer.stop()
        findingText = q.length > 0
        if (!findingText) ftsResults = []
        library.requestSearch(q)
    }

    function createCollection() {
        var name = newCollectionInput.text.trim()
        if (!name.length || /[,，;；]/.test(name)) {
            root.toast(qsTranslate("MoRead", "请填写一个有效的分类名称"), "info")
            return
        }
        if (library.customCollections.indexOf(name) >= 0) {
            root.toast(qsTranslate("MoRead", "此分类已存在"), "info")
            return
        }
        if (!library.addCollection(name)) {
            root.toast(qsTranslate("MoRead", "分类名称不可用或保存失败"), "info")
            return
        }
        newCollectionDialog.close()
        newCollectionInput.text = ""
        root.toast(qsTranslate("MoRead", "已创建分类「") + name + "」", "layers")
    }

    function openEdit(id) {
        var b = library.getBook(id)
        editId = id
        canReconnectAssets = !b.linkMode && !b.missing && (b.format === "html" || b.format === "markdown")
        if (editTitle) editTitle.text = b.title || ""
        if (editAuthor) editAuthor.text = b.author || ""
        if (editPublisher) editPublisher.text = b.publisher || ""
        if (editIsbn) editIsbn.text = b.isbn || ""
        if (editLanguage) editLanguage.text = b.language || ""
        editDesc.text = b.description || ""
        editDialog.open()
    }

    function saveEdit() {
        if (editId.length === 0)
            return
        if (!editTitle || !editTitle.text.trim().length) {
            root.toast(qsTranslate("MoRead", "请填写书名"), "info")
            return
        }
        var ok = library.updateBookMeta(editId, {
            "title": editTitle ? editTitle.text : "",
            "author": editAuthor ? editAuthor.text : "",
            "publisher": editPublisher ? editPublisher.text : "",
            "isbn": editIsbn ? editIsbn.text : "",
            "language": editLanguage ? editLanguage.text : "",
            "description": editDesc.text
        })
        if (ok) editDialog.close()
        root.toast(ok ? qsTranslate("MoRead", "书籍信息已更新") : qsTranslate("MoRead", "保存失败"), ok ? "check" : "info")
    }

    function openOrganize(id) {
        var b = library.getBook(id)
        organizeId = id
        orgCollections.text = (b.collections || []).join("，")
        orgTags.text = (b.tags || []).join("，")
        organizeDialog.open()
    }

    function splitNames(s) {
        var out = []
        var parts = s.split(/[,，;；]/)
        for (var i = 0; i < parts.length; ++i) {
            var t = parts[i].trim()
            if (t.length > 0 && out.indexOf(t) < 0)
                out.push(t)
        }
        return out
    }

    function saveOrganize() {
        if (organizeId.length === 0)
            return
        var cols = splitNames(orgCollections.text)
        var tags = splitNames(orgTags.text)
        if (!library.organizeBook(organizeId, cols, tags)) {
            root.toast(qsTranslate("MoRead", "未能保存，请检查分类名称或书库权限"), "info")
            return
        }
        organizeDialog.close()
        root.toast(qsTranslate("MoRead", "分类与标签已更新"), "check")
    }

    readonly property var hero: library.heroBook && library.heroBook.id !== undefined ? library.heroBook : ({})
    readonly property bool compact: width < 1070
    readonly property bool hasHero: library.preferences.showContinue && height >= 690 && !batchMode && library.tagFilter.length === 0 && collection === "all" && formatFilter === "all"
                                        && library.searchQuery.length === 0 && library.totalCount > 0
                                        && hero.id !== undefined
    readonly property var collection: library.collection
    readonly property var formatFilter: library.formatFilter

    function openImportDialog() {
        importDialog.open()
    }

    function focusSearch() {
        ftsOpen = false
        searchInput.forceActiveFocus()
        searchInput.selectAll()
    }

    function resetFilters() {
        searchInput.text = ""
        library.setSearchQuery("")
        library.setFormatFilter("all")
        library.setTagFilter("")
        library.setCollection("all")
    }

    function headerTitle() {
        if (batchMode) return qsTranslate("MoRead", "批量管理")
        if (library.tagFilter.length) return qsTranslate("MoRead", "标签 · ") + library.tagFilter
        if (library.collection === "reading") return qsTranslate("MoRead", "正在读")
        if (library.collection === "finished") return qsTranslate("MoRead", "已读完")
        if (library.collection === "recent") return qsTranslate("MoRead", "最近阅读")
        if (library.collection === "favorites") return qsTranslate("MoRead", "我的收藏")
        return library.collection === "all" ? qsTranslate("MoRead", "我的书架") : library.collection
    }

    function headerEyebrow() {
        if (library.collection === "reading") return qsTranslate("MoRead", "READING  ·  正在读")
        if (library.collection === "finished") return qsTranslate("MoRead", "FINISHED  ·  已读完")
        if (library.collection === "recent") return qsTranslate("MoRead", "RECENT  ·  最近阅读")
        if (library.collection === "favorites") return qsTranslate("MoRead", "FAVORITES  ·  我的收藏")
        return qsTranslate("MoRead", "LIBRARY  ·  我的书架")
    }

    function headerSubtitle() {
        if (batchMode) return qsTranslate("MoRead", "已选择 %1 本，共 %2 本").arg(selectedCount).arg(library.count)
        if (library.tagFilter.length || ["all", "recent", "favorites"].indexOf(library.collection) < 0)
            return qsTranslate("MoRead", "筛选出 ") + library.count + qsTranslate("MoRead", " 本书 · 点击「全部书籍」清除筛选")
        if (library.collection === "recent")
            return qsTranslate("MoRead", "共 %1 本已翻开的书，继续上次的旅程").arg(library.count)
        if (library.collection === "favorites")
            return qsTranslate("MoRead", "共 %1 本心动收藏").arg(library.count)
        if (Theme.english && header.width < 700)
            return library.count === 1 ? qsTranslate("MoRead", "1 本书") : qsTranslate("MoRead", "%1 本书").arg(library.count)
        var stats = library.readingStatsText
        return qsTranslate("MoRead", "共 %1 本藏书，在读 %2 本，已读完 %3 本").arg(library.count).arg(library.readingCount).arg(library.finishedCount)
               + (stats ? " · " + stats : "")
    }

    function emptyTitle() {
        if (library.loadError) return qsTranslate("MoRead", "书库未能加载")
        if (library.totalCount === 0) return qsTranslate("MoRead", "书架还空着")
        if (library.collection === "favorites" && library.searchQuery.length === 0 && library.formatFilter === "all")
            return qsTranslate("MoRead", "还没有收藏的书")
        if (library.collection === "recent" && library.searchQuery.length === 0 && library.formatFilter === "all")
            return qsTranslate("MoRead", "还没有阅读记录")
        return qsTranslate("MoRead", "没有找到相关的书")
    }

    function emptyDescription() {
        if (library.loadError) return library.loadError
        if (library.totalCount === 0)
            return qsTranslate("MoRead", "拖入电子书、论文、文档或漫画，也可以从文件夹导入。支持 EPUB、PDF、TXT、Kindle、DOCX、Markdown、DjVu、XPS、CHM、CBZ、CBR、CB7 等格式。")
        if (library.collection === "favorites" && library.searchQuery.length === 0 && library.formatFilter === "all")
            return qsTranslate("MoRead", "在书籍卡片上点亮星标，喜欢的故事会一直留在这里。")
        if (library.collection === "recent" && library.searchQuery.length === 0 && library.formatFilter === "all")
            return qsTranslate("MoRead", "打开一本书，你的阅读进度会自动保存在这里。")
        return qsTranslate("MoRead", "换一个关键词，或者清除筛选条件再试试。")
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.bg
    }

    Sidebar {
        id: sidebar
        width: library.preferences.compactShelf ? 69 : (root.compact ? 184 : 226)
        onSettingsRequested: root.settingsRequested()
        onDictionaryRequested: root.openDictionary()
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        collection: library.collection
        formatFilter: library.formatFilter
        allCount: library.totalCount
        recentCount: library.readingCount + library.finishedCount
        favoriteCount: library.favoritesCount
        readingCount: library.readingCount
        finishedCount: library.finishedCount
        storageText: library.storageText
        onCollectionRequested: (key) => {
            if (key === "all") root.resetFilters()
            else {
                library.setTagFilter("")
                library.setCollection(key)
            }
        }
        onFormatRequested: (key) => library.setFormatFilter(key)
    }

    Item {
        id: mainArea
        anchors.left: sidebar.right
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom

        // ------------------------------- Header -------------------------------
        Item {
            id: header
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.leftMargin: root.compact ? 20 : 36
            anchors.rightMargin: root.compact ? 16 : 34
            anchors.topMargin: root.height < 690 ? 10 : 24
            height: root.height < 690 ? 66 : 82

            Column {
                width: Math.max(100, parent.width - (root.batchMode ? batchTools.width : shelfTools.width) - 16)
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                spacing: 3
                Text {
                    visible: root.height >= 690 && !root.compact
                    text: headerEyebrow()
                    color: Theme.gold
                    font.family: Theme.uiFont
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                    font.letterSpacing: 2.0
                }
                Text {
                    width: parent.width
                    elide: Text.ElideRight
                    textFormat: Text.PlainText
                    objectName: "shelfHeading"
                    text: headerTitle()
                    color: Theme.ink
                    font.family: Theme.displayFont
                    font.pixelSize: root.compact || root.height < 690 ? 26 : 36
                    font.weight: Font.DemiBold
                    font.letterSpacing: 1
                }
                Text {
                    width: parent.width
                    elide: Text.ElideRight
                    text: headerSubtitle()
                    color: Theme.muted
                    font.family: Theme.uiFont
                    font.pixelSize: 12
                }
            }

            RowLayout {
                id: batchTools
                visible: root.batchMode
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: 10
                PillButton {
                    objectName: "selectAllBooks"
                    compact: true
                    primary: false
                    text: root.selectedCount === library.count ? qsTranslate("MoRead", "取消全选") : qsTranslate("MoRead", "全选当前书架")
                    onClicked: root.selectedIds = root.selectedCount === library.count ? [] : library.visibleBookIds()
                }
                PillButton {
                    objectName: "removeSelected"
                    compact: true
                    icon: "trash"
                    text: qsTranslate("MoRead", "移出书架")
                    accentColor: Theme.danger
                    enabled: root.selectedCount > 0
                    onClicked: root.confirmRemove(root.selectedIds)
                }
                PillButton {
                    compact: true
                    outline: true
                    primary: false
                    text: qsTranslate("MoRead", "完成")
                    onClicked: root.endSelection()
                }
            }

            RowLayout {
                id: shelfTools
                visible: !root.batchMode
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: 10

                // Search box.
                Rectangle {
                    Layout.preferredWidth: root.compact ? Math.max(142, Math.min(190, header.width - 495)) : Math.max(158, Math.min(252, header.width - 620))
                    Layout.preferredHeight: 40
                    radius: 20
                    color: Theme.surface
                    border.width: 1
                    border.color: searchInput.activeFocus ? Theme.accent : Theme.line
                    Behavior on border.color { ColorAnimation { duration: 120 } }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 14
                        anchors.rightMargin: 6
                        spacing: 6
                        Icon {
                            name: "search"
                            size: 17
                            color: searchInput.activeFocus ? Theme.accent : Theme.muted
                            Layout.alignment: Qt.AlignVCenter
                        }
                        TextField {
                            id: searchInput
                            objectName: "shelfSearch"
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
                            color: Theme.ink
                            font.family: Theme.uiFont
                            font.pixelSize: 14
                            selectionColor: Theme.accent
                            selectedTextColor: "#FFFFFF"
                            selectByMouse: true
                            clip: true
                            Accessible.name: placeholderText
                            placeholderText: root.compact ? qsTranslate("MoRead", "书名、作者") : qsTranslate("MoRead", "搜索书名、作者或格式")
                            placeholderTextColor: Theme.faint
                            onTextEdited: searchTimer.restart()
                            onAccepted: library.setSearchQuery(text)
                            Keys.onEscapePressed: {
                                text = ""
                                library.setSearchQuery("")
                            }
                        }
                        IconButton {
                            visible: searchInput.text.length > 0
                            icon: "x"
                            buttonSize: 28
                            iconSize: 14
                            iconColor: Theme.muted
                            tooltip: qsTranslate("MoRead", "清空搜索")
                            Layout.alignment: Qt.AlignVCenter
                            onClicked: {
                                searchInput.text = ""
                                library.setSearchQuery("")
                            }
                        }
                    }
                }

                Timer {
                    id: searchTimer
                    interval: 140
                    onTriggered: {
                        if (library.searchQuery !== searchInput.text)
                            library.setSearchQuery(searchInput.text)
                    }
                }

                Connections {
                    target: library
                    function onFilterChanged() {
                        if (root.batchMode) root.endSelection()
                        if (searchInput.text !== library.searchQuery && !searchInput.activeFocus)
                            searchInput.text = library.searchQuery
                    }
                }

                IconButton {
                    objectName: "openStudy"
                    visible: header.width >= 800
                    enabled: !library.loadError
                    icon: "book_marked"
                    iconSize: 19
                    buttonSize: 36
                    tooltip: qsTranslate("MoRead", "笔记与文献")
                    onClicked: { root.ftsOpen = false; study.open() }
                }

                // Sort control.
                Item {
                    id: sortButton
                    readonly property bool condensed: header.width < 715
                    Layout.preferredWidth: condensed ? 34 : sortPill.width
                    Layout.preferredHeight: 40
                    PillButton {
                        id: sortPill
                        visible: !sortButton.condensed
                        compact: true
                        primary: false
                        outline: false
                        icon: "arrow_up_down"
                        text: library.sortMode === "title" ? qsTranslate("MoRead", "书名排序") : (library.sortMode === "added" ? qsTranslate("MoRead", "最近添加") : qsTranslate("MoRead", "最近阅读"))
                        onClicked: sortMenu.popup(sortButton, 0, 44)
                    }
                    IconButton {
                        visible: sortButton.condensed
                        icon: "arrow_up_down"; buttonSize: 34
                        tooltip: qsTranslate("MoRead", "排序方式")
                        onClicked: sortMenu.popup(sortButton, 0, 44)
                    }
                }

                PillButton {
                    id: importButton
                    enabled: !library.loadError && !library.busy
                    compact: root.compact
                    Layout.preferredHeight: 40
                    icon: "plus"
                    text: root.compact ? qsTranslate("MoRead", "导入") : qsTranslate("MoRead", "导入图书")
                    onClicked: importDialog.open()
                }
                PillButton {
                    id: moreButton
                    objectName: "shelfMore"
                    Layout.preferredHeight: 40
                    compact: true
                    primary: false
                    icon: "ellipsis"
                    text: qsTranslate("MoRead", "更多")
                    onClicked: moreMenu.popup(moreButton, moreButton.width - moreMenu.width, 46)
                }
                PillButton {
                    visible: header.width > 955
                    objectName: visible ? "startSettings" : ""
                    Layout.preferredHeight: 40
                    compact: true
                    primary: false
                    icon: "settings_2"
                    text: qsTranslate("MoRead", "设置")
                    Accessible.description: qsTranslate("MoRead", "设置 · 界面语言 (Ctrl+,)")
                    onClicked: root.settingsRequested()
                }
                IconButton {
                    visible: header.width <= 955
                    objectName: visible ? "startSettings" : ""
                    icon: "settings_2"
                    buttonSize: 38
                    iconSize: 20
                    iconColor: Theme.accent
                    tooltip: qsTranslate("MoRead", "设置 · 界面语言 (Ctrl+,)")
                    onClicked: root.settingsRequested()
                }
            }
        }

        // Library-wide full-text search panel (SQLite FTS5).
        Rectangle {
            visible: root.ftsOpen
            z: 30
            anchors.right: parent.right
            anchors.rightMargin: 34
            anchors.top: header.bottom
            width: 460
            height: Math.min(380, mainArea.height - header.y - header.height - 8)
            radius: 16
            color: Theme.surface
            border.width: 1
            border.color: Theme.line
            // Empty space in the results card must not activate books behind it.
            MouseArea {
                anchors.fill: parent
                acceptedButtons: Qt.AllButtons
                onWheel: (wheel) => wheel.accepted = true
            }
            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 14
                spacing: 8
                RowLayout {
                    Layout.fillWidth: true
                    Icon { name: "search"; size: 16; color: Theme.accent }
                    Text {
                        text: library.pendingIndexes > 0 ? qsTranslate("MoRead", "书库全文搜索 · 还有 ") + library.pendingIndexes + qsTranslate("MoRead", " 本正在索引") : qsTranslate("MoRead", "书库全文搜索")
                        color: Theme.ink
                        font.family: Theme.uiFont
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                    }
                    Item { Layout.fillWidth: true }
                    IconButton {
                        icon: "x"
                        buttonSize: 28
                        iconSize: 14
                        iconColor: Theme.muted
                        hoverBg: Theme.bgDeep
                        tooltip: qsTranslate("MoRead", "关闭")
                        onClicked: root.ftsOpen = false
                    }
                }
                Rectangle {
                    Layout.fillWidth: true
                    height: 36
                    radius: 10
                    color: Theme.bg
                    border.width: 1
                    border.color: ftsInput.activeFocus ? Theme.accent : Theme.line
                    TextField {
                        id: ftsInput
                        objectName: "libraryFullText"
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        background: null
                        placeholderText: qsTranslate("MoRead", "输入关键词，搜索全部书籍正文…")
                        color: Theme.ink
                        font.family: Theme.uiFont
                        font.pixelSize: 13
                        selectByMouse: true
                        onTextEdited: {
                            root.ftsResults = []
                            ftsTimer.restart()
                        }
                        Keys.onEscapePressed: root.ftsOpen = false
                        onAccepted: root.runFts()
                    }
                }
                ListView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: 6
                    model: root.ftsResults
                    delegate: Rectangle {
                        objectName: "libraryHit" + index
                        width: ListView.view.width
                        height: snippetText.implicitHeight + 38
                        radius: 10
                        color: ftsMouse.containsMouse ? Theme.bgDeep : Theme.bg
                        Column {
                            anchors.fill: parent
                            anchors.margins: 8
                            spacing: 2
                            Text {
                                width: parent.width
                                text: (modelData.title || "") + (modelData.chapterTitle && modelData.chapterTitle.length > 0 ? "  ·  " + modelData.chapterTitle : "")
                                textFormat: Text.PlainText
                                color: Theme.ink
                                font.family: Theme.uiFont
                                font.pixelSize: 12
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                            }
                            Text {
                                id: snippetText
                                width: parent.width
                                textFormat: Text.PlainText
                                text: modelData.snippet || ""
                                color: Theme.muted
                                font.family: Theme.uiFont
                                font.pixelSize: 12
                                maximumLineCount: 2
                                elide: Text.ElideRight
                                wrapMode: Text.Wrap
                            }
                        }
                        MouseArea {
                            id: ftsMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                root.ftsOpen = false
                                root.searchMatchRequested(modelData.bookId, ftsInput.text.trim(), modelData.chapter)
                            }
                        }
                    }
                    Text {
                        visible: root.ftsResults.length === 0
                        anchors.centerIn: parent
                        text: (root.findingText || ftsTimer.running) ? qsTranslate("MoRead", "搜索中…") : !ftsInput.text.trim().length ? qsTranslate("MoRead", "输入关键词，查找书库中的正文")
                              : library.pendingIndexes > 0 ? qsTranslate("MoRead", "索引完成后会自动更新结果") : qsTranslate("MoRead", "没有找到匹配的正文")
                        color: Theme.faint
                        font.family: Theme.uiFont
                        font.pixelSize: 12
                    }
                }
            }
        }
        Timer {
            id: ftsTimer
            interval: 220
            onTriggered: root.runFts()
        }

        // ------------------------------- Hero banner -------------------------------
        Rectangle {
            id: heroCard
            visible: root.hasHero
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: header.bottom
            anchors.topMargin: 18
            anchors.leftMargin: 36
            anchors.rightMargin: 34
            height: 186
            radius: 20
            clip: true
            gradient: Gradient {
                GradientStop { position: 0.0; color: Theme.heroTop }
                GradientStop { position: 1.0; color: Theme.heroBottom }
            }

            // Decorative geometry.
            Rectangle {
                x: parent.width - 210
                y: -150
                width: 360
                height: 360
                radius: 180
                color: "transparent"
                border.width: 1.5
                border.color: "#22D7B377"
            }
            Rectangle {
                x: parent.width - 132
                y: -72
                width: 210
                height: 210
                radius: 105
                color: "transparent"
                border.width: 1.2
                border.color: "#33D7B377"
            }
            Rectangle {
                x: 320
                y: parent.height - 44
                width: 150
                height: 150
                radius: 75
                color: "transparent"
                border.width: 1
                border.color: "#14FFFFFF"
            }

            // Clicking the banner opens the featured book.
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: root.readBook(root.hero.id)
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 30
                anchors.rightMargin: 30
                anchors.topMargin: 20
                anchors.bottomMargin: 20
                spacing: 18

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    spacing: 0

                    Row {
                        spacing: 8
                        Rectangle {
                            width: 18
                            height: 1.5
                            color: "#D7B377"
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Text {
                            text: root.hero.hasStarted ? qsTranslate("MoRead", "继续阅读  ·  CONTINUE READING") : qsTranslate("MoRead", "新书上架  ·  NEW ARRIVAL")
                            color: "#E2BF85"
                            font.family: Theme.uiFont
                            font.pixelSize: 10
                            font.weight: Font.DemiBold
                            font.letterSpacing: 1.8
                        }
                    }

                    Item { Layout.preferredHeight: 10 }

                    Text {
                        Layout.fillWidth: true
                        text: root.hero.title || ""
                        textFormat: Text.PlainText
                        color: "#FCF6E8"
                        font.family: Theme.displayFont
                        font.pixelSize: 29
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                        maximumLineCount: 1
                    }

                    Item { Layout.preferredHeight: 3 }

                    Text {
                        Layout.fillWidth: true
                        text: (root.hero.author || "") + "  ·  " + (root.hero.statusLine || "")
                        textFormat: Text.PlainText
                        color: "#C4D4CA"
                        font.family: Theme.uiFont
                        font.pixelSize: 12
                        elide: Text.ElideRight
                        maximumLineCount: 1
                    }

                    Item { Layout.preferredHeight: 8 }

                    Text {
                        Layout.fillWidth: true
                        Layout.maximumWidth: 620
                        text: root.hero.summary || ""
                        textFormat: Text.PlainText
                        color: "#D8E3DB"
                        font.family: Theme.uiFont
                        font.pixelSize: 12
                        lineHeight: 1.4
                        wrapMode: Text.Wrap
                        maximumLineCount: 2
                        elide: Text.ElideRight
                    }

                    Item { Layout.fillHeight: true }

                    // CTA pill.
                    Rectangle {
                        id: heroCta
                        width: heroCtaRow.implicitWidth + 36
                        height: 38
                        radius: 19
                        color: heroCtaMouse.pressed ? "#D9B777" : (heroCtaMouse.containsMouse ? "#F5DDB0" : "#E9C98F")
                        Behavior on color { ColorAnimation { duration: 120 } }

                        Row {
                            id: heroCtaRow
                            anchors.centerIn: parent
                            spacing: 8
                            Text {
                                text: root.hero.hasStarted ? qsTranslate("MoRead", "继续阅读") : qsTranslate("MoRead", "开始阅读")
                                color: "#1B2C24"
                                font.family: Theme.uiFont
                                font.pixelSize: 14
                                font.weight: Font.DemiBold
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            Icon {
                                name: "arrow_right"
                                size: 16
                                color: "#1B2C24"
                                strokeWidth: 2.0
                                anchors.verticalCenter: parent.verticalCenter
                            }
                        }
                        MouseArea {
                            id: heroCtaMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.readBook(root.hero.id)
                        }
                    }
                }

                // Featured cover preview.
                Item {
                    Layout.preferredWidth: 156
                    Layout.preferredHeight: 156
                    Layout.alignment: Qt.AlignVCenter

                    Item {
                        width: 108
                        height: 152
                        anchors.centerIn: parent
                        anchors.horizontalCenterOffset: -6
                        rotation: 3.5
                        CoverImage {
                            anchors.fill: parent
                            source: root.hero.coverUrl ? root.hero.coverUrl : ""
                            fallbackTitle: root.hero.title || ""
                            radius: 8
                            shadow: true
                        }
                        Rectangle {
                            x: parent.width - 24
                            y: -4
                            width: 14
                            height: 32
                            color: "#E9C98F"
                            radius: 1
                        }
                    }
                }
            }
        }

        // ------------------------------- Grid / Empty state -------------------------------
        Item {
            id: listArea
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.top: root.hasHero ? heroCard.bottom : header.bottom
            anchors.topMargin: root.height < 690 ? 6 : 14
            clip: true

            GridView {
                id: grid
                objectName: "shelfGrid"
                property real savedOffset: -1
                function restoreViewport() {
                    if (savedOffset < 0) return
                    forceLayout()
                    contentY = originY + Math.min(savedOffset, Math.max(0, contentHeight - height))
                    savedOffset = -1
                }
                Connections {
                    target: library
                    function onModelAboutToBeReset() {
                        if (grid.savedOffset < 0)
                            grid.savedOffset = Math.max(0, grid.contentY - grid.originY)
                    }
                    function onModelReset() { Qt.callLater(grid.restoreViewport) }
                    function onFilterChanged() {
                        grid.savedOffset = 0
                        Qt.callLater(grid.restoreViewport)
                    }
                }
                visible: library.count > 0
                anchors.fill: parent
                anchors.leftMargin: root.compact ? 12 : 28
                anchors.rightMargin: root.compact ? 8 : 20
                anchors.topMargin: 10
                anchors.bottomMargin: 10
                clip: true
                model: library
                cellWidth: width >= 206 ? Math.floor(width / Math.max(1, Math.floor(width / 206))) : 206
                cellHeight: 374
                cacheBuffer: 600
                boundsBehavior: Flickable.StopAtBounds
                flickDeceleration: 2800

                delegate: BookCard {
                    objectName: "bookCard_" + model.bookId
                    width: grid.cellWidth
                    selectionMode: root.batchMode
                    selected: root.selectedIds.indexOf(model.bookId) >= 0
                    onSelectionRequested: (id) => root.toggleSelection(id)
                    bookId: model.bookId
                    title: model.title
                    author: model.author
                    formatLabel: model.formatLabel
                    formatKey: model.format
                    coverUrl: model.coverUrl
                    progress: model.progress
                    progressPercent: model.progressPercent
                    favorite: model.favorite
                    lastReadText: model.lastReadText
                    started: model.lastOpenedAt > 0
                    bookmarkCount: model.bookmarkCount
                    wordCount: model.wordCount
                    missing: model.missing
                    linkMode: model.linkMode
                    onOpenRequested: (id) => root.readBook(id)
                    onFavoriteRequested: (id) => library.toggleFavorite(id)
                    onRevealRequested: (id) => library.revealBook(id)
                    onEditRequested: (id) => root.openEdit(id)
                    onInspectionRequested: (id) => root.inspectionRequested(library.getBook(id).filePath)
                    onOrganizeRequested: (id) => root.openOrganize(id)
                    onCoverRequested: (id) => {
                        root.editId = id
                        coverDialog.open()
                    }
                    onNewWindowRequested: (id) => {
                        if (!library.openInNewWindow(id))
                            root.toast(qsTranslate("MoRead", "无法在新窗口打开，请刷新书架后重试"), "info")
                    }
                    onRemoveRequested: (id) => root.confirmRemove([id])
                }

                ScrollBar.vertical: ScrollBar {
                    id: vbar
                    policy: ScrollBar.AsNeeded
                    width: 10
                    contentItem: Rectangle {
                        implicitWidth: 6
                        radius: 3
                        color: Theme.faint
                        opacity: vbar.active ? 0.8 : 0.35
                    }
                }
            }

            // Empty state.
            Item {
                visible: library.count === 0
                anchors.centerIn: parent
                width: Math.min(parent.width - 80, 520)
                height: emptyCol.implicitHeight

                Column {
                    id: emptyCol
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: parent.width
                    spacing: 0

                    Item {
                        width: parent.width
                        height: 120
                        Rectangle {
                            anchors.centerIn: parent
                            width: 112
                            height: 112
                            radius: 56
                            color: Theme.surfaceAlt
                            border.width: 1
                            border.color: Theme.line
                        }
                        Icon {
                            anchors.centerIn: parent
                            name: library.loadError ? "circle_alert" : (library.totalCount === 0 ? "book_open" : "search")
                            size: 42
                            color: Theme.accent
                        }
                    }

                    Item { height: 18 }

                    Text {
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                        text: root.emptyTitle()
                        color: Theme.ink
                        font.family: Theme.displayFont
                        font.pixelSize: 27
                        font.weight: Font.DemiBold
                    }

                    Item { height: 10 }

                    Text {
                        width: Math.min(parent.width, 430)
                        anchors.horizontalCenter: parent.horizontalCenter
                        horizontalAlignment: Text.AlignHCenter
                        text: root.emptyDescription()
                        textFormat: Text.PlainText
                        color: Theme.muted
                        font.family: Theme.uiFont
                        font.pixelSize: 14
                        lineHeight: 1.55
                        wrapMode: Text.Wrap
                    }

                    Item { height: 22 }

                    Row {
                        anchors.horizontalCenter: parent.horizontalCenter
                        spacing: 10
                        PillButton {
                            visible: library.totalCount === 0
                            icon: library.loadError ? "rotate_ccw" : "plus"
                            text: library.loadError ? qsTranslate("MoRead", "重新加载") : qsTranslate("MoRead", "导入图书")
                            onClicked: library.loadError ? library.refresh() : importDialog.open()
                        }
                        PillButton {
                            visible: !!library.loadError
                            outline: true
                            icon: "folder_open"
                            text: qsTranslate("MoRead", "打开书库目录")
                            onClicked: if (!library.openDataFolder()) root.toast(qsTranslate("MoRead", "无法打开书库目录"), "info")
                        }
                        PillButton {
                            visible: library.totalCount !== 0
                            outline: root.collection !== "favorites" || library.searchQuery.length > 0 || library.formatFilter !== "all"
                            icon: "rotate_ccw"
                            text: library.collection === "favorites" && library.searchQuery.length === 0 && library.formatFilter === "all" ? qsTranslate("MoRead", "去全部书籍") : qsTranslate("MoRead", "清除筛选")
                            onClicked: {
                                if (library.collection === "favorites" && library.searchQuery.length === 0 && library.formatFilter === "all")
                                    library.setCollection("all")
                                else
                                    root.resetFilters()
                            }
                        }
                    }
                }
            }
        }

    }

    // Sort menu.
    Menu {
        id: sortMenu
        width: 164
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
        Action {
            text: qsTranslate("MoRead", "最近阅读")
            onTriggered: library.setSortMode("recent")
        }
        Action {
            text: qsTranslate("MoRead", "最近添加")
            onTriggered: library.setSortMode("added")
        }
        Action {
            text: qsTranslate("MoRead", "书名排序")
            onTriggered: library.setSortMode("title")
        }
        delegate: MenuItem {
            id: sortItem
            implicitHeight: 36
            implicitWidth: 152
            contentItem: Row {
                spacing: 10
                leftPadding: 8
                anchors.verticalCenter: parent.verticalCenter
                Icon {
                    visible: (sortItem.text === qsTranslate("MoRead", "最近阅读") && library.sortMode === "recent")
                             || (sortItem.text === qsTranslate("MoRead", "最近添加") && library.sortMode === "added")
                             || (sortItem.text === qsTranslate("MoRead", "书名排序") && library.sortMode === "title")
                    name: "check"
                    size: 15
                    color: Theme.accent
                    anchors.verticalCenter: parent.verticalCenter
                }
                Text {
                    text: sortItem.text
                    color: Theme.ink
                    font.family: Theme.uiFont
                    font.pixelSize: 14
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
            background: Rectangle {
                radius: 8
                color: sortItem.highlighted ? Theme.bgDeep : "transparent"
            }
        }
    }

    // Library management menu.
    Menu {
        id: moreMenu
        width: 264
        height: Math.min(implicitHeight, root.height - 16)
        contentItem: ListView {
            implicitHeight: contentHeight
            clip: true
            model: moreMenu.contentModel
            currentIndex: moreMenu.currentIndex
            interactive: contentHeight > height
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
        }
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
            id: moreItem
            objectName: "shelfAction_" + text
            opacity: enabled ? 1 : 0.45
            implicitHeight: root.height < 550 ? 31 : 36
            implicitWidth: 220
            contentItem: Row {
                spacing: 10
                leftPadding: 8
                anchors.verticalCenter: parent.verticalCenter
                Icon {
                    name: moreItem.action && moreItem.action.iconName ? moreItem.action.iconName : "chevron_right"
                    size: 15
                    color: Theme.inkSoft
                    anchors.verticalCenter: parent.verticalCenter
                }
                Text {
                    text: moreItem.text
                    color: Theme.ink
                    font.family: Theme.uiFont
                    font.pixelSize: 13
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
            background: Rectangle { radius: 8; color: moreItem.highlighted ? Theme.bgDeep : "transparent" }
        }
        Action {
            text: qsTranslate("MoRead", "批量管理…")
            property string iconName: "check"
            enabled: library.count > 0
            onTriggered: { root.ftsOpen = false; root.batchMode = true; root.forceActiveFocus() }
        }
        Action { text: qsTranslate("MoRead", "设置与语言…    Ctrl+,"); property string iconName: "settings_2"; onTriggered: root.settingsRequested() }
        Action {
            objectName: "shelfInspect"
            text: qsTranslate("MoRead", "文档检查…  Ctrl+Shift+I")
            property string iconName: "scan_text"
            onTriggered: { root.ftsOpen = false; root.inspectionRequested("") }
        }
        Action { text: qsTranslate("MoRead", "导入文件夹…"); enabled: !library.loadError; property string iconName: "folder_open"; onTriggered: folderDialog.open() }
        Action { text: qsTranslate("MoRead", "以引用方式导入（不复制文件）…"); enabled: !library.loadError; property string iconName: "external_link"; onTriggered: linkDialog.open() }
        Action { text: qsTranslate("MoRead", "书库全文搜索…  Ctrl+Shift+F"); property string iconName: "search"; onTriggered: root.toggleFts() }
        Action {
            text: qsTranslate("MoRead", "笔记、文献与离线词典…")
            enabled: !library.loadError
            property string iconName: "book_marked"
            onTriggered: { root.ftsOpen = false; study.open() }
        }
        Action {
            text: qsTranslate("MoRead", "OPDS 与 WebDAV…")
            enabled: !library.busy && !library.loadError
            property string iconName: "external_link"
            onTriggered: { root.ftsOpen = false; catalogCenter.open() }
        }
        Action {
            objectName: "libraryCheckUpdates"
            text: qsTranslate("MoRead", "检查更新…")
            property string iconName: "rotate_ccw"
            onTriggered: root.checkUpdatesRequested()
        }
        MenuSeparator {}
        Action {
            text: qsTranslate("MoRead", "新建分类…")
            enabled: !library.loadError
            property string iconName: "layers"
            onTriggered: { newCollectionDialog.open(); Qt.callLater(function() { newCollectionInput.forceActiveFocus() }) }
        }
        Action {
            text: qsTranslate("MoRead", "分类与标签筛选…")
            property string iconName: "list_tree"
            onTriggered: categoryDialog.open()
        }
        Action {
            text: qsTranslate("MoRead", "清除全部筛选")
            property string iconName: "x"
            onTriggered: root.resetFilters()
        }
        MenuSeparator {}
        Action {
            text: qsTranslate("MoRead", "备份书库")
            enabled: !library.loadError
            property string iconName: "upload"
            onTriggered: library.backupAuto()
        }
        Action { text: qsTranslate("MoRead", "从备份恢复…"); property string iconName: "rotate_ccw"; onTriggered: restoreDialog.open() }
        Action {
            text: qsTranslate("MoRead", "导出书库为 JSON")
            enabled: !library.loadError
            property string iconName: "file_text"
            onTriggered: library.exportJson()
        }
        Action {
            text: qsTranslate("MoRead", "检测丢失的书籍文件")
            enabled: !library.loadError
            property string iconName: "circle_alert"
            onTriggered: {
                var n = library.scanMissing()
                root.toast(n > 0 ? (qsTranslate("MoRead", "发现 ") + n + qsTranslate("MoRead", " 本书的文件已丢失或移动")) : qsTranslate("MoRead", "所有书籍文件都在原位置"), n > 0 ? "circle_alert" : "circle_check")
            }
        }
        Action {
            text: qsTranslate("MoRead", "打开书库目录")
            property string iconName: "folder_open"
            onTriggered: if (!library.openDataFolder()) root.toast(qsTranslate("MoRead", "无法打开书库目录"), "info")
        }
    }

    FolderDialog {
        id: folderDialog
        title: qsTranslate("MoRead", "选择要批量导入的文件夹")
        onAccepted: {
            root.importRequested([selectedFolder], false, false)
        }
    }

    FileDialog {
        id: linkDialog
        title: qsTranslate("MoRead", "以引用方式导入（不复制原文件）")
        fileMode: FileDialog.OpenFiles
        nameFilters: { const language = library.preferences.uiLanguage; return library.fileDialogFilter().split(";;") }
        onAccepted: {
            root.importRequested(selectedFiles, true, false)
        }
    }

    FileDialog {
        id: missingDialog
        fileMode: FileDialog.OpenFile
        nameFilters: { const language = library.preferences.uiLanguage; return library.fileDialogFilter().split(";;") }
        onAccepted: {
            var result = library.restoreMissingBook(root.missingId, root.localPath(selectedFile))
            root.toast(result.message, result.ok ? "circle_check" : "info")
        }
    }

    FileDialog {
        id: restoreDialog
        title: qsTranslate("MoRead", "选择书库备份文件")
        fileMode: FileDialog.OpenFile
        nameFilters: [qsTranslate("MoRead", "MoRead 书库备份 (*.zip)")]
        onAccepted: {
            restoreConfirm.path = root.localPath(selectedFile)
            restoreConfirm.open()
        }
    }

    Popup {
        id: restoreConfirm
        property string path: ""
        modal: true
        focus: true
        anchors.centerIn: Overlay.overlay
        width: Math.min(456, root.width - 40)
        padding: 24
        closePolicy: Popup.CloseOnEscape
        Overlay.modal: Rectangle { color: "#661A1208" }
        background: Rectangle { radius: 16; color: Theme.surface; border.color: Theme.line }
        contentItem: ColumnLayout {
            spacing: 14
            Text {
                text: qsTranslate("MoRead", "从备份恢复书库")
                font { family: Theme.uiFont; pixelSize: 18; weight: Font.DemiBold }
                color: Theme.ink
            }
            Text {
                text: restoreConfirm.path
                textFormat: Text.PlainText
                Layout.fillWidth: true
                elide: Text.ElideMiddle
                font { family: Theme.uiFont; pixelSize: 12 }
                color: Theme.muted
            }
            Text {
                text: qsTranslate("MoRead", "恢复将替换当前书架、阅读进度、书签、笔记和书库副本。恢复前会自动在 backups 文件夹保存一份当前书库。请先关闭其他阅读窗口。")
                wrapMode: Text.Wrap
                lineHeight: 1.4
                Layout.fillWidth: true
                font { family: Theme.uiFont; pixelSize: 14 }
                color: Theme.inkSoft
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Layout.topMargin: 8
                spacing: 10
                PillButton {
                    compact: true
                    outline: true
                    text: qsTranslate("MoRead", "取消")
                    onClicked: restoreConfirm.close()
                }
                PillButton {
                    compact: true
                    text: qsTranslate("MoRead", "确认恢复")
                    accentColor: Theme.danger
                    onClicked: {
                        restoreConfirm.close()
                        if (!root.releaseBooks(null)) return
                        var res = library.restoreBackup(restoreConfirm.path)
                        if (res.ok) {
                            root.resetFilters()
                            root.ftsOpen = false
                            root.ftsResults = []
                        }
                        root.toast(res.message || (res.ok ? qsTranslate("MoRead", "已恢复") : qsTranslate("MoRead", "恢复失败")), res.ok ? "circle_check" : "info")
                    }
                }
            }
        }
    }

    FileDialog {
        id: coverDialog
        title: qsTranslate("MoRead", "选择封面图片")
        fileMode: FileDialog.OpenFile
        nameFilters: [qsTranslate("MoRead", "图片 (*.jpg *.jpeg *.png *.webp *.bmp)")]
        onAccepted: {
            var ok = library.setBookCoverFromFile(root.editId, root.localPath(selectedFile))
            root.toast(ok ? qsTranslate("MoRead", "封面已更新") : qsTranslate("MoRead", "无法设置封面"), "eye")
        }
    }

    FolderDialog {
        id: assetsDialog
        title: qsTranslate("MoRead", "选择原文档所在文件夹，更新书架副本引用的图片和样式")
        onAccepted: {
            const result = library.reconnectAssets(root.editId, selectedFolder)
            root.toast(result.message, result.ok ? "circle_check" : "info")
        }
    }

    // Metadata editor.
    Popup {
        id: editDialog
        modal: true
        focus: true
        anchors.centerIn: Overlay.overlay
        width: 470
        padding: 0
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        Overlay.modal: Rectangle { color: "#661A1208" }
        background: Rectangle { radius: 18; color: Theme.surface; border.width: 1; border.color: Theme.line }
        contentItem: Column {
            spacing: 10
            Item { width: 1; height: 14 }
            Text {
                x: 24
                text: qsTranslate("MoRead", "编辑书籍信息")
                color: Theme.ink
                font.family: Theme.displayFont
                font.pixelSize: 19
                font.weight: Font.DemiBold
            }
            Grid {
                x: 24
                columns: 2
                columnSpacing: 10
                rowSpacing: 8
                Repeater {
                    model: [
                        { "key": "title", "label": qsTranslate("MoRead", "书名") },
                        { "key": "author", "label": qsTranslate("MoRead", "作者") },
                        { "key": "publisher", "label": qsTranslate("MoRead", "出版社") },
                        { "key": "isbn", "label": "ISBN" },
                        { "key": "language", "label": qsTranslate("MoRead", "语言") }
                    ]
                    delegate: Row {
                        spacing: 6
                        Text {
                            text: modelData.label
                            width: 46
                            anchors.verticalCenter: parent.verticalCenter
                            color: Theme.muted
                            font.family: Theme.uiFont
                            font.pixelSize: 12
                        }
                        Rectangle {
                            width: 166
                            height: 32
                            radius: 8
                            color: Theme.bg
                            border.width: 1
                            border.color: Theme.line
                            TextField {
                                id: metaField
                                objectName: "meta_" + modelData.key
                                anchors.fill: parent
                                anchors.leftMargin: 8
                                anchors.rightMargin: 8
                                background: null
                                color: Theme.ink
                                font.family: Theme.uiFont
                                font.pixelSize: 12
                                verticalAlignment: TextInput.AlignVCenter
                                selectByMouse: true
                                Component.onCompleted: {
                                    if (modelData.key === "title") editTitle = metaField
                                    else if (modelData.key === "author") editAuthor = metaField
                                    else if (modelData.key === "publisher") editPublisher = metaField
                                    else if (modelData.key === "isbn") editIsbn = metaField
                                    else if (modelData.key === "language") editLanguage = metaField
                                }
                            }
                        }
                    }
                }
            }
            Row {
                x: 24
                spacing: 6
                Text { text: qsTranslate("MoRead", "简介"); width: 46; anchors.verticalCenter: parent.verticalCenter; color: Theme.muted; font.family: Theme.uiFont; font.pixelSize: 12 }
                Rectangle {
                    width: 382
                    height: 92
                    radius: 8
                    color: Theme.bg
                    border.width: 1
                    border.color: Theme.line
                    TextArea {
                        id: editDesc
                        anchors.fill: parent
                        anchors.margins: 4
                        background: null
                        color: Theme.ink
                        font.family: Theme.uiFont
                        font.pixelSize: 12
                        wrapMode: TextEdit.Wrap
                        selectByMouse: true
                    }
                }
            }
            Row {
                x: 24
                spacing: 10
                PillButton { compact: true; primary: false; outline: true; icon: "eye"; text: qsTranslate("MoRead", "更换封面…"); onClicked: coverDialog.open() }
                PillButton {
                    visible: root.canReconnectAssets
                    compact: true
                    primary: false
                    outline: true
                    text: qsTranslate("MoRead", "重新关联图片和样式…")
                    onClicked: assetsDialog.open()
                }
            }
            Item { width: 1; height: 2 }
            Row {
                anchors.right: parent.right
                anchors.rightMargin: 24
                spacing: 10
                PillButton { compact: true; outline: true; text: qsTranslate("MoRead", "取消"); onClicked: editDialog.close() }
                PillButton { objectName: "saveMetadata"; compact: true; text: qsTranslate("MoRead", "保存"); onClicked: root.saveEdit() }
            }
            Item { width: 1; height: 14 }
        }
    }

    // Collections & tags editor.
    Popup {
        id: organizeDialog
        modal: true
        focus: true
        anchors.centerIn: Overlay.overlay
        width: 430
        padding: 0
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        Overlay.modal: Rectangle { color: "#661A1208" }
        background: Rectangle { radius: 18; color: Theme.surface; border.width: 1; border.color: Theme.line }
        contentItem: Column {
            spacing: 12
            Item { width: 1; height: 14 }
            Text {
                x: 24
                text: qsTranslate("MoRead", "分类与标签")
                color: Theme.ink
                font.family: Theme.displayFont
                font.pixelSize: 19
                font.weight: Font.DemiBold
            }
            Text { x: 24; width: 382; text: qsTranslate("MoRead", "多个名称用逗号分隔。点击下方已有的分类或标签即可添加或移除。"); color: Theme.muted; font.family: Theme.uiFont; font.pixelSize: 12; wrapMode: Text.Wrap }
            Column {
                x: 24
                spacing: 6
                Text { text: qsTranslate("MoRead", "分类"); color: Theme.ink; font.family: Theme.uiFont; font.pixelSize: 12; font.weight: Font.DemiBold }
                Rectangle {
                    width: 382; height: 36; radius: 8; color: Theme.bg; border.width: 1; border.color: Theme.line
                    TextField { id: orgCollections; objectName: "bookCollections"; anchors.fill: parent; anchors.leftMargin: 10; anchors.rightMargin: 10; background: null; color: Theme.ink; font.family: Theme.uiFont; font.pixelSize: 13; verticalAlignment: TextInput.AlignVCenter; placeholderText: qsTranslate("MoRead", "例如：历史，技术"); selectByMouse: true }
                }
                Item { width: 1; height: 2 }
                Text { text: qsTranslate("MoRead", "标签"); color: Theme.ink; font.family: Theme.uiFont; font.pixelSize: 12; font.weight: Font.DemiBold }
                Rectangle {
                    width: 382; height: 36; radius: 8; color: Theme.bg; border.width: 1; border.color: Theme.line
                    TextField { id: orgTags; objectName: "bookTags"; anchors.fill: parent; anchors.leftMargin: 10; anchors.rightMargin: 10; background: null; color: Theme.ink; font.family: Theme.uiFont; font.pixelSize: 13; verticalAlignment: TextInput.AlignVCenter; placeholderText: qsTranslate("MoRead", "例如：散文，山海"); selectByMouse: true }
                }
                Item { width: 1; height: 4 }
                Flickable {
                    width: 382
                    height: Math.min(choiceFlow.implicitHeight, Math.max(56, Math.min(120, root.height - 375)))
                    contentHeight: choiceFlow.implicitHeight
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {}
                    Flow {
                        id: choiceFlow
                        width: 370
                        spacing: 6
                        Repeater {
                            model: {
                                var all = []
                                var cs = library.customCollections || []
                                for (var i = 0; i < cs.length; ++i) all.push(qsTranslate("MoRead", "分类:") + cs[i])
                                var ts = library.allTags || []
                                for (var j = 0; j < ts.length; ++j) all.push(qsTranslate("MoRead", "标签:") + ts[j])
                                return all
                            }
                            delegate: Rectangle {
                                height: 24
                                width: Math.min(370, chipText.implicitWidth + 16)
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        var field = modelData.indexOf(qsTranslate("MoRead", "分类:")) === 0 ? orgCollections : orgTags
                                        var value = modelData.substring(3)
                                        var names = root.splitNames(field.text)
                                        var at = names.indexOf(value)
                                        if (at < 0) names.push(value)
                                        else names.splice(at, 1)
                                        field.text = names.join("，")
                                    }
                                }
                                radius: 12
                                color: Theme.bgDeep
                                Text { id: chipText; width: parent.width - 16; elide: Text.ElideRight; anchors.centerIn: parent; text: modelData; color: Theme.muted; font.family: Theme.uiFont; font.pixelSize: 10 }
                            }
                        }
                    }
                }
            }
            Item { width: 1; height: 2 }
            Row {
                anchors.right: parent.right
                anchors.rightMargin: 24
                spacing: 10
                PillButton { compact: true; outline: true; text: qsTranslate("MoRead", "取消"); onClicked: organizeDialog.close() }
                PillButton { objectName: "saveOrganize"; compact: true; text: qsTranslate("MoRead", "保存"); onClicked: root.saveOrganize() }
            }
            Item { width: 1; height: 14 }
        }
    }

    FilterDialog {
        id: categoryDialog
        onFilterRequested: (name, tag) => {
            root.resetFilters()
            if (tag) library.setTagFilter(name)
            else if (name.length) library.setCollection(name)
        }
        onRemoved: root.toast(qsTranslate("MoRead", "已删除分类，图书已保留"), "check")
    }

    // New collection dialog.
    Popup {
        id: newCollectionDialog
        modal: true
        focus: true
        anchors.centerIn: Overlay.overlay
        width: 360
        padding: 0
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        Overlay.modal: Rectangle { color: "#661A1208" }
        background: Rectangle { radius: 16; color: Theme.surface; border.width: 1; border.color: Theme.line }
        contentItem: Column {
            spacing: 12
            Item { width: 1; height: 16 }
            Text { x: 22; text: qsTranslate("MoRead", "新建分类"); color: Theme.ink; font.family: Theme.displayFont; font.pixelSize: 18; font.weight: Font.DemiBold }
            Rectangle {
                x: 22; width: 316; height: 36; radius: 8; color: Theme.bg; border.width: 1; border.color: Theme.line
                TextField {
                    id: newCollectionInput
                    anchors.fill: parent; anchors.leftMargin: 10; anchors.rightMargin: 10
                    background: null; color: Theme.ink; font.family: Theme.uiFont; font.pixelSize: 13
                    verticalAlignment: TextInput.AlignVCenter; placeholderText: qsTranslate("MoRead", "分类名称")
                    onAccepted: root.createCollection()
                }
            }
            Row {
                anchors.right: parent.right; anchors.rightMargin: 22; spacing: 10
                PillButton { compact: true; outline: true; text: qsTranslate("MoRead", "取消"); onClicked: newCollectionDialog.close() }
                PillButton {
                    compact: true; text: qsTranslate("MoRead", "创建")
                    onClicked: root.createCollection()
                }
            }
            Item { width: 1; height: 16 }
        }
    }

    // Import dialog.
    FileDialog {
        id: importDialog
        title: root.visible ? qsTranslate("MoRead", "导入电子书") : qsTranslate("MoRead", "打开电子书并加入书架")
        fileMode: FileDialog.OpenFiles
        nameFilters: { const language = library.preferences.uiLanguage; return library.fileDialogFilter().split(";;") }
        onAccepted: {
            if (selectedFiles && selectedFiles.length > 0)
                root.importRequested(selectedFiles, false, !root.visible)
        }
    }

    // Remove confirmation popup.
    Popup {
        id: removeDialog
        modal: true
        focus: true
        anchors.centerIn: Overlay.overlay
        width: 430
        padding: 0
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        Overlay.modal: Rectangle { color: "#661A1208" }

        background: Rectangle {
            radius: 18
            color: Theme.surface
            border.width: 1
            border.color: Theme.line
        }

        contentItem: Column {
            spacing: 0
            Item { width: 1; height: 26 }
            Row {
                x: 26
                spacing: 12
                Rectangle {
                    width: 40
                    height: 40
                    radius: 20
                    color: Theme.dangerSoft
                    Icon { anchors.centerIn: parent; name: "trash"; size: 19; color: Theme.danger }
                }
                Column {
                    spacing: 1
                    Text {
                        text: qsTranslate("MoRead", "移出书架")
                        color: Theme.ink
                        font.family: Theme.uiFont
                        font.pixelSize: 18
                        font.weight: Font.DemiBold
                    }
                    Text {
                        width: 316
                        elide: Text.ElideRight
                        textFormat: Text.PlainText
                        text: root.pendingRemoveTitle
                        color: Theme.muted
                        font.family: Theme.uiFont
                        font.pixelSize: 12
                    }
                }
            }
            Item { width: 1; height: 16 }
            Text {
                x: 26
                width: parent.width - 52
                text: qsTranslate("MoRead", "将删除所选图书在书库中的副本、阅读进度、书签和笔记。导入前的原始文件以及引用的文件会保留。")
                color: Theme.inkSoft
                font.family: Theme.uiFont
                font.pixelSize: 13
                lineHeight: 1.55
                wrapMode: Text.Wrap
            }
            Item { width: 1; height: 22 }
            Row {
                anchors.right: parent.right
                anchors.rightMargin: 24
                spacing: 10
                PillButton {
                    outline: true
                    compact: true
                    text: qsTranslate("MoRead", "取消")
                    onClicked: removeDialog.close()
                }
                PillButton {
                    compact: true
                    objectName: "confirmRemoveBooks"
                    text: qsTranslate("MoRead", "移出书架")
                    accentColor: Theme.danger
                    onClicked: {
                        if (!root.releaseBooks(root.pendingRemoveIds)) return
                        var count = library.removeBooks(root.pendingRemoveIds)
                        if (count > 0) {
                            removeDialog.close()
                            root.endSelection()
                            root.toast(qsTranslate("MoRead", "已移出 ") + count + qsTranslate("MoRead", " 本书"), "trash")
                        }
                    }
                }
            }
            Item { width: 1; height: 24 }
        }
    }

    Shortcut {
        sequence: "Ctrl+A"
        enabled: root.visible && root.batchMode && !root.dialogVisible
        onActivated: root.selectedIds = library.visibleBookIds()
    }
    Shortcut {
        sequence: "Delete"
        enabled: root.visible && root.batchMode && root.selectedCount > 0 && !root.dialogVisible
        onActivated: root.confirmRemove(root.selectedIds)
    }
    Shortcut {
        sequence: "Escape"
        enabled: root.visible && root.batchMode && !root.dialogVisible
        onActivated: root.endSelection()
    }
    Shortcut {
        sequence: "Ctrl+Shift+F"
        enabled: root.visible && !root.batchMode && !root.dialogVisible
        onActivated: root.toggleFts()
    }
    Shortcut {
        sequence: "F5"
        enabled: root.visible && !root.batchMode && !root.dialogVisible && !library.busy
        onActivated: library.refresh()
    }
    Shortcut {
        sequence: "Ctrl+O"
        enabled: root.visible && !root.batchMode && !root.dialogVisible && !library.busy && !library.loadError
        onActivated: importDialog.open()
    }
    Shortcut {
        sequence: "Ctrl+F"
        enabled: root.visible && !root.batchMode && !root.dialogVisible
        onActivated: root.focusSearch()
    }
}
