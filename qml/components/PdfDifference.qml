import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import QtQuick.Dialogs as Dialogs

Popup {
    id: root
    objectName: "pdfDifference"
    required property var service
    readonly property var report: service.differences
    readonly property var pair: service.pair
    readonly property bool ready: !!report.schema
    readonly property var counts: report.counts || ({})
    readonly property var rows: report.rows || []
    readonly property int selected: pair.index === undefined ? -1 : pair.index
    readonly property var row: rows[selected] || ({})
    readonly property bool small: width < 950
    property bool mark: true
    property bool changesOnly: true
    property real zoom: 1
    property int view: 0
    readonly property var labels: ({
        text: qsTranslate("MoRead", "文字层"), visual: qsTranslate("MoRead", "画面"),
        size: qsTranslate("MoRead", "页面尺寸"), annotations: qsTranslate("MoRead", "批注"),
        fields: qsTranslate("MoRead", "表单"), images: qsTranslate("MoRead", "图像资源"),
        resources: qsTranslate("MoRead", "其他资源")
    })
    readonly property var kinds: Object.keys(labels).filter(k => (report.categoryCounts || {})[k] > 0)
    property string filter: ""
    readonly property var listing: filter ? rows.filter(r => (r.categories || []).includes(filter)) :
        changesOnly && counts.same < rows.length ? rows.filter(r => r.kind !== "same") : rows
    readonly property int position: listing.findIndex(r => r.index === selected)
    width: parent ? Math.min(1460, parent.width - 20) : 0
    height: parent ? Math.min(946, parent.height - 20) : 0
    anchors.centerIn: Overlay.overlay
    parent: Overlay.overlay
    modal: true
    focus: true
    padding: 0
    closePolicy: Popup.CloseOnEscape
    background: Rectangle { color: Theme.surface; border.color: Theme.line; radius: 16 }
    Overlay.modal: Rectangle { color: "#AB10221C" }

    function caption(code) {
        switch (code) {
        case "changed": return qsTranslate("MoRead", "修改")
        case "added": return qsTranslate("MoRead", "新增")
        case "removed": return qsTranslate("MoRead", "删除")
        case "same": return qsTranslate("MoRead", "未见差异")
        }
        return ""
    }
    function colorFor(code) {
        return code === "changed" ? "#984F10" : code === "removed" ? Theme.danger : code === "added" ? Theme.accent : Theme.inkSoft
    }
    function detail(r) {
        let parts = []
        if (r.kind !== "changed") parts.push(caption(r.kind))
        for (let k of ["annotations","fields","images","resources"]) {
            if (!r[k]) continue
            parts.push(labels[k] + (r[k].left !== r[k].right ? " " + r[k].left + " → " + r[k].right : ""))
        }
        if (r.text) parts.push(labels.text)
        if (r.pixels) parts.push(qsTranslate("MoRead", "画面 %1%").arg(r.percent < 0.01 ? "<0.01" : r.percent.toFixed(2)))
        if (r.size) parts.push(qsTranslate("MoRead", "页面尺寸"))
        return parts.join(" · ")
    }
    function summary() {
        if (!ready) return ""
        let parts = []
        const fields = report.metadataFields || []
        if (fields.length) parts.push(qsTranslate("MoRead", "元数据变化") + "  " + fields.join(", "))
        if (report.signatureStructureChanged) parts.push(qsTranslate("MoRead", "签名字段或覆盖范围有变化"))
        if (report.original.objectSlots !== report.revision.objectSlots)
            parts.push(qsTranslate("MoRead", "对象槽位") + "  " + report.original.objectSlots + " → " + report.revision.objectSlots)
        if (!report.inventoryComplete) parts.push(qsTranslate("MoRead", "部分页面结构未能读取"))
        return parts.join("    ·    ")
    }
    function move(delta) {
        const i = position + delta
        if (!service.busy && i >= 0 && i < listing.length) service.showDifference(listing[i].index)
    }
    function page(n) { return n >= 0 ? qsTranslate("MoRead", "第 %1 页").arg(n+1) : "—" }
    onOpened: { zoom = 1; mark = true; changesOnly = true; view = 0; filter = "" }
    onClosed: service.closeDifferences()
    Connections {
        target: root.service
        function onDifferencesChanged() { root.filter = ""; root.changesOnly = true }
        function onPairChanged() {
            left.reset()
            right.reset()
            if (root.position >= 0) list.positionViewAtIndex(root.position,ListView.Contain)
        }
    }
    Dialogs.FileDialog {
        id: choose
        title: qsTranslate("MoRead", "选择另一份 PDF")
        nameFilters: ["PDF (*.pdf)"]
        onAccepted: root.service.comparePdf(String(selectedFile))
    }
    Dialogs.FileDialog {
        id: save
        fileMode: Dialogs.FileDialog.SaveFile
        nameFilters: ["JSON (*.json)"]
        defaultSuffix: "json"
        title: qsTranslate("MoRead", "保存差异报告")
        property bool combined: false
        onAccepted: if (combined) root.service.saveReport(String(selectedFile),false)
                    else root.service.saveDifferences(String(selectedFile))
    }
    component Line: Text {
        font.family: Theme.uiFont; font.pixelSize: 13
        color: Theme.ink; textFormat: Text.PlainText
        elide: Text.ElideRight; verticalAlignment: Text.AlignVCenter
    }
    component Small: PillButton { compact: true; primary: false; outline: true }
    component Rule: Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.line }
    component PageView: Rectangle {
        id: side
        required property bool original
        property var peer
        readonly property string name: original ? root.service.fileName : root.service.revisionName
        readonly property int number: (original ? root.row.left : root.row.right) ?? -1
        readonly property string src: (original ? root.pair.left : root.pair.right) || ""
        function reset() { scroller.contentX = scroller.contentY = 0 }
        function track(x,y) {
            scroller.contentX = x * Math.max(0,scroller.contentWidth-scroller.width)
            scroller.contentY = y * Math.max(0,scroller.contentHeight-scroller.height)
        }
        Layout.fillHeight: true; Layout.fillWidth: true; Layout.preferredWidth: 1
        Layout.minimumWidth: 0; Layout.minimumHeight: 0
        clip: true; color: Theme.bgDeep
        RowLayout {
            id: banner
            anchors { left: parent.left; right: parent.right; top: parent.top; leftMargin: 12; rightMargin: 12 }
            height: 39; spacing: 9
            Line { text: side.original ? qsTranslate("MoRead", "原件") : qsTranslate("MoRead", "对照件"); font.weight: Font.DemiBold; color: Theme.accent }
            Line { Layout.fillWidth: true; Layout.minimumWidth: 0; elide: Text.ElideMiddle; text: side.name; color: Theme.inkSoft }
            Line { text: root.page(side.number); font.weight: Font.DemiBold }
        }
        Line { anchors.centerIn: parent; visible: !side.src && root.ready; text: qsTranslate("MoRead", "无对应页"); color: Theme.inkSoft }
        Flickable {
            id: scroller
            anchors { top: banner.bottom; left: parent.left; right: parent.right; bottom: parent.bottom; margins: 10; topMargin: 1 }
            clip: true; boundsBehavior: Flickable.StopAtBounds
            contentWidth: Math.max(width,paper.width); contentHeight: Math.max(height,paper.height)
            function sync() {
                if (!moving || !side.peer || !side.peer.visible) return
                side.peer.track(contentX / Math.max(1,contentWidth-width),contentY / Math.max(1,contentHeight-height))
            }
            onContentXChanged: sync()
            onContentYChanged: sync()
            ScrollBar.vertical: ScrollBar {}
            ScrollBar.horizontal: ScrollBar {}
            Image {
                id: paper
                visible: !!side.src
                cache: false
                source: side.src
                readonly property real ratio: sourceSize.width / Math.max(1,sourceSize.height) || 1
                width: Math.max(1, Math.min(scroller.width, scroller.height*ratio)) * root.zoom
                height: width / ratio
                x: Math.max(0,(scroller.contentWidth-width)/2)
                y: Math.max(0,(scroller.contentHeight-height)/2)
                Repeater {
                    model: root.mark ? root.row.regions || [] : []
                    Rectangle {
                        required property var modelData
                        x: modelData[0]*paper.width; y: modelData[1]*paper.height
                        width: modelData[2]*paper.width; height: modelData[3]*paper.height
                        radius: 3; border.width: 1.5
                        color: side.original ? "#2CFB7A48" : "#2B03BB94"
                        border.color: side.original ? "#B75027" : "#058168"
                    }
                }
            }
        }
    }

    contentItem: ColumnLayout {
        spacing: 0
        RowLayout {
            Layout.fillWidth: true; Layout.leftMargin: 18; Layout.rightMargin: 12
            Layout.preferredHeight: 60; spacing: 10
            Icon { name: "columns_2"; color: Theme.accent; size: 22 }
            Line { text: qsTranslate("MoRead", "PDF 差异比较"); font.pixelSize: 17; font.weight: Font.DemiBold }
            Line {
                Layout.fillWidth: true; Layout.minimumWidth: 0
                text: root.ready ? qsTranslate("MoRead", "%1 页 → %2 页").arg(root.report.leftPages).arg(root.report.rightPages) : root.service.fileName
                elide: Text.ElideMiddle; color: Theme.inkSoft
            }
            Small {
                visible: root.ready && !root.service.busy
                text: qsTranslate("MoRead", "另选对照件")
                onClicked: choose.open()
            }
            PillButton {
                compact: true; visible: root.ready; enabled: !root.service.busy
                text: qsTranslate("MoRead", "导出报告")
                onClicked: reportMenu.popup()
                Menu {
                    id: reportMenu
                    width: Theme.english ? 277 : 212
                    MenuItem { text: qsTranslate("MoRead", "仅保存差异"); onTriggered: { save.combined = false; save.open() } }
                    MenuItem { text: qsTranslate("MoRead", "含原件检查报告"); onTriggered: { save.combined = true; save.open() } }
                }
            }
            IconButton {
                objectName: "differenceClose"
                icon: "x"; buttonSize: 34; tooltip: qsTranslate("MoRead", "关闭")
                onClicked: root.close()
            }
        }
        Rule {}
        ProgressBar {
            visible: root.service.busy; Layout.fillWidth: true
            from: 0; to: 100; value: root.service.progress; implicitHeight: 4
        }
        Item {
            visible: !root.ready
            Layout.fillWidth: true; Layout.fillHeight: true
            ColumnLayout {
                anchors.centerIn: parent; width: Math.min(450,parent.width - 50); spacing: 17
                BusyIndicator { Layout.alignment: Qt.AlignHCenter; visible: running; running: root.service.busy }
                Icon { Layout.alignment: Qt.AlignHCenter; visible: !root.service.busy; name: "columns_2"; color: Theme.accent; size: 44 }
                Line {
                    Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter
                    font.pixelSize: 20; font.weight: Font.DemiBold
                    text: root.service.busy ? root.service.message : qsTranslate("MoRead", "比较两个版本")
                }
                Line {
                    Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap; color: Theme.inkSoft; lineHeight: 1.35
                    text: qsTranslate("MoRead", "比较文字、画面、批注、表单、页面资源、属性与签名字段。两份 PDF 须未加密且允许复制，每份最多 1,000 页、512 MiB。")
                }
                Line {
                    Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter
                    visible: !root.service.busy && !!text; text: root.service.message; wrapMode: Text.Wrap; color: Theme.danger
                }
                PillButton {
                    objectName: "chooseRevision"
                    Layout.alignment: Qt.AlignHCenter; icon: root.service.busy ? "x" : "folder_open"
                    text: root.service.busy ? qsTranslate("MoRead", "取消比较") : qsTranslate("MoRead", "选择另一份 PDF")
                    onClicked: root.service.busy ? root.service.cancel() : choose.open()
                }
            }
        }
        Rectangle {
            visible: !!summaryLabel.text
            Layout.fillWidth: true; implicitHeight: summaryLabel.implicitHeight + 15
            color: Theme.accentSoft
            Line {
                id: summaryLabel
                anchors.centerIn: parent; width: parent.width-36
                color: Theme.accent
                text: root.summary()
                wrapMode: Text.Wrap; maximumLineCount: 2
            }
        }
        RowLayout {
            visible: root.ready; Layout.fillWidth: true; Layout.fillHeight: true
            spacing: 1
            ColumnLayout {
                Layout.fillHeight: true; Layout.preferredWidth: root.small ? 168 : 213
                Layout.maximumWidth: Layout.preferredWidth
                Layout.margins: 12; spacing: 10
                GridLayout {
                    Layout.fillWidth: true; columns: 2; columnSpacing: 8; rowSpacing: 6
                    Repeater {
                        model: ["changed","added","removed","same"]
                        Rectangle {
                            required property string modelData
                            Layout.fillWidth: true; Layout.preferredWidth: 1; implicitHeight: 56
                            radius: 8; color: Theme.surfaceAlt
                            Column {
                                anchors.centerIn: parent
                                Line { anchors.horizontalCenter: parent.horizontalCenter; text: root.caption(parent.parent.modelData); color: Theme.inkSoft; font.pixelSize: 12 }
                                Line { anchors.horizontalCenter: parent.horizontalCenter; text: String(root.counts[parent.parent.modelData] || 0); color: root.colorFor(parent.parent.modelData); font.pixelSize: 19; font.weight: Font.DemiBold }
                            }
                        }
                    }
                }
                ComboBox {
                    objectName: "differenceCategory"
                    Layout.fillWidth: true; Layout.minimumWidth: 0
                    visible: root.kinds.length > 0
                    enabled: !root.service.busy
                    font { family: Theme.uiFont; pixelSize: 13 }
                    model: [qsTranslate("MoRead", "全部类别")].concat(root.kinds.map(k => root.labels[k]+"  "+root.report.categoryCounts[k]))
                    currentIndex: root.kinds.indexOf(root.filter)+1
                    onActivated: i => {
                        root.filter = root.kinds[i-1] || ""
                        if (root.position === -1 && root.listing.length) root.service.showDifference(root.listing[0].index)
                    }
                }
                CheckBox {
                    text: qsTranslate("MoRead", "仅看差异")
                    checked: !!root.filter || (root.changesOnly && root.counts.same < root.rows.length)
                    enabled: !root.filter && !root.service.busy && root.counts.same < root.rows.length
                    onClicked: {
                        root.changesOnly = checked
                        if (checked && root.row.kind === "same" && root.listing.length)
                            root.service.showDifference(root.listing[0].index)
                    }
                }
                ListView {
                    id: list
                    Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 0
                    clip: true; spacing: 5; boundsBehavior: Flickable.StopAtBounds
                    model: root.listing
                    ScrollBar.vertical: ScrollBar {}
                    delegate: Button {
                        required property var modelData
                        objectName: "differenceRow_" + modelData.index
                        width: list.width - 6; height: 62; padding: 10
                        enabled: !root.service.busy
                        readonly property bool selected: root.selected === modelData.index
                        background: Rectangle { radius: 8; color: parent.selected ? Theme.accentSoft : parent.hovered ? Theme.bgDeep : Theme.surfaceAlt }
                        contentItem: Column {
                            spacing: 4
                            Line { width: parent.width; text: root.page(modelData.left)+"   →   "+root.page(modelData.right); font.weight: Font.DemiBold }
                            Line { width: parent.width; text: root.detail(modelData); color: root.colorFor(modelData.kind); font.pixelSize: 12 }
                        }
                        onClicked: root.service.showDifference(modelData.index)
                    }
                }
            }
            ColumnLayout {
                Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumWidth: 0
                spacing: 0
                RowLayout {
                    Layout.fillWidth: true; Layout.preferredHeight: 49; Layout.rightMargin: 12
                    spacing: 6
                    IconButton { icon: "chevron_left"; buttonSize: 30; tooltip: qsTranslate("MoRead", "上一项"); enabled: root.position>0 && !root.service.busy; onClicked: root.move(-1) }
                    Line { text: Math.max(0,root.position+1) + " / " + root.listing.length }
                    IconButton { icon: "chevron_right"; buttonSize: 30; tooltip: qsTranslate("MoRead", "下一项"); enabled: root.position+1 < root.listing.length && !root.service.busy; onClicked: root.move(1) }
                    CheckBox { text: qsTranslate("MoRead", "标出差异"); checked: root.mark; onClicked: root.mark = checked }
                    Item { Layout.fillWidth: true }
                    ComboBox {
                        Layout.preferredWidth: root.small ? 105 : 140
                        model: [qsTranslate("MoRead", "并排"),qsTranslate("MoRead", "原件"),qsTranslate("MoRead", "对照件")]
                        currentIndex: root.view; onActivated: i => root.view=i
                    }
                    IconButton { icon: "minus"; buttonSize: 30; tooltip: qsTranslate("MoRead", "缩小"); enabled: root.zoom>1; onClicked: root.zoom-=0.5 }
                    Line { text: root.zoom*100 + "%" }
                    IconButton { icon: "plus"; buttonSize: 30; tooltip: qsTranslate("MoRead", "放大"); enabled: root.zoom<4; onClicked: root.zoom+=0.5 }
                }
                RowLayout {
                    Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 0
                    spacing: 2
                    PageView { id: left; original: true; peer: right; visible: root.view !== 2 }
                    PageView { id: right; original: false; peer: left; visible: root.view !== 1 }
                }
                Line {
                    Layout.fillWidth: true; Layout.leftMargin: 12; Layout.rightMargin: 12; Layout.topMargin: 8
                    text: root.detail(root.row) + (root.row.lines ? "    ·    " +
                        qsTranslate("MoRead", "文本行    +%1   −%2   修改 %3").arg(root.row.lines.added).arg(root.row.lines.removed).arg(root.row.lines.changed)
                        + (root.row.lines.approximate ? qsTranslate("MoRead", "（近似）") : "") : "")
                    font.weight: Font.DemiBold; color: Theme.accent
                    wrapMode: Text.Wrap; maximumLineCount: 2
                }
                Line {
                    Layout.fillWidth: true; Layout.margins: 10
                    text: root.service.message || (root.row.text && !root.row.pixels
                        ? qsTranslate("MoRead", "文字层有变化，预览画面未见变化。请回到文档检查核对不可见文字。")
                        : qsTranslate("MoRead", "画面按长边 1,200 像素比较。资源按页面字典描述对照，签名字段变化不代表验证结果。报告省略正文和图像。"))
                    color: Theme.inkSoft; wrapMode: Text.Wrap; maximumLineCount: 2; font.pixelSize: 12
                }
            }
        }
    }
}
