import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as Dialogs

Item {
    id: tools
    required property var engine
    readonly property var info: engine.pdfInfo
    readonly property bool opened: sign.visible || signAs.visible || validation.visible || studio.visible || trust.visible || panel.visible || saveAs.visible || confirm.visible || discard.visible || edit.visible || detail.visible
    readonly property bool ready: info.available && info.scanned === info.pageCount && !info.unreadable
    readonly property var fields: engine.pdfFields.filter(f => f.kind !== "signature")
    readonly property var signatures: engine.pdfFields.filter(f => f.kind === "signature")
    property int section: 0
    property bool showAssociated: false
    property string feedback: ""
    property bool closingWindow: false
    readonly property bool canSign: ready && !!info.certificates && !!info.canFill && !info.xfa && !info.changed && !info.signed && !!info.incremental
    property var results: ({})
    function verifiedText(d) {
        if (!d.signed) return "此字段尚未签署"
        const result = results[d.number]
        return result ? result.title : (info.certificates ? "未验证 · 点击验证查看签名和证书链" : "本平台未提供证书验证")
    }
    function checkSignature(d) {
        let data = engine.verifyPdfSignature(d.page, d.number)
        if (!data.title) data.title = "未能确认签名"
        let updated = Object.assign({}, results)
        updated[d.number] = data
        results = updated
        validation.report = data
        validation.open()
    }
    signal discardApproved(bool windowClose)

    function open(which = 0) {
        showAssociated = false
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
        if (studio.visible) { studio.leave(false, true, windowClose); return false }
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
        function onBookChanged() { tools.results = ({}) }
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

    PdfStudio {
        id: studio
        engine: tools.engine
        onDiscardApproved: windowClose => tools.discardApproved(windowClose)
    }
    Sheet {
        id: trust
        contentItem: ColumnLayout {
            spacing: 15
            Heading { text: "信任这份 PDF 并运行脚本？" }
            LabelText {
                text: "交互表单会在单独的进程中执行文档 JavaScript 和 XFA 动作，包括打开文件时触发的脚本。仅对可信来源使用。"
            }
            LabelText { text: tools.info.filePath || ""; color: Theme.accent }
            LabelText { text: "不提供网络提交、邮件、外部文件和网址打开功能。关闭后信任失效，填写内容仅另存为副本。" }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Mini { text: "取消"; onClicked: trust.close() }
                PillButton { text: "仅本次运行"; compact: true; objectName: "allowInteractivePdf"; onClicked: { trust.close(); studio.start(true) } }
            }
        }
    }
    Sheet {
        id: panel
        objectName: "pdfWorkbench"
        width: Math.min(902, Overlay.overlay.width - 42)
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
                visible: tools.section === 4 && !!tools.info.certificates
                Layout.fillWidth: true
                LabelText {
                    text: tools.info.signed ? "验证使用 Windows 证书链和本机吊销缓存。后续修订将单独提示。"
                        : tools.info.changed ? "签署前请先保存表单。" : "用 Windows 个人证书签署磁盘上的 PDF，保留未签署原件。"
                }
                Mini {
                    text: "在此页签署…"
                    objectName: "newPdfSignature"
                    visible: !tools.info.signed
                    enabled: tools.canSign && !!tools.info.canEdit
                    onClicked: sign.begin({page: tools.engine.currentPage, number: 0})
                }
            }
            RowLayout {
                visible: tools.engine.pdfStudio.available && (tools.section === 1 || tools.section === 3)
                Layout.fillWidth: true
                LabelText {
                    text: tools.section === 1 ? (tools.info.xfa ? "检测到 XFA，动态字段请使用交互表单。" : "标准填写不运行脚本。需要联动或计算时，请使用交互表单。")
                           : "查看页面资源，或编辑文字、图片和路径。编辑结果另存副本。"
                }
                Mini {
                    text: tools.section === 1 ? "交互表单…" : "编辑页面对象"
                    objectName: "openPdfStudio"
                    enabled: tools.ready && (tools.section === 1 ? !!tools.info.canFill : !!tools.info.canEdit && !tools.info.xfa)
                    onClicked: { if (tools.section === 1) trust.open(); else studio.start(false) }
                }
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
                    visible: tools.section === 0 && tools.engine.pdfAssociations.length > 0
                    text: tools.showAssociated ? "仅批注" : "含关联项"
                    onClicked: tools.showAssociated = !tools.showAssociated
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
                        const entries = tools.section === 0 ? (tools.showAssociated ? tools.engine.embeddedNotes.concat(tools.engine.pdfAssociations)
                                                                                  : tools.engine.embeddedNotes) : tools.fields
                        const term = find.text.trim().toLowerCase()
                        if (!term) return entries
                        return entries.filter(d => [d.name, d.fullName, d.label, d.author, d.note, d.subject, d.value, d.replyAuthor, d.attachment, d.id, d.number]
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
                        ["对象数", String(i.objects)], ["保存方式", i.incremental ? "增量写入 · 保留原来的修订记录" : "文件需修复，已停用写入"],
                        ["表单与脚本", (i.xfa ? "含 XFA 表单" : "无 XFA") + "   ·   " + (i.scripts ? "检测到脚本或动作" : "未发现文档级脚本")],
                        ["关联项", tools.engine.pdfAssociations.length + " 个链接或弹窗"]]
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
                                    let at = d.page === undefined ? "" : d.page < 0 ? "文档级  ·  " : ("第 " + (d.page + 1) + " 页   ·   ")
                                    if (card.tab === 0) return at + (d.label || "") + (d.author ? "   ·   " + d.author : "")
                                            + (d.replyTo ? "   ↳ 回复 " + (d.replyAuthor || "#" + d.replyTo) : "")
                                            + (d.parent ? "   ·   关联 #" + d.parent : "")
                                    if (card.tab === 1) return at + d.name + (d.required ? "   ·   必填" : "") + (d.readOnly ? "   ·   只读" : "")
                                            + (d.kind === "multi" ? "   ·   多选" : "")
                                    if (card.tab === 4) return at + d.name + (d.signed ? "   ·   已签署" : "   ·   未签署")
                                    return d.name || d.label || ""
                                }
                            }
                            LabelText {
                                visible: text.length > 0
                                text: {
                                    let d = card.dataRow
                                    if (card.tab === 0) return d.note || d.subject || d.attachment || d.action || tools.engine.pdfMarkupText(d) || "无批注正文"
                                    if (card.tab === 1) {
                                        if (d.kind === "private") return "此类字段不予显示"
                                        if (d.kind === "check" || d.kind === "radio") return d.checked ? "已勾选" : "未勾选"
                                        return d.value || "未填写"
                                    }
                                    if (card.tab === 4) return [d.signer, d.time, d.place, d.reason, d.subFilter, d.contact,
                                                              (d.byteRanges || []).join(" / "), tools.verifiedText(d)].filter(Boolean).join("   ·   ")
                                    return d.detail || ""
                                }
                            }
                        }
                        Mini {
                            visible: card.tab === 4 && !!tools.info.certificates && (card.dataRow.signed || !!card.dataRow.canSign)
                            enabled: !!card.dataRow.signed || tools.canSign
                            text: card.dataRow.signed ? "验证" : "签署…"
                            objectName: "signatureAction_" + card.index
                            onClicked: {
                                if (card.dataRow.signed) tools.checkSignature(card.dataRow)
                                else sign.begin(card.dataRow)
                            }
                        }
                        Mini {
                            visible: card.tab === 0 || card.tab === 4
                            text: "详情"
                            onClicked: detail.begin(card.dataRow)
                        }
                        Mini {
                            visible: card.tab === 0 || card.tab === 1 || (card.tab === 4 && card.dataRow.page >= 0)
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
                        data.subFilter, data.contact, (data.byteRanges || []).join(" / "), tools.verifiedText(data)]
            } else if (data.kind) {
                text = ["只读字段", data.kind === "private" ? "此类字段不予显示" : data.value]
            } else {
                const excerpt = tools.engine.pdfMarkupText(data)
                const replies = tools.engine.embeddedNotes.filter(n => data.number && n.replyTo === data.number)
                text = ["对象 #" + data.number + (data.id ? "   ·   " + data.id : ""),
                        data.author ? "作者  " + data.author : "", data.subject, data.note,
                        data.created ? "创建  " + data.created : "", data.modified ? "修改  " + data.modified : "",
                        data.replyTo ? (data.replyType === "Group" ? "分组 #" : "回复 #") + data.replyTo + "  " + (data.replyAuthor || "") + "\n" + (data.replyExcerpt || "") : "",
                        data.popup ? "弹窗 #" + data.popup : "", data.parent ? "父对象 #" + data.parent : "",
                        data.hasAppearance ? "原始外观" + (data.appearance ? " #" + data.appearance : " · 多状态") : "未提供标准外观流",
                        data.attachment ? "附件  " + data.attachment : "", data.action ? "动作  " + data.action : "",
                        data.state, excerpt && excerpt !== data.note ? "原文\n" + excerpt : "",
                        replies.length ? "回复\n" + replies.map(n => (n.author || "#" + n.number) + "  " + (n.note || n.state || "")).join("\n") : ""]
            }
            body.text = text.filter(Boolean).join("\n\n") || "没有附加文字"
            body.cursorPosition = 0
            open()
        }
        contentItem: ColumnLayout {
            spacing: 12
            Heading {
                text: (detail.item.page < 0 ? "文档级 · " : "第 " + ((detail.item.page || 0) + 1) + " 页 · ") + (detail.item.name || detail.item.label || "批注")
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
        id: validation
        property var report: ({})
        contentItem: ColumnLayout {
            spacing: 15
            Heading { text: validation.report.title || "" }
            LabelText { text: validation.report.detail || ""; color: Theme.ink }
            Mini { Layout.alignment: Qt.AlignRight; text: "关闭"; onClicked: validation.close() }
        }
    }
    Sheet {
        id: sign
        property var field: ({})
        property string status: ""
        function begin(data) {
            field = data
            status = ""
            reason.clear()
            location.clear()
            corner.currentIndex = 0
            open()
        }
        contentItem: ColumnLayout {
            spacing: 12
            Heading { text: "数字签署 · 第 " + ((sign.field.page || 0) + 1) + " 页" }
            LabelText {
                text: sign.field.number ? "将填写空白签名字段 “" + sign.field.name + "”。" : "将在页面边角新建可见签名栏，请避开正文。"
            }
            ComboBox {
                id: corner
                visible: !sign.field.number
                Layout.fillWidth: true
                model: ["右下角", "左下角", "右上角", "左上角"]
                Accessible.name: "签名位置"
            }
            TextField { id: reason; Layout.fillWidth: true; maximumLength: 512; placeholderText: "签署原因（可选）" }
            TextField { id: location; Layout.fillWidth: true; maximumLength: 256; placeholderText: "地点（可选）" }
            LabelText {
                text: "请选择副本路径，然后从 Windows 个人证书库选择证书。确认选择将执行数字签署。仅签署磁盘上的内容，请提前写回需要签署的批注和表单。"
            }
            LabelText { visible: !!sign.status; color: Theme.danger; text: sign.status }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Mini { text: "取消"; onClicked: sign.close() }
                PillButton {
                    compact: true
                    text: "选择副本路径和证书"
                    onClicked: { signAs.selectedFile = tools.info.suggestedSigned; signAs.open() }
                }
            }
        }
    }
    Dialogs.FileDialog {
        id: signAs
        title: "保存数字签名副本"
        fileMode: Dialogs.FileDialog.SaveFile
        nameFilters: ["PDF 文档 (*.pdf)"]
        defaultSuffix: "pdf"
        onAccepted: {
            sign.status = tools.engine.signPdf(selectedFile.toString(), sign.field.page, sign.field.number,
                                                reason.text, location.text, ["bottomRight", "bottomLeft", "topRight", "topLeft"][corner.currentIndex])
            if (!sign.status) { sign.close(); panel.close() }
        }
    }
    Sheet {
        id: edit
        property var field: ({})
        property var selected: []
        closePolicy: Popup.CloseOnEscape
        function begin(data) {
            field = data
            selected = (data.selected || []).slice()
            input.text = data.value || ""
            option.currentIndex = (data.values || []).indexOf(data.value)
            if (data.editable && option.currentIndex < 0) option.editText = data.value || ""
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
            LabelText {
                text: [edit.field.fullName !== edit.field.name ? edit.field.fullName : "", edit.field.required ? "必填" : "",
                       edit.field.limit ? "至多 " + edit.field.limit + " 字" : "", edit.field.scripted ? "标准填写模式未执行脚本" : ""].filter(Boolean).join("  ·  ")
                visible: text.length > 0
            }
            ComboBox {
                id: option; visible: edit.field.kind === "choice"; editable: !!edit.field.editable
                model: edit.field.choices || []; Layout.fillWidth: true
                Accessible.name: edit.field.name || "选择一项"
            }
            ListView {
                id: choices
                objectName: "pdfMultiOptions"
                clip: true
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(190, Math.max(40, contentHeight))
                visible: edit.field.kind === "multi"
                model: visible ? (edit.field.choices || []) : []
                ScrollBar.vertical: ScrollBar {}
                delegate: CheckBox {
                    required property int index
                    required property string modelData
                    readonly property string entry: edit.field.values[index]
                    width: choices.width - 14
                    text: modelData
                    checked: edit.selected.indexOf(entry) >= 0
                    onClicked: edit.selected = checked ? edit.selected.concat([entry]) : edit.selected.filter(v => v !== entry)
                }
            }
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
                    enabled: (edit.field.kind !== "radio" || check.checked) && (edit.field.kind !== "choice" || !!edit.field.editable || option.currentIndex >= 0)
                    onClicked: {
                        Qt.inputMethod.commit()
                        let d = edit.field
                        let val = d.kind === "text" ? (d.multiline ? input.text : input.text.replace(/[\r\n]+/g, " "))
                                : d.kind === "multi" ? JSON.stringify(edit.selected)
                                : d.kind === "choice" ? (d.editable && option.editText !== option.currentText ? option.editText : d.values[option.currentIndex])
                                : check.checked ? d.on : "Off"
                        if (tools.engine.setPdfField(d.page, d.number, val)) edit.close()
                    }
                }
            }
        }
    }
}
