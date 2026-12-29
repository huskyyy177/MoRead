import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import "components"
import "pages"

Window {
    id: appWindow

    readonly property bool fitDesktop: typeof initialDesktop !== "undefined" && initialDesktop.width > 0
    property int beforeFullscreen: Window.Windowed
    width: fitDesktop ? Math.min(1380, Math.max(minimumWidth, initialDesktop.width - 64)) : 1380
    height: fitDesktop ? Math.min(880, Math.max(minimumHeight, initialDesktop.height - 70)) : 880
    minimumWidth: 820
    minimumHeight: 480
    visible: true
    title: library.lite ? qsTranslate("MoRead", "墨阅 MoRead Lite · 本地电子书阅读器")
                        : qsTranslate("MoRead", "墨阅 MoRead · 本地电子书阅读器")
    color: Theme.bg

    property string view: "library"
    readonly property var primaryEngine: reader
    property var tabs: []
    property var activeTab: null
    property var leftTab: null
    property var rightTab: null
    property var pendingSplit: null
    property bool paired: false
    property real pageOffset: 0
    property real dividerFraction: 0.5
    readonly property bool split: !!leftTab && !!rightTab
    readonly property var currentPane: activeTab ? activeTab.pane : null
    readonly property string currentBookId: activeTab ? activeTab.pane.bookId : ""
    readonly property bool tabsEnabled: !library.busy && !importReport.visible && !parallel.visible && !updateDialog.visible && !preferences.visible &&
                                        !libraryPage.dialogVisible && !(currentPane && currentPane.dialogOpen)
    property bool dropActive: false

    function readerItem() { return view === "reader" ? currentPane : null }

    function updateSessions() {
        for (let tab of tabs) {
            let foreground = tab === activeTab && view === "reader"
            tab.engine.setReadingActive(active && foreground)
            if (!foreground && tab.engine.speaking) tab.engine.stopSpeaking()
            if (view === "reader" && tab.visible) tab.engine.resumePageCache()
            else tab.engine.releasePageCache()
        }
    }

    function focusTab(tab, focus = true) {
        if (!tab || tabs.indexOf(tab) < 0) return
        if (activeTab && tab !== activeTab && !activeTab.pane.prepareToLeave(false)) return
        if (pendingSplit && tab !== pendingSplit) {
            paired = false
            leftTab = pendingSplit
            rightTab = tab
        } else if (split && tab !== leftTab && tab !== rightTab) {
            paired = false
            if (activeTab === leftTab) leftTab = tab
            else rightTab = tab
        }
        pendingSplit = null
        activeTab = tab
        view = "reader"
        updateSessions()
        workspaceBar.reveal()
        if (focus) tab.pane.forceActiveFocus()
    }

    function showShelf(forSplit = false) {
        if (currentPane && !currentPane.prepareToLeave(false)) return
        if (currentPane) currentPane.closePanel()
        pendingSplit = forSplit ? activeTab : null
        view = "library"
        updateSessions()
        library.refreshIfChanged()
        libraryPage.forceActiveFocus()
    }

    function openBook(id) {
        if (!id) return
        for (let old of tabs) {
            if (old.pane.bookId === id) {
                focusTab(old)
                return
            }
        }
        if (currentPane && !currentPane.prepareToLeave(false)) return
        let info = library.getBook(id)
        if (currentPane && view === "reader" && (!info.id || info.missing)) {
            library.refreshIfChanged()
            info = library.getBook(id)
            if (!info.id || info.missing) {
                currentPane.begin(id)
                return
            }
        }
        let primaryFree = !tabs.some(tab => tab.primary)
        let tab = tabFactory.createObject(workspace, { primary: primaryFree })
        if (!tab) {
            showToast(qsTranslate("MoRead", "无法创建阅读标签"), "info")
            return
        }
        if (!tab.pane.begin(id) && tabs.length && !tab.engine.pdfPasswordRequired) {
            tab.destroy()
            return
        }
        tabs = tabs.concat([tab])
        focusTab(tab)
    }

    function cycleTab(step) {
        if (tabs.length) focusTab(tabs[(tabs.indexOf(activeTab) + step + tabs.length) % tabs.length])
    }

    function toggleSplit() {
        paired = false
        if (split || pendingSplit) {
            pendingSplit = null
            leftTab = null
            rightTab = null
            if (activeTab) focusTab(activeTab)
        } else if (tabs.length > 1) {
            leftTab = activeTab
            rightTab = tabs[(tabs.indexOf(activeTab) + 1) % tabs.length]
            focusTab(activeTab)
        } else if (activeTab) {
            showShelf(true)
        }
    }

    function togglePair() {
        if (!split) return
        pageOffset = rightTab.engine.parallelPosition(false) - leftTab.engine.parallelPosition(false)
        paired = !paired
        if (paired && parallel.byContent) parallel.follow(activeTab === leftTab)
        if (paired) showToast(parallel.byContent ? qsTranslate("MoRead", "已按正文位置和对照点联动") : qsTranslate("MoRead", "已保持当前页差，翻页和滚动将联动"), "columns_2")
    }

    function openParallel() { if (split) parallel.open() }

    function syncFrom(tab) {
        if (!split || !paired || tab !== activeTab || view !== "reader" || dividerMouse.pressed) return
        parallel.follow(tab === leftTab)
    }

    function closeTab(tab, discardForm = false) {
        if (!tab || tabs.indexOf(tab) < 0 || !tab.pane.prepareToLeave(false)) return false
        if (!discardForm && tab.engine.pdfInfo.changed) {
            focusTab(tab)
            if (!tab.pane.guardPdf(false)) return false
        }
        let idx = tabs.indexOf(tab)
        let survivor = tab === leftTab ? rightTab : (tab === rightTab ? leftTab : null)
        if (tab === pendingSplit) pendingSplit = null
        if (tab === leftTab || tab === rightTab) {
            paired = false
            leftTab = null
            rightTab = null
        }
        let remainder = tabs.filter(t => t !== tab)
        if (tab === activeTab) activeTab = survivor || remainder[Math.min(idx, remainder.length - 1)] || null
        tabs = remainder
        tab.visible = false
        tab.engine.closeBook()
        tab.destroy()
        if (!activeTab || view === "library") showShelf(!!pendingSplit)
        else focusTab(activeTab)
        return true
    }

    function closeReader() { closeTab(activeTab) }

    function releaseBooks(ids) {
        for (let tab of tabs.slice()) {
            if (ids && ids.indexOf(tab.pane.bookId) === -1) continue
            if (!closeTab(tab)) return false
        }
        return true
    }

    onClosing: (event) => {
        for (let tab of tabs) {
            if (tab.engine.pdfInfo.changed) {
                focusTab(tab)
                tab.pane.guardPdf(true)
                event.accepted = false
                return
            }
            if (!tab.pane.prepareToLeave(true)) {
                event.accepted = false
                return
            }
        }
        for (let tab of tabs) tab.engine.closeBook()
    }

    onActiveChanged: {
        if (active && view === "library" && libraryPage && !libraryPage.dialogVisible && !libraryPage.batchMode)
            library.refreshIfChanged()
        updateSessions()
        if (!active && currentPane) currentPane.flushMargin()
    }

    function importFiles(urls, linked, openFirst) {
        if (!urls || urls.length === 0)
            return
        var arr = []
        for (var i = 0; i < urls.length; ++i)
            arr.push(urls[i])
        if (!library.startImport(arr, !!linked, !!openFirst) && !library.loadError)
            toast.show(qsTranslate("MoRead", "已有导入任务，请稍后再试"), "info")
    }

    function reportImport(res) {
        var summary = []
        if (res.canceled) summary.push(qsTranslate("MoRead", "已取消后续导入"))
        if (res.added > 0) summary.push((res.linked ? qsTranslate("MoRead", "已引用 ") : qsTranslate("MoRead", "已导入 ")) + res.added + qsTranslate("MoRead", " 本"))
        if (res.duplicates > 0) summary.push(qsTranslate("MoRead", "已跳过 ") + res.duplicates + qsTranslate("MoRead", " 本重复图书"))
        if (res.failed > 0) summary.push(res.failed + qsTranslate("MoRead", " 个文件未导入"))
        if (res.openFirst && !res.canceled && res.firstId) {
            appWindow.openBook(res.firstId)
            if (res.failed === 0 && res.added + res.duplicates === 1)
                return
        }
        if (res.failed > 0) {
            importReport.summary = summary.join("，")
            importReport.errors = res.errors
            importReport.open()
        } else {
            toast.show(summary.join("，") || qsTranslate("MoRead", "未找到支持的图书文件"), res.added ? "circle_check" : "info")
        }
    }

    function showToast(message, iconName) {
        toast.show(message, iconName || "info")
    }

    function openDictionary() {
        if (view !== "library") showShelf()
        if (view === "library") libraryPage.openDictionary()
    }

    function showSettings(section = 0) { preferences.show(section) }

    function inspectDocument(engine = null, path = "") {
        inspectionLoader.active = true
        if (inspectionLoader.item)
            inspectionLoader.item.begin(engine || appWindow.primaryEngine, !!engine, path)
    }
    readonly property bool inspecting: !!inspectionLoader.item && inspectionLoader.item.visible
    Loader {
        id: inspectionLoader
        active: false
        sourceComponent: DocumentInspection {
            onClosed: Qt.callLater(() => { if (!appWindow.inspecting) inspectionLoader.active = false })
        }
    }
    Shortcut {
        sequence: "Ctrl+Shift+I"
        enabled: appWindow.tabsEnabled && (appWindow.view === "library" || (appWindow.currentPane && appWindow.currentPane.canUseShortcuts))
        onActivated: appWindow.inspectDocument(appWindow.view === "reader" ? appWindow.activeTab.engine : null)
    }

    function checkForUpdates() {
        updateDialog.open()
        library.updates.check()
    }

    function showPanel(name) {
        if (!appWindow.readerItem())
            return
        if (!name || name.length === 0)
            appWindow.readerItem().closePanel()
        else if (appWindow.readerItem().activePanel !== name)
            appWindow.readerItem().togglePanel(name)
    }

    function searchFor(query) {
        if (appWindow.readerItem())
            appWindow.readerItem().searchFor(query)
    }

    function toggleFullscreen() {
        if (appWindow.visibility === Window.FullScreen) {
            appWindow.visibility = appWindow.beforeFullscreen
        } else {
            appWindow.beforeFullscreen = appWindow.visibility === Window.Maximized ? Window.Maximized : Window.Windowed
            appWindow.visibility = Window.FullScreen
        }
    }

    Shortcut {
        sequence: "F11"
        onActivated: appWindow.toggleFullscreen()
    }

    Connections {
        target: library
        function onFileCreated(label, path) {
            toast.show(label + " · " + path, "file_text", path)
        }
        function onImportFinished(result) { appWindow.reportImport(result) }
        function onErrorOccurred(message) {
            appWindow.showToast(message, "info")
        }
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.bg
    }

    // ------------------------------- Library -------------------------------
    AppSettings { id: preferences; host: appWindow }
    Shortcut { sequence: "Ctrl+,"; enabled: appWindow.tabsEnabled; onActivated: appWindow.showSettings() }
    UpdateDialog {
        id: updateDialog
        checker: library.updates
    }
    LibraryPage {
        id: libraryPage
        updateOpen: updateDialog.visible || preferences.visible || appWindow.inspecting
        onInspectionRequested: path => appWindow.inspectDocument(null, path)
        onSettingsRequested: appWindow.showSettings()
        onCheckUpdatesRequested: appWindow.checkForUpdates()
        releaseBooks: (ids) => appWindow.releaseBooks(ids)
        anchors.top: workspaceBar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        visible: appWindow.view === "library"
        opacity: visible ? 1.0 : 0.0
        Behavior on opacity { NumberAnimation { duration: 220 } }
        onOpenBookRequested: (id) => appWindow.openBook(id)
        onStudyJumpRequested: (entry) => {
            appWindow.openBook(entry.bookId)
            if (!appWindow.readerItem() || appWindow.currentBookId !== entry.bookId) return
            const pane = appWindow.readerItem()
            if (entry.type === "structure") pane.locateStructure(entry)
            else if (entry.type === "margin") pane.marginOpen = true
            else if (entry.id) pane.reader.goToAnnotation(entry.id)
        }
        onSearchMatchRequested: (id, query, chapter) => {
            appWindow.openBook(id)
            if (appWindow.readerItem() && appWindow.currentBookId === id)
                appWindow.readerItem().openSearchMatch(query, chapter)
        }
        onImportRequested: (urls, linked, openFirst) => appWindow.importFiles(urls, linked, openFirst)
        onToast: (message, iconName) => appWindow.showToast(message, iconName)
    }

    // ------------------------------- Reader -------------------------------
    ParallelReading { id: parallel; host: appWindow }
    WorkspaceBar {
        id: workspaceBar
        host: appWindow
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        visible: appWindow.tabs.length > 0 &&
                 (appWindow.view === "library" || appWindow.split || !appWindow.activeTab || !appWindow.activeTab.engine.focusMode)
        height: visible ? 42 : 0
    }

    Item {
        id: workspace
        anchors.top: workspaceBar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        visible: appWindow.view === "reader"
        readonly property real splitX: Math.round(Math.max(394, Math.min(width - 404, (width - 10) * appWindow.dividerFraction)))
        Rectangle {
            visible: appWindow.split
            x: workspace.splitX
            width: 10
            height: parent.height
            color: Theme.bgDeep
            z: 5
            Rectangle {
                anchors.centerIn: parent
                height: 54
                radius: 2
                width: 4
                color: dividerMouse.containsMouse || dividerMouse.pressed ? Theme.accent : Theme.faint
            }
            MouseArea {
                id: dividerMouse
                objectName: "splitDivider"
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.SplitHCursor
                onPositionChanged: (mouse) => {
                    if (pressed) {
                        let x = mapToItem(workspace, mouse.x, mouse.y).x
                        appWindow.dividerFraction = Math.max(394, Math.min(workspace.width - 404, x - 5)) / (workspace.width - 10)
                    }
                }
                onDoubleClicked: appWindow.dividerFraction = 0.5
            }
        }
    }

    Component {
        id: tabFactory
        Item {
            id: tabHost
            required property bool primary
            readonly property var engine: primary ? appWindow.primaryEngine : appWindow.primaryEngine.createSession(tabHost)
            readonly property alias pane: content
            readonly property bool inPair: appWindow.split && (tabHost === appWindow.leftTab || tabHost === appWindow.rightTab)
            x: inPair && tabHost === appWindow.rightTab ? workspace.splitX + 10 : 0
            width: inPair ? (tabHost === appWindow.leftTab ? workspace.splitX : workspace.width - x) : workspace.width
            height: workspace.height
            visible: appWindow.split ? inPair : tabHost === appWindow.activeTab
            clip: true
            ReaderPage {
                id: content
                anchors.fill: parent
                reader: tabHost.engine
                currentPane: tabHost === appWindow.activeTab && !parallel.visible && !updateDialog.visible && !preferences.visible && !appWindow.inspecting
                onInspectionRequested: appWindow.inspectDocument(tabHost.engine)
                onSettingsRequested: which => appWindow.showSettings(which)
                inSplit: tabHost.inPair
                onCheckUpdatesRequested: appWindow.checkForUpdates()
                onPaneActivated: appWindow.focusTab(tabHost, false)
                onBackRequested: appWindow.closeTab(tabHost)
                onDiscardPdfApproved: (windowClose) => {
                    if (appWindow.closeTab(tabHost, true) && windowClose) Qt.callLater(appWindow.close)
                }
                onShelfRequested: appWindow.showShelf()
                onToast: (message, iconName) => appWindow.showToast(message, iconName)
                onFullscreenRequested: appWindow.toggleFullscreen()
            }
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                height: 2
                color: Theme.accent
                visible: tabHost.inPair && content.currentPane
            }
            Connections {
                target: tabHost.engine
                function onPageNavigated() { appWindow.syncFrom(tabHost) }
                function onReadingScrolled() { appWindow.syncFrom(tabHost) }
                function onPaginationChanged() {
                    if (appWindow.split && appWindow.paired && !parallel.byContent && !parallel.moving
                            && (appWindow.leftTab === tabHost || appWindow.rightTab === tabHost))
                        appWindow.pageOffset = appWindow.rightTab.engine.parallelPosition(false) - appWindow.leftTab.engine.parallelPosition(false)
                }
            }
        }
    }

    Shortcut { sequence: "Ctrl+T"; enabled: appWindow.tabsEnabled; onActivated: appWindow.showShelf() }
    Shortcut { sequence: "Ctrl+W"; enabled: appWindow.tabsEnabled && appWindow.view === "reader"; onActivated: appWindow.closeReader() }
    Shortcut { sequence: "Ctrl+Tab"; enabled: appWindow.tabsEnabled; onActivated: appWindow.cycleTab(1) }
    Shortcut { sequence: "Ctrl+Shift+Tab"; enabled: appWindow.tabsEnabled; onActivated: appWindow.cycleTab(-1) }
    Shortcut { sequence: "Ctrl+\\"; enabled: appWindow.tabsEnabled && !!appWindow.activeTab; onActivated: appWindow.toggleSplit() }
    Shortcut {
        sequence: "Ctrl+O"
        enabled: appWindow.view === "reader" && appWindow.currentPane && appWindow.currentPane.canUseShortcuts
                 && !library.busy && !importReport.visible
        onActivated: libraryPage.openImportDialog()
    }

    Popup {
        id: progressPopup
        visible: library.busy && library.importStatus.length > 0
        modal: true
        focus: true
        closePolicy: Popup.NoAutoClose
        anchors.centerIn: Overlay.overlay
        width: Math.min(420, appWindow.width - 80)
        padding: 22
        background: Rectangle { radius: 16; color: Theme.surface; border.width: 1; border.color: Theme.line }
        Overlay.modal: Rectangle { color: "#661A1208" }
        contentItem: ColumnLayout {
            spacing: 14
            Text {
                Layout.fillWidth: true
                text: library.importStatus
                textFormat: Text.PlainText
                elide: Text.ElideMiddle
                color: Theme.ink
                font { family: Theme.uiFont; pixelSize: 14 }
            }
            ProgressBar { Layout.fillWidth: true; indeterminate: progressPopup.visible }
            PillButton {
                objectName: "cancelImport"
                compact: true
                primary: false
                outline: true
                text: qsTranslate("MoRead", "取消导入")
                Layout.alignment: Qt.AlignRight
                onClicked: library.cancelImport()
            }
        }
    }

    Popup {
        id: importReport
        property string summary: ""
        property var errors: []
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        anchors.centerIn: Overlay.overlay
        width: Math.min(560, appWindow.width - 80)
        height: Math.min(400, appWindow.height - 70)
        padding: 22
        background: Rectangle { radius: 16; color: Theme.surface; border.width: 1; border.color: Theme.line }
        Overlay.modal: Rectangle { color: "#661A1208" }
        contentItem: ColumnLayout {
            spacing: 14
            Text {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: importReport.summary
                color: Theme.ink
                font { family: Theme.uiFont; pixelSize: 16; weight: Font.DemiBold }
            }
            ListView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 10
                boundsBehavior: Flickable.StopAtBounds
                model: importReport.errors
                ScrollBar.vertical: ScrollBar {}
                delegate: Text {
                    width: ListView.view.width - 16
                    text: modelData
                    textFormat: Text.PlainText
                    color: Theme.inkSoft
                    wrapMode: Text.Wrap
                    font { family: Theme.uiFont; pixelSize: 13 }
                }
            }
            PillButton {
                objectName: "closeImportReport"
                Layout.alignment: Qt.AlignRight
                text: qsTranslate("MoRead", "知道了")
                compact: true
                onClicked: importReport.close()
            }
        }
    }

    // Drag & drop import overlay.
    Rectangle {
        anchors.fill: parent
        visible: appWindow.dropActive
        color: "#E6F4F0E7"
        z: 950

        Rectangle {
            anchors.fill: parent
            anchors.margins: 22
            radius: 22
            color: "transparent"
            border.width: 2
            border.color: Theme.accent
        }

        Column {
            anchors.centerIn: parent
            spacing: 14
            Rectangle {
                anchors.horizontalCenter: parent.horizontalCenter
                width: 86
                height: 86
                radius: 43
                color: Theme.accentSoft
                Icon { anchors.centerIn: parent; name: "upload"; size: 38; color: Theme.accent }
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTranslate("MoRead", "松开鼠标，把书放进书架")
                color: Theme.ink
                font.family: Theme.displayFont
                font.pixelSize: 30
                font.weight: Font.DemiBold
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTranslate("MoRead", "支持 EPUB · PDF · MOBI · TXT · FB2 · DOCX · Markdown · HTML · CBZ")
                color: Theme.muted
                font.family: Theme.uiFont
                font.pixelSize: 14
            }
        }
    }

    DropArea {
        enabled: !library.busy && !importReport.visible && !libraryPage.dialogVisible && !(appWindow.readerItem() && appWindow.readerItem().dialogOpen)
        anchors.fill: parent
        z: 960
        onEntered: (drag) => {
            if (drag.hasUrls)
                appWindow.dropActive = true
            drag.accept(Qt.CopyAction)
        }
        onExited: appWindow.dropActive = false
        onDropped: (drop) => {
            appWindow.dropActive = false
            if (drop.hasUrls)
                appWindow.importFiles(drop.urls)
            drop.accept(Qt.CopyAction)
        }
    }

    Toast {
        id: toast
        onOpenFolder: (path) => {
            if (!library.openOutputFolder(path))
                toast.show(qsTranslate("MoRead", "无法打开文件夹，文件已保存到 ") + path, "info")
        }
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 24
        z: 1000
    }

    Component.onCompleted: {
        if (fitDesktop && (initialDesktop.width < 1050 || initialDesktop.height < 670))
            showMaximized()
        libraryPage.forceActiveFocus()
        if (typeof startupBookId !== "undefined" && startupBookId.length > 0)
            appWindow.openBook(startupBookId)
    }
}
