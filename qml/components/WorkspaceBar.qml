import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: bar
    required property var host
    readonly property var palette: host.activeTab && host.view === "reader" ? host.activeTab.engine.themeColors : null
    readonly property color foreground: palette ? palette.text : Theme.ink
    readonly property color tone: palette ? palette.accent : Theme.accent
    readonly property color paper: palette ? palette.paper : Theme.surface
    readonly property color hoverTone: Qt.rgba(tone.r, tone.g, tone.b, 0.13)
    color: palette ? palette.bg : Theme.bgDeep
    enabled: host.tabsEnabled

    function reveal() {
        Qt.callLater(function() {
            let at = bar.host.tabs.indexOf(bar.host.activeTab)
            if (at >= 0) tabsView.positionViewAtIndex(at, ListView.Contain)
        })
    }

    component BarButton: IconButton {
        buttonSize: 32
        iconSize: 17
        iconColor: bar.foreground
        hoverBg: bar.hoverTone
        activeColor: bar.tone
        activeBg: bar.paper
        radius: 8
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 10
        anchors.rightMargin: 10
        spacing: 5

        ReaderAction {
            objectName: "workspaceShelf"
            selected: bar.host.view === "library"
            tones: bar.palette || ({paper: Theme.surface, accent: Theme.accent, text: Theme.ink, dark:false})
            symbol: "library"
            text: qsTranslate("MoRead", "书架")
            hint: qsTranslate("MoRead", "书架 · 打开另一本书 (Ctrl+T)")
            onClicked: bar.host.showShelf()
        }
        ListView {
            id: tabsView
            Layout.fillWidth: true
            Layout.preferredHeight: 34
            clip: true
            orientation: ListView.Horizontal
            boundsBehavior: Flickable.StopAtBounds
            model: bar.host.tabs
            spacing: 4
            WheelHandler {
                onWheel: (event) => {
                    let delta = event.angleDelta.y || event.angleDelta.x
                    tabsView.contentX = Math.max(0, Math.min(tabsView.contentWidth - tabsView.width, tabsView.contentX - delta))
                }
            }
            delegate: Rectangle {
                id: tab
                required property var modelData
                required property int index
                readonly property bool chosen: bar.host.view === "reader" && modelData === bar.host.activeTab
                readonly property bool inPair: bar.host.split && (modelData === bar.host.leftTab || modelData === bar.host.rightTab)
                readonly property string title: modelData && modelData.engine ? modelData.engine.title || qsTranslate("MoRead", "未打开的图书") : ""
                objectName: "bookTab_" + index
                radius: 8
                height: 34
                width: Math.min(320, Math.max(146, Math.floor(tabsView.width / Math.max(1, tabsView.count)) - 4))
                color: chosen ? bar.paper : (inPair || tabMouse.containsMouse ? bar.hoverTone : "transparent")
                border.width: activeFocus ? 1 : 0
                border.color: bar.tone
                activeFocusOnTab: true
                Accessible.role: Accessible.PageTab
                Accessible.name: title
                Accessible.selected: chosen
                Accessible.onPressAction: bar.host.focusTab(modelData)
                Keys.onReturnPressed: bar.host.focusTab(modelData)
                MouseArea {
                    id: tabMouse
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton | Qt.MiddleButton
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: (mouse) => {
                        if (mouse.button === Qt.MiddleButton) bar.host.closeTab(tab.modelData)
                        else bar.host.focusTab(tab.modelData)
                    }
                    ToolTip.visible: containsMouse
                    ToolTip.delay: 450
                    ToolTip.text: tab.title
                }
                Icon {
                    id: symbol
                    visible: !tab.inPair
                    name: "book_open"
                    size: 15
                    color: tab.chosen ? bar.tone : bar.foreground
                    anchors.left: parent.left
                    anchors.leftMargin: 10
                    anchors.verticalCenter: parent.verticalCenter
                }
                Text {
                    anchors.centerIn: symbol
                    visible: tab.inPair
                    text: tab.modelData === bar.host.leftTab ? qsTranslate("MoRead", "左") : qsTranslate("MoRead", "右")
                    color: bar.tone
                    font { family: Theme.uiFont; pixelSize: 11; weight: Font.Bold }
                }
                Text {
                    anchors.left: symbol.right
                    anchors.leftMargin: 8
                    anchors.right: closeBtn.left
                    anchors.rightMargin: 4
                    anchors.verticalCenter: parent.verticalCenter
                    text: tab.title
                    textFormat: Text.PlainText
                    color: tab.chosen ? bar.tone : bar.foreground
                    elide: Text.ElideRight
                    font { family: Theme.uiFont; pixelSize: 12; weight: tab.chosen ? Font.DemiBold : Font.Normal }
                }
                BarButton {
                    id: closeBtn
                    anchors.right: parent.right
                    anchors.rightMargin: 5
                    anchors.verticalCenter: parent.verticalCenter
                    buttonSize: 23
                    iconSize: 14
                    icon: "x"
                    objectName: "closeTab_" + tab.index
                    tooltip: qsTranslate("MoRead", "关闭标签 · ") + tab.title
                    onClicked: bar.host.closeTab(tab.modelData)
                }
            }
        }
        Text {
            visible: !!bar.host.pendingSplit
            text: qsTranslate("MoRead", "从书架选择右侧图书")
            color: bar.tone
            font { family: Theme.uiFont; pixelSize: 12; weight: Font.DemiBold }
        }
        BarButton {
            objectName: "newTab"
            icon: "plus"
            tooltip: qsTranslate("MoRead", "新标签 · 从书架打开 (Ctrl+T)")
            onClicked: bar.host.showShelf()
        }
        BarButton {
            visible: bar.host.split && bar.host.view === "reader"
            icon: "exchange"
            tooltip: qsTranslate("MoRead", "互换左右位置")
            onClicked: {
                let left = bar.host.leftTab
                bar.host.leftTab = bar.host.rightTab
                bar.host.rightTab = left
                bar.host.pageOffset = -bar.host.pageOffset
            }
        }
        BarButton {
            visible: bar.host.split && bar.host.view === "reader"
            objectName: "parallelOptions"
            icon: "languages"
            tooltip: qsTranslate("MoRead", "双语对照 · 记住对应段落与设置联动方式")
            onClicked: bar.host.openParallel()
        }
        BarButton {
            visible: bar.host.split && bar.host.view === "reader"
            objectName: "syncPanes"
            icon: "link"
            active: bar.host.paired
            tooltip: active ? qsTranslate("MoRead", "暂停翻页和滚动联动") : qsTranslate("MoRead", "启用翻页和滚动联动")
            onClicked: bar.host.togglePair()
        }
        BarButton {
            objectName: "splitView"
            icon: "columns_2"
            active: bar.host.split || !!bar.host.pendingSplit
            tooltip: (active ? qsTranslate("MoRead", "结束对照") : qsTranslate("MoRead", "左右分屏对照")) + " (Ctrl+\\)"
            onClicked: bar.host.toggleSplit()
        }
    }
}
