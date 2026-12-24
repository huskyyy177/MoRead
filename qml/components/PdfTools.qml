import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as Dialogs

Item {
    id: tools
    required property var engine
    readonly property var info: engine.pdfInfo
    readonly property bool opened: panel.visible || saveAs.visible || confirm.visible || discard.visible || edit.visible || detail.visible
    readonly property bool ready: info.available && info.scanned === info.pageCount && !info.unreadable
    readonly property var fields: engine.pdfFields.filter(f => f.kind !== "signature")
    readonly property var signatures: engine.pdfFields.filter(f => f.kind === "signature")
    property int section: 0
    property string feedback: ""
    property bool closingWindow: false
    signal discardApproved(bool windowClose)

    function open(which = 0) {
        section = which
        find.clear()
        feedback = ""
        panel.open()
    }
    function saveCopy() {
        if (!ready) { open(); return }
        saveAs.selectedFile = info.suggestedCopy
        saveAs.open()
    }
    function requestWrite() {
        if (!ready || info.signed) { open(); return }
        confirm.open()
    }
    function guardClose(windowClose) {
        if (!info.changed) return true
        closingWindow = windowClose
        discard.open()
        return false
    }
    function commit(path, current) {
        feedback = ""
        if (engine.savePdf(path, current)) {
            panel.close()
            discard.close()
        } else if (!panel.visible) {
            panel.open()
        }
    }

    Connections {
        target: tools.engine
        function onNotice(message) { tools.feedback = message }
        function onPdfItemActivated(item) {
            if (item.kind && !item.readOnly) edit.begin(item)
            else detail.begin(item)
        }
    }

    component Sheet: Popup {
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 21
        width: Math.min(484, Overlay.overlay.width - 30)
        closePolicy: Popup.CloseOnEscape
        background: Rectangle { radius: 16; color: Theme.surface; border.color: Theme.line }
        Overlay.modal: Rectangle { color: "#61201F18" }
    }
    component LabelText: Text {
        Layout.fillWidth: true
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        color: Theme.inkSoft
        font { family: Theme.uiFont; pixelSize: 13 }
    }
    component Heading: LabelText {
        color: Theme.ink
        font { family: Theme.uiFont; pixelSize: 17; weight: Font.DemiBold }
    }
    component Mini: PillButton {
        compact: true
        primary: false
        outline: true
    }
    component ListCard: Rectangle {
        width: ListView.view.width - 14
        radius: 10
        color: "#FFFFFF"
        border.color: Theme.line
    }
    component Empty: LabelText {
        anchors.centerIn: parent
        width: parent.width - 28
        horizontalAlignment: Text.AlignHCenter
        color: Theme.muted
        visible: parent.count === 0
    }

    Sheet {
        id: panel
        objectName: "pdfWorkbench"
        width: Math.min(746, Overlay.overlay.width - 42)
        height: Math.min(680, Overlay.overlay.height - 32)
        padding: 18
        contentItem: ColumnLayout {
            spacing: 10
            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                Icon { name: "pdf_edit"; color: Theme.accent; size: 23 }
                Heading { text: "PDF 工具" }
                LabelText {
                    text: tools.engine.title
                    elide: Text.ElideMiddle
                    maximumLineCount: 1
                    horizontalAlignment: Text.AlignRight
                    color: Theme.muted
                }
                IconButton { icon: "x"; buttonSize: 30; tooltip: "关闭"; onClicked: panel.close() }
            }
            RowLayout {
                spacing: 6
                Repeater {
                    model: ["内嵌批注 · " + tools.engine.embeddedNotes.length,
                            "表单 · " + tools.fields.length, "图层 · " + tools.engine.pdfLayers.length,
                            "页面对象", "签名 · " + tools.signatures.length, "文档属性"]
                    delegate: Rectangle {
                        required property int index
                        required property string modelData
                        Layout.fillWidth: true
                        Layout.preferredWidth: index === 0 ? 136 : 100
                        implicitHeight: 34
                        radius: 8
                        color: tools.section === index ? Theme.accent : tabHit.containsMouse ? Theme.accentSoft : Theme.bgDeep
                        activeFocusOnTab: true
                        Accessible.role: Accessible.PageTab
                        Accessible.name: modelData
                        Accessible.selected: tools.section === index
                        Accessible.onPressAction: tools.section = index
                        Keys.onReturnPressed: tools.section = index
                        border.width: activeFocus ? 1 : 0
                        border.color: Theme.gold
                        Text {
                            anchors.centerIn: parent
                            width: parent.width - 6
                            text: modelData
                            horizontalAlignment: Text.AlignHCenter
                            elide: Text.ElideRight
                            color: tools.section === index ? "white" : Theme.inkSoft
                            font { family: Theme.uiFont; pixelSize: 12; weight: Font.DemiBold }
                        }
                        MouseArea {
                            id: tabHit
                            objectName: "pdfSection_" + index
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: tools.section = index
                        }
                    }
                }
            }
            LabelText {
                visible: !tools.ready || tools.info.signed
                color: Theme.danger
                text: !tools.info.available ? "PDF 扩展不可用 · " + (tools.info.error || "请先解锁文档")
                      : tools.info.unreadable ? "有 " + tools.info.unreadable + " 页无法完整读取，已停用写入。"
                      : !tools.ready ? "正在读取批注与表单 · " + tools.info.scanned + " / " + tools.info.pageCount
                      : "本文件含数字签名。编辑会影响签名有效性，仅可另存副本。"
            }
            RowLayout {
                visible: tools.section <= 1 && tools.info.available
                Layout.fillWidth: true
                spacing: 8
                TextField {
                    id: find
                    objectName: "pdfReviewFilter"
                    Layout.fillWidth: true
                    selectByMouse: true
                    placeholderText: tools.section === 0 ? "按作者、类型或批注内容筛选" : "搜索字段名称或值"
                    Accessible.name: placeholderText
                }
                Mini {
                    visible: tools.section === 0
                    text: "合并导出 Markdown"
                    enabled: tools.ready
                    onClicked: if (tools.engine.exportAnnotations("pdf-md")) panel.close()
                }
                Mini {
                    visible: tools.section === 0
                    text: "合并导出 JSON"
                    enabled: tools.ready
                    onClicked: if (tools.engine.exportAnnotations("pdf-json")) panel.close()
                }
            }
            ListView {
                id: rows
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 7
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}
                model: {
                    if (!panel.visible || !tools.info.available) return []
                    if (tools.section < 2) {
                        const entries = tools.section === 0 ? tools.engine.embeddedNotes : tools.fields
                        const term = find.text.trim().toLowerCase()
                        if (!term) return entries
                        return entries.filter(d => [d.name, d.label, d.author, d.note, d.subject, d.value]
                                              .join(" ").toLowerCase().indexOf(term) >= 0)
                    }
                    if (tools.section === 2) return tools.engine.pdfLayers
                    if (tools.section === 3) return tools.engine.pdfObjects(tools.engine.currentPage)
                    if (tools.section === 4) return tools.signatures
                    let i = tools.info
                    let props = [["文件", i.filePath], ["标题", i.Title], ["作者", i.Author], ["主题", i.Subject],
                        ["关键词", i.Keywords], ["创建工具", i.Creator], ["生成程序", i.Producer],
                        ["创建时间", i.CreationDate], ["修改时间", i.ModDate],
                        ["版本与大小", i.version + "   ·   " + i.pageCount + " 页   ·   " + (i.fileSize / 1048576).toFixed(2) + " MB"],
                        ["权限", (i.encrypted ? "已加密" : "未加密") + "   ·   " + (i.canAnnotate ? "可批注" : "禁止批注")
                                + "   ·   " + (i.canFill ? "可填表" : "禁止填表")],
                        ["对象数", String(i.objects)]]
                    return props.filter(v => !!v[1]).map(v => ({label: v[0], detail: v[1]}))
                }
                onModelChanged: positionViewAtBeginning()
                delegate: ListCard {
                    id: card
                    required property var modelData
                    required property int index
                    readonly property var dataRow: modelData
                    readonly property var tab: tools.section
                    height: content.implicitHeight + 20
                    RowLayout {
                        id: content
                        x: 14
                        y: 10
                        width: parent.width - 28
                        spacing: 10
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 5
                            LabelText {
                                font.weight: Font.DemiBold
                                color: Theme.ink
                                text: {
                                    let d = card.dataRow
                                    let at = d.page === undefined ? "" : ("第 " + (d.page + 1) + " 页   ·   ")
                                    if (card.tab === 0) return at + (d.label || "") + (d.author ? "   ·   " + d.author : "")
                                    if (card.tab === 1) return at + d.name + (d.readOnly ? "   ·   只读" : "")
                                    if (card.tab === 4) return at + d.name + (d.signed ? "   ·   已签署" : "   ·   未签署")
                                    return d.name || d.label || ""
                                }
                            }
                            LabelText {
                                visible: text.length > 0
                                text: {
                                    let d = card.dataRow
                                    if (card.tab === 0) return d.note || d.subject || tools.engine.pdfMarkupText(d) || "无批注正文"
                                    if (card.tab === 1) {
                                        if (d.kind === "private") return "此类字段不予显示"
                                        if (d.kind === "check" || d.kind === "radio") return d.checked ? "已勾选" : "未勾选"
                                        return d.value || "未填写"
                                    }
                                    if (card.tab === 4) return [d.signer, d.time, d.place, d.reason, d.subFilter, d.contact,
                                                              (d.byteRanges || []).join(" / "), "仅显示签名字典信息，未验证签名"].filter(Boolean).join("   ·   ")
                                    return d.detail || ""
                                }
                            }
                        }
                        Mini {
                            visible: card.tab === 0 || card.tab === 4
                            text: "详情"
                            onClicked: detail.begin(card.dataRow)
                        }
                        Mini {
                            visible: card.tab === 0 || card.tab === 1 || card.tab === 4
                            text: "定位"
                            onClicked: {
                                tools.engine.locatePdfItem(card.dataRow.page, card.dataRow.rect)
                                panel.close()
                            }
                        }
                        PillButton {
                            visible: card.tab === 1 && !card.dataRow.readOnly
                            compact: true
                            objectName: "editPdfField_" + card.index
                            text: "填写"
                            onClicked: edit.begin(card.dataRow)
                        }
                        Switch {
                            visible: card.tab === 2
                            checked: !!card.dataRow.enabled
                            Accessible.name: card.dataRow.name || ""
                            onClicked: tools.engine.setPdfLayer(card.index, checked)
                        }
                    }
                }
                Empty {
                    text: tools.section <= 1 && find.text.trim() ? "没有匹配项" : ["没有其他阅读器留下的批注。墨阅本地标注可从“标注与笔记”查看。", "未发现可列出的表单字段",
                           "这份 PDF 没有可切换的图层", "本页没有可列出的资源", "未发现签名字段", "没有可读的文档属性"][tools.section]
                }
            }
            LabelText {
                visible: tools.feedback.length > 0
                text: tools.feedback
                color: Theme.danger
            }
            RowLayout {
                Layout.fillWidth: true
                LabelText {
                    text: "墨阅本地标注 " + tools.engine.annotationCount + " 条" + (tools.info.changed ? "   ·   表单修改待保存" : "")
                    color: tools.info.changed ? Theme.danger : Theme.muted
                }
                Mini {
                    objectName: "pdfWriteCurrent"
                    text: "写回当前 PDF"
                    enabled: tools.ready && !tools.info.signed
                    onClicked: tools.requestWrite()
                }
                PillButton {
                    objectName: "pdfSaveCopy"
                    text: "另存批注副本"
                    compact: true
                    enabled: tools.ready
                    onClicked: tools.saveCopy()
                }
            }
        }
    }

    Dialogs.FileDialog {
        id: saveAs
        title: "保存带标准批注的 PDF 副本"
        fileMode: Dialogs.FileDialog.SaveFile
        nameFilters: ["PDF 文档 (*.pdf)"]
        defaultSuffix: "pdf"
        onAccepted: tools.commit(selectedFile.toString(), false)
    }
    Sheet {
        id: confirm
        contentItem: ColumnLayout {
            spacing: 16
            Heading { text: tools.info.linked ? "确认写回引用的原件？" : "确认写回书库中的 PDF？" }
            LabelText {
                text: (tools.info.linked ? "此书使用引用模式，将修改原始文件。" : "将修改导入书库的文件，导入前的原件不受影响。")
                    + "现有的墨阅批注会与本书当前标注同步，包括已删除的条目。其他阅读器的批注将保留。"
            }
            LabelText { text: tools.info.filePath || ""; color: Theme.muted }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Mini { text: "取消"; onClicked: confirm.close() }
                PillButton {
                    compact: true
                    text: "确认写回"
                    objectName: "acceptPdfWrite"
                    onClicked: { confirm.close(); tools.commit("", true) }
                }
            }
        }
    }
    Sheet {
        id: discard
        contentItem: ColumnLayout {
            spacing: 16
            Heading { text: "还有未保存的 PDF 表单" }
            LabelText { text: tools.engine.title + " 的表单修改会在关闭标签时丢失。书库标注已经独立保存。" }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Mini { text: "继续阅读"; onClicked: discard.close() }
                Mini {
                    text: "放弃表单"
                    objectName: "discardFormEdits"
                    onClicked: { discard.close(); tools.discardApproved(tools.closingWindow) }
                }
                PillButton { compact: true; text: "保存副本"; onClicked: tools.saveCopy() }
            }
        }
    }
    Sheet {
        id: detail
        objectName: "pdfItemDetails"
        property var item: ({})
        function begin(data) {
            item = data
            let text
            if (data.kind === "signature") {
                text = [data.signed ? "已签署" : "未签署", data.signer, data.time, data.place, data.reason,
                        data.subFilter, data.contact, (data.byteRanges || []).join(" / "), "仅显示签名字典信息，未验证签名"]
            } else if (data.kind) {
                text = ["只读字段", data.kind === "private" ? "此类字段不予显示" : data.value]
            } else {
                const excerpt = tools.engine.pdfMarkupText(data)
                text = [data.author, data.subject, data.modified || data.created, data.note,
                        excerpt && excerpt !== data.note ? "原文\n" + excerpt : ""]
            }
            body.text = text.filter(Boolean).join("\n\n") || "没有附加文字"
            body.cursorPosition = 0
            open()
        }
        contentItem: ColumnLayout {
            spacing: 12
            Heading {
                text: "第 " + ((detail.item.page || 0) + 1) + " 页 · " + (detail.item.name || detail.item.label || "批注")
                maximumLineCount: 2
                elide: Text.ElideRight
            }
            ScrollView {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(256, Math.max(100, body.contentHeight + 20))
                clip: true
                TextArea {
                    id: body
                    objectName: "pdfItemDetailsText"
                    color: Theme.ink
                    readOnly: true
                    selectByMouse: true
                    textFormat: TextEdit.PlainText
                    wrapMode: Text.Wrap
                    font { family: Theme.uiFont; pixelSize: 14 }
                }
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Mini { text: "复制文字"; onClicked: { if (!body.selectedText) body.selectAll(); body.copy() } }
                PillButton { compact: true; text: "关闭"; onClicked: detail.close() }
            }
        }
    }

    Sheet {
        id: edit
        property var field: ({})
        closePolicy: Popup.CloseOnEscape
        function begin(data) {
            field = data
            input.text = data.value || ""
            option.currentIndex = Math.max(0, (data.values || []).indexOf(data.value))
            check.checked = !!data.checked
            tools.feedback = ""
            open()
            if (data.kind === "text") { input.forceActiveFocus(); input.selectAll() }
        }
        contentItem: ColumnLayout {
            spacing: 13
            Heading { text: edit.field.name || "填写表单" }
            TextArea {
                id: input
                objectName: "pdfFormInput"
                visible: edit.field.kind === "text"
                Layout.fillWidth: true
                Layout.preferredHeight: edit.field.multiline ? 150 : 78
                clip: true
                wrapMode: Text.Wrap
                textFormat: TextEdit.PlainText
                selectByMouse: true
                Accessible.name: edit.field.name || "表单值"
                font { family: Theme.uiFont; pixelSize: 15 }
                background: Rectangle { radius: 8; color: "white"; border.color: input.activeFocus ? Theme.accent : Theme.line }
            }
            ComboBox { id: option; visible: edit.field.kind === "choice"; model: edit.field.choices || []; Layout.fillWidth: true }
            CheckBox {
                id: check
                visible: edit.field.kind === "check" || edit.field.kind === "radio"
                text: edit.field.kind === "radio" ? "选中此项" : "勾选"
            }
            LabelText { visible: !!tools.feedback; text: tools.feedback; color: Theme.danger }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Mini { text: "取消"; onClicked: edit.close() }
                PillButton {
                    text: "应用到当前文档"
                    objectName: "applyPdfForm"
                    compact: true
                    enabled: edit.field.kind !== "radio" || check.checked
                    onClicked: {
                        Qt.inputMethod.commit()
                        let d = edit.field
                        let val = d.kind === "text" ? (d.multiline ? input.text : input.text.replace(/[\r\n]+/g, " "))
                                : d.kind === "choice" ? d.values[option.currentIndex] : check.checked ? d.on : "Off"
                        if (tools.engine.setPdfField(d.page, d.number, val)) edit.close()
                    }
                }
            }
        }
    }
}
