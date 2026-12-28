import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: root
    readonly property var client: library.catalog
    readonly property bool opened: panel.visible || confirm.visible
    readonly property bool working: client.busy || library.busy
    readonly property var review: client.review
    readonly property bool inspected: !!review.bookId && review.bookId === bookId
    property int section: 0
    property var available: []
    property string bookId: ""
    property var releaseBooks: (ids) => true

    function open() {
        panel.open()
        change(0)
    }
    function clearSession() {
        if (!working) client.reset()
    }
    function change(next) {
        clearSession()
        section = next
        term.clear()
        if (next === 2) chooseBooks()
        address.forceActiveFocus()
    }
    function chooseBooks() {
        clearSession()
        available = library.citationBooks(filter.text)
        book.currentIndex = 0
        bookId = available.length ? available[0].id : ""
    }
    function useAddress(url) {
        if (address.text !== url) {
            clearSession()
            user.clear()
            secret.clear()
            address.text = url
        }
    }
    function readRemote() {
        if (!releaseBooks([bookId])) { panel.close(); return }
        strategy.currentIndex = 0
        client.inspect(bookId, address.text, user.text, secret.text)
    }
    function connectSource() {
        if (working || address.text.trim().length === 0) return
        if (section !== 2) client.browse(address.text, user.text, secret.text, section === 1)
        else if (bookId.length) readRemote()
    }

    Connections {
        target: root.client
        function onImporting() { panel.close() }
    }
    Timer { id: delay; interval: 180; onTriggered: root.chooseBooks() }

    component Sheet: Popup {
        anchors.centerIn: Overlay.overlay
        padding: 18
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        background: Rectangle { radius: 16; color: Theme.surface; border.color: Theme.line }
        Overlay.modal: Rectangle { color: "#61201F18" }
    }
    component LabelText: Text {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        elide: Text.ElideRight
        color: Theme.ink
        textFormat: Text.PlainText
        font { family: Theme.uiFont; pixelSize: 14 }
    }
    component Caption: LabelText { font.pixelSize: 12; color: Theme.muted }
    component Mini: PillButton { compact: true; primary: false; outline: true }
    component Input: TextField {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        implicitHeight: 35
        leftPadding: 12
        selectByMouse: true
        color: Theme.ink
        placeholderTextColor: Theme.muted
        font { family: Theme.uiFont; pixelSize: 14 }
        Accessible.name: placeholderText
        background: Rectangle { radius: 9; color: Theme.bg; border.color: parent.activeFocus ? Theme.accent : Theme.line }
    }
    component Dropdown: ComboBox {
        Layout.minimumWidth: 0
        implicitHeight: 35
        font { family: Theme.uiFont; pixelSize: 13 }
        contentItem: Text {
            text: parent.displayText
            color: Theme.ink
            textFormat: Text.PlainText
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter
            leftPadding: 8
            rightPadding: parent.indicator.width + 10
            font: parent.font
        }
        background: Rectangle { radius: 9; color: Theme.bg; border.color: parent.activeFocus ? Theme.accent : Theme.line }
    }
    Sheet {
        id: panel
        objectName: "catalogCenter"
        width: Math.min(780, Overlay.overlay.width - 30)
        height: Math.min(622, Overlay.overlay.height - 24)
        onClosed: {
            delay.stop()
            user.clear()
            secret.clear()
            address.clear()
            filter.clear()
            term.clear()
            root.client.reset()
            root.available = []
            root.bookId = ""
        }
        contentItem: ColumnLayout {
            spacing: panel.height < 500 ? 7 : 12
            RowLayout {
                Layout.fillWidth: true
                LabelText { text: qsTranslate("MoRead", "网络书库"); font.pixelSize: 19; font.weight: Font.DemiBold }
                Repeater {
                    model: [qsTranslate("MoRead", "OPDS 书目"), qsTranslate("MoRead", "WebDAV 文件"), qsTranslate("MoRead", "阅读记录")]
                    delegate: PillButton {
                        required property int index
                        required property string modelData
                        objectName: "catalogTab" + index
                        text: modelData
                        compact: true
                        enabled: !root.working
                        primary: root.section === index
                        onClicked: root.change(index)
                    }
                }
                IconButton { tooltip: qsTranslate("MoRead", "关闭并清除登录信息"); icon: "x"; onClicked: panel.close() }
            }
            RowLayout {
                Layout.fillWidth: true
                enabled: !root.working
                Input {
                    id: address
                    objectName: "catalogAddress"
                    placeholderText: root.section === 0 ? qsTranslate("MoRead", "OPDS 目录地址") : qsTranslate("MoRead", "WebDAV 文件夹地址（HTTPS）")
                    onTextEdited: {
                        root.clearSession()
                        if (secret.text.length) secret.clear()
                    }
                    onAccepted: root.connectSource()
                }
                Dropdown {
                    id: history
                    Layout.preferredWidth: 110
                    model: root.client.sources
                    displayText: qsTranslate("MoRead", "常用地址")
                    enabled: count > 0
                    Accessible.name: displayText
                    onActivated: (index) => root.useAddress(model[index])
                    popup.width: Math.min(430, panel.availableWidth - 200)
                    popup.x: -popup.width + width
                }
                IconButton {
                    readonly property bool saved: root.client.sources.indexOf(address.text.trim()) >= 0
                    active: saved
                    icon: "star"
                    tooltip: saved ? qsTranslate("MoRead", "取消收藏") : qsTranslate("MoRead", "只收藏地址")
                    enabled: address.text.trim().length > 0
                    onClicked: root.client.remember(address.text, !saved)
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Input {
                    id: user
                    placeholderText: qsTranslate("MoRead", "账号（可选）")
                    enabled: !root.working
                    onTextEdited: root.clearSession()
                    onAccepted: secret.forceActiveFocus()
                }
                Input {
                    id: secret
                    objectName: "catalogPassword"
                    placeholderText: qsTranslate("MoRead", "密码或应用专用密码 · 关闭即清除")
                    echoMode: TextInput.Password
                    inputMethodHints: Qt.ImhHiddenText | Qt.ImhNoPredictiveText | Qt.ImhSensitiveData
                    enabled: !root.working
                    onTextEdited: root.clearSession()
                    onAccepted: root.connectSource()
                }
                PillButton {
                    objectName: "catalogConnect"
                    text: root.working ? qsTranslate("MoRead", "取消") : (root.section === 2 ? qsTranslate("MoRead", "读取预览") : qsTranslate("MoRead", "连接"))
                    compact: true
                    enabled: root.client.busy || (!library.busy && address.text.trim().length > 0 && (root.section !== 2 || !!root.bookId))
                    onClicked: root.working ? root.client.cancel() : root.connectSource()
                }
            }
            ColumnLayout {
                visible: root.section !== 2
                Layout.fillHeight: true
                Layout.fillWidth: true
                RowLayout {
                    Layout.fillWidth: true
                    enabled: !root.working
                    IconButton { icon: "chevron_left"; tooltip: qsTranslate("MoRead", "返回上级"); enabled: root.client.canBack; onClicked: root.client.goBack() }
                    Caption {
                        text: root.client.location || qsTranslate("MoRead", "只在手动连接时访问服务器")
                        elide: Text.ElideMiddle
                    }
                    Input {
                        id: term
                        visible: root.client.items.some(e => e.action === "search")
                        Layout.maximumWidth: 190
                        placeholderText: qsTranslate("MoRead", "检索词 · 回车搜索")
                        onAccepted: root.client.visit(root.client.items.findIndex(e => e.action === "search"), text)
                    }
                    Mini {
                        visible: root.section === 1 && !!root.client.location
                        text: qsTranslate("MoRead", "在此同步")
                        onClicked: { address.text = root.client.location; root.change(2) }
                    }
                }
                ListView {
                    id: listing
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: 6
                    model: root.client.items
                    enabled: !root.working
                    ScrollBar.vertical: ScrollBar {}
                    delegate: Rectangle {
                        required property var modelData
                        required property int index
                        width: ListView.view.width - 14
                        height: 60
                        color: Theme.bg
                        radius: 9
                        RowLayout {
                            anchors.fill: parent
                            anchors.margins: 10
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                LabelText { text: modelData.title; font.weight: Font.DemiBold }
                                Caption { text: [modelData.origin, modelData.format.toUpperCase(), modelData.detail].filter(Boolean).join("  ·  ") }
                            }
                            Mini {
                                text: modelData.action === "download" ? qsTranslate("MoRead", "下载并导入") : modelData.action === "search" ? qsTranslate("MoRead", "检索") : qsTranslate("MoRead", "打开")
                                Accessible.name: text + " " + modelData.title + " · " + modelData.origin
                                onClicked: root.client.visit(index, term.text)
                            }
                        }
                    }
                    Caption {
                        visible: !listing.count && !root.working
                        width: parent.width - 24
                        anchors.centerIn: parent
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        text: root.section === 0 ? qsTranslate("MoRead", "支持 OPDS 1 / 2 书目。点击“下载并导入”会把所选图书复制到本地书库。")
                                                  : qsTranslate("MoRead", "连接 WebDAV 后可下载单本图书。选择“在此同步”可管理本书的阅读记录。")
                    }
                }
            }
            ColumnLayout {
                visible: root.section === 2
                Layout.fillWidth: true
                Layout.fillHeight: true
                enabled: !root.working
                spacing: 6
                RowLayout {
                    Layout.fillWidth: true
                    Input {
                        id: filter
                        Layout.maximumWidth: 164
                        placeholderText: qsTranslate("MoRead", "筛选本地图书")
                        onTextEdited: { root.bookId = ""; root.clearSession(); delay.restart() }
                        onAccepted: { delay.stop(); root.chooseBooks() }
                    }
                    Dropdown {
                        id: book
                        objectName: "catalogBook"
                        Layout.fillWidth: true
                        model: root.available
                        textRole: "title"
                        Accessible.name: qsTranslate("MoRead", "本地图书")
                        displayText: count ? currentText : qsTranslate("MoRead", "没有匹配的图书")
                        onActivated: (n) => { root.clearSession(); root.bookId = model[n].id }
                    }
                    Mini {
                        objectName: "catalogUploadBook"
                        text: qsTranslate("MoRead", "上传图书…")
                        enabled: root.bookId.length > 0 && address.text.trim().length > 0
                        onClicked: { confirm.wholeBook = true; confirm.open() }
                    }
                }
                Caption {
                    text: root.inspected ? root.review.target : qsTranslate("MoRead", "读取预览会先关闭所选书的阅读标签。只传阅读记录时不会上传图书文件。")
                    elide: Text.ElideMiddle
                }
                Rectangle {
                    Layout.fillHeight: true
                    Layout.fillWidth: true
                    Layout.minimumHeight: 75
                    radius: 10
                    color: Theme.bg
                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 9
                        spacing: 1
                        Caption { text: qsTranslate("MoRead", "本机     ") + (root.inspected ? root.review.local : qsTranslate("MoRead", "待读取")) }
                        Caption { text: qsTranslate("MoRead", "远端     ") + (root.inspected ? root.review.remote : qsTranslate("MoRead", "待读取")) }
                        LabelText {
                            color: Theme.accent
                            text: qsTranslate("MoRead", "合并     ") + (!root.inspected ? qsTranslate("MoRead", "将保留双方的书签、笔记和手绘")
                                    : strategy.currentIndex === 1 ? root.review.withLocalPosition
                                    : strategy.currentIndex === 2 ? root.review.withRemotePosition : root.review.merged)
                        }
                    }
                }
                Caption { text: qsTranslate("MoRead", "同一条笔记的不同修改将保留两份。删除操作不会传播到另一端。引用字段只补空缺。") }
                RowLayout {
                    Layout.fillWidth: true
                    Caption { text: qsTranslate("MoRead", "进度采用"); Layout.fillWidth: false }
                    Dropdown {
                        id: strategy
                        Layout.preferredWidth: 144
                        model: [qsTranslate("MoRead", "最近阅读"), qsTranslate("MoRead", "本机位置"), qsTranslate("MoRead", "远端位置")]
                        enabled: root.inspected && !!root.review.exists
                        Accessible.name: qsTranslate("MoRead", "阅读位置冲突策略")
                    }
                    Item { Layout.fillWidth: true }
                    Mini {
                        objectName: "catalogPull"
                        enabled: root.inspected && !!root.review.exists
                        text: qsTranslate("MoRead", "仅合并到本机")
                        onClicked: root.client.merge(false, ["latest","local","remote"][strategy.currentIndex])
                    }
                    PillButton {
                        objectName: "catalogMerge"
                        compact: true
                        text: qsTranslate("MoRead", "同步到两端…")
                        enabled: root.inspected && !!root.review.writable
                        onClicked: { confirm.wholeBook = false; confirm.open() }
                    }
                }
            }
            Caption {
                color: Theme.inkSoft
                text: root.client.status || qsTranslate("MoRead", "仅支持手动连接。账号与密码不会保存。")
                wrapMode: Text.Wrap
                maximumLineCount: 2
            }
        }
    }
    Sheet {
        id: confirm
        property bool wholeBook: false
        width: Math.min(492, panel.width)
        contentItem: ColumnLayout {
            spacing: 14
            LabelText { text: confirm.wholeBook ? qsTranslate("MoRead", "上传图书文件") : qsTranslate("MoRead", "合并到本机并更新远端"); font.pixelSize: 18; font.weight: Font.DemiBold }
            LabelText {
                wrapMode: Text.Wrap
                maximumLineCount: 5
                text: confirm.wholeBook ? qsTranslate("MoRead", "将发送《") + book.currentText + qsTranslate("MoRead", "》的")
                    + (library.getBook(root.bookId).linkMode ? qsTranslate("MoRead", "引用原文件") : qsTranslate("MoRead", "书库副本"))
                    + qsTranslate("MoRead", "，包括文件内已有的批注和表单内容。遇到同名文件会停止。")
                    : qsTranslate("MoRead", "将向此服务器发送书名、作者、阅读位置、书签、标注、边注和引用信息，并把合并结果保存到本机。")
            }
            Caption {
                wrapMode: Text.WrapAnywhere
                maximumLineCount: 4
                text: confirm.wholeBook ? address.text.split(/[?#]/)[0] : root.review.target || ""
            }
            RowLayout {
                Item { Layout.fillWidth: true }
                Mini { text: qsTranslate("MoRead", "取消"); onClicked: confirm.close() }
                PillButton {
                    text: confirm.wholeBook ? qsTranslate("MoRead", "确认上传图书") : qsTranslate("MoRead", "确认同步记录")
                    compact: true
                    onClicked: {
                        confirm.close()
                        if (confirm.wholeBook) root.client.uploadBook(root.bookId, address.text, user.text, secret.text)
                        else root.client.merge(true, ["latest","local","remote"][strategy.currentIndex])
                    }
                }
            }
        }
    }
}
