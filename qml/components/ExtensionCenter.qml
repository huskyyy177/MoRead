import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as Dialogs

Item {
    id: root
    required property var engine
    readonly property var manager: library.extensions
    readonly property bool opened: panel.visible || chooser.visible || preview.visible
    readonly property bool canSelect: engine.hasSelection && !engine.selectedIsImage
    property bool managing: false
    property string result: ""
    property var removing: ({})
    readonly property var options: {
        const list = managing ? manager.installed : manager.commands
        const word = query.text.trim().toLowerCase()
        return list.filter(e => !word || [e.name, e.plugin, e.effect, e.description].join(" ").toLowerCase().includes(word))
    }
    signal completed(string message)
    signal searchRequested(string query)
    signal inspectionRequested()
    function resetMode(value) {
        managing = value
        result = ""
        query.clear()
        list.currentIndex = 0
        query.forceActiveFocus()
    }
    function open() {
        manager.refresh()
        panel.open()
        resetMode(false)
    }
    function run(action) {
        if (!action || managing) return
        const reply = manager.execute(engine, action.key)
        if (reply.done) {
            panel.close()
            if (reply.intent === "inspect") { inspectionRequested(); return }
            if (reply.intent === "search") { searchRequested(reply.query); return }
            completed(reply.message)
        } else result = reply.message
    }
    component Surface: Popup {
        anchors.centerIn: Overlay.overlay
        padding: 18
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        background: Rectangle { radius: 14; color: Theme.surface; border.color: Theme.line }
        Overlay.modal: Rectangle { color: "#61201F18" }
    }
    component Title: Text {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        textFormat: Text.PlainText
        elide: Text.ElideRight
        color: Theme.ink
        font { family: Theme.uiFont; pixelSize: 14; weight: Font.DemiBold }
    }
    component Small: Title { font.pixelSize: 12; font.weight: Font.Normal; color: Theme.muted }
    component ButtonSmall: PillButton { compact: true; primary: false; outline: true }
    Surface {
        id: panel
        width: Math.min(640, Overlay.overlay.width - 30)
        height: Math.min(560, Overlay.overlay.height - 30)
        onOpened: query.forceActiveFocus()
        onClosed: { root.result = ""; root.manager.discard() }
        contentItem: ColumnLayout {
            spacing: 10
            RowLayout {
                Layout.fillWidth: true
                Title { text: root.managing ? qsTranslate("MoRead", "扩展管理") : qsTranslate("MoRead", "阅读扩展"); font.pixelSize: 19 }
                ButtonSmall {
                    objectName: "extensionManage"
                    text: root.managing ? qsTranslate("MoRead", "返回操作") : qsTranslate("MoRead", "管理扩展")
                    onClicked: root.resetMode(!root.managing)
                }
                PillButton {
                    text: qsTranslate("MoRead", "安装本地扩展…")
                    compact: true
                    onClicked: chooser.open()
                }
                IconButton { tooltip: qsTranslate("MoRead", "关闭扩展面板"); icon: "x"; onClicked: panel.close() }
            }
            TextField {
                id: query
                objectName: "extensionFilter"
                Layout.fillWidth: true
                implicitHeight: 38
                leftPadding: 12
                color: Theme.ink
                placeholderTextColor: Theme.muted
                selectByMouse: true
                font { family: Theme.uiFont; pixelSize: 14 }
                placeholderText: root.managing ? qsTranslate("MoRead", "筛选已安装的扩展") : qsTranslate("MoRead", "搜索操作，用上下键选择，回车执行")
                Accessible.name: placeholderText
                background: Rectangle { radius: 9; color: Theme.bg; border.color: parent.activeFocus ? Theme.accent : Theme.line }
                Keys.onUpPressed: list.decrementCurrentIndex()
                Keys.onDownPressed: list.incrementCurrentIndex()
                onTextChanged: { list.currentIndex = 0; root.result = "" }
                onAccepted: root.run(root.options[Math.max(0, list.currentIndex)])
            }
            Small {
                text: root.manager.error || (root.managing
                    ? qsTranslate("MoRead", "只读取声明式 JSON。扩展没有运行脚本、连接网络和指定读写路径的权限。")
                    : root.canSelect ? qsTranslate("MoRead", "已选  ·  ") + root.engine.selectedText.replace(/\s+/g," ").slice(0,100)
                    : qsTranslate("MoRead", "选择文字后可使用摘录、标注和术语操作。"))
                color: root.manager.error ? Theme.danger : Theme.muted
            }
            ListView {
                id: list
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 5
                model: root.options
                keyNavigationWraps: true
                ScrollBar.vertical: ScrollBar {}
                delegate: Rectangle {
                    id: row
                    required property int index
                    required property var modelData
                    readonly property bool applicable: root.managing ||
                       ((!modelData.formats || !modelData.formats.length || modelData.formats.includes(root.engine.formatLabel.toUpperCase()))
                        && (!modelData.layout || (modelData.layout === "fixed") === !!root.engine.fixedLayout))
                    readonly property bool usable: root.managing || (applicable && (!modelData.needsText || root.canSelect)
                                                          && (modelData.kind !== "style" || !root.engine.fixedLayout))
                    readonly property bool isActive: !root.managing && root.engine.extensionStyle === modelData.key
                    width: ListView.view.width - 12
                    height: root.managing ? 80 : 60
                    radius: 10
                    color: ListView.isCurrentItem ? Theme.accentSoft : Theme.bg
                    TapHandler { onTapped: { list.currentIndex = row.index; query.forceActiveFocus() } }
                    RowLayout {
                        anchors.fill: parent
                        anchors.margins: 10
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 3
                            Title {
                                text: root.managing ? row.modelData.name + "  " + row.modelData.version
                                                    : row.modelData.name + (row.isActive ? qsTranslate("MoRead", "（已应用）") : "")
                            }
                            Small {
                                text: root.managing ? row.modelData.description || "" : [row.modelData.plugin, row.modelData.effect,
                                     !row.applicable ? qsTranslate("MoRead", "不适用于本书") : !row.usable ? row.modelData.kind === "style" ? qsTranslate("MoRead", "仅可重排书籍") : qsTranslate("MoRead", "需要选中文字") : ""].filter(Boolean).join("  ·  ")
                            }
                            Small { visible: root.managing; text: (row.modelData.items || []).join("  /  ") }
                        }
                        ButtonSmall {
                            objectName: "extensionAction" + row.index
                            text: root.managing ? row.modelData.enabled ? qsTranslate("MoRead", "停用") : qsTranslate("MoRead", "启用") : row.isActive ? qsTranslate("MoRead", "还原") : qsTranslate("MoRead", "执行")
                            enabled: row.usable
                            Accessible.name: text + " " + row.modelData.name
                            onClicked: root.managing ? root.manager.setEnabled(row.modelData.id, !row.modelData.enabled) : root.run(row.modelData)
                        }
                        ButtonSmall {
                            text: qsTranslate("MoRead", "移除")
                            visible: root.managing && !row.modelData.builtin
                            Accessible.name: qsTranslate("MoRead", "移除 ") + row.modelData.name
                            onClicked: { root.removing = row.modelData; preview.open() }
                        }
                    }
                }
                Small {
                    visible: list.count === 0
                    text: qsTranslate("MoRead", "没有匹配的操作，请检查筛选内容或启用扩展。")
                    anchors.centerIn: parent
                }
            }
            ScrollView {
                visible: root.result.length > 0
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(144, response.implicitHeight)
                clip: true
                TextArea {
                    id: response
                    text: root.result
                    color: Theme.ink
                    textFormat: TextEdit.PlainText
                    wrapMode: TextEdit.Wrap
                    font { family: Theme.uiFont; pixelSize: 15 }
                    readOnly: true
                    selectByKeyboard: true
                    selectByMouse: true
                    Accessible.name: qsTranslate("MoRead", "操作结果")
                    background: Rectangle { radius: 8; color: Theme.bg }
                }
            }
        }
    }
    Dialogs.FileDialog {
        id: chooser
        title: qsTranslate("MoRead", "选择阅读扩展")
        nameFilters: [qsTranslate("MoRead", "MoRead 扩展 (*.moread.json)"), "JSON (*.json)"]
        onAccepted: {
            root.resetMode(true)
            root.removing = ({})
            if (root.manager.inspect(String(selectedFile))) preview.open()
        }
    }
    Surface {
        id: preview
        readonly property bool deleting: !!root.removing.id
        readonly property var item: deleting ? root.removing : root.manager.preview
        width: Math.min(480, panel.width)
        height: Math.min(450, panel.height)
        onClosed: { root.removing = ({}); root.manager.discard() }
        contentItem: ColumnLayout {
            spacing: 12
            Title { text: (preview.deleting ? qsTranslate("MoRead", "移除扩展  ·  ") : qsTranslate("MoRead", "安装扩展  ·  ")) + (preview.item.name || ""); font.pixelSize: 18 }
            Small { text: [preview.item.id,preview.item.version,preview.item.author,preview.item.schema].filter(Boolean).join("  ·  ") }
            Small {
                visible: !preview.deleting
                text: qsTranslate("MoRead", "本地权限 · %1").arg((preview.item.permissions || []).join("   ") || qsTranslate("MoRead", "无"))
                wrapMode: Text.Wrap
                color: Theme.accent
                maximumLineCount: 5
            }
            Small {
                wrapMode: Text.Wrap
                maximumLineCount: 3
                text: preview.deleting ? qsTranslate("MoRead", "仅移除本机安装的扩展，保留已经创建的笔记、文件和原始安装包。")
                      : preview.item.replaces ? qsTranslate("MoRead", "已安装同标识的扩展。继续会替换原来的版本。") : preview.item.description || ""
            }
            ScrollView {
                Layout.fillHeight: true
                Layout.fillWidth: true
                clip: true
                TextArea {
                    readOnly: true
                    textFormat: TextEdit.PlainText
                    wrapMode: TextEdit.Wrap
                    text: (preview.item.items || []).join("\n")
                    color: Theme.ink
                    font { family: Theme.uiFont; pixelSize: 14 }
                    background: Rectangle { radius: 8; color: Theme.bg }
                }
            }
            Small { visible: !!root.manager.error; text: root.manager.error; color: Theme.danger }
            RowLayout {
                Item { Layout.fillWidth: true }
                ButtonSmall { text: qsTranslate("MoRead", "取消"); onClicked: preview.close() }
                PillButton {
                    text: preview.deleting ? qsTranslate("MoRead", "确认移除") : preview.item.replaces ? qsTranslate("MoRead", "替换并启用") : qsTranslate("MoRead", "安装并启用")
                    compact: true
                    onClicked: {
                        if (preview.deleting ? root.manager.remove(preview.item.id) : root.manager.install()) preview.close()
                    }
                }
            }
        }
    }
}
