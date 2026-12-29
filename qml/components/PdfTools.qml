import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as Dialogs

Item {
    id: tools
    required property var engine
    readonly property var info: engine.pdfInfo
    readonly property bool opened: archiveTrust.visible || organizer.visible || sign.visible || signAs.visible || validation.visible || studio.visible || trust.visible || panel.visible || saveAs.visible || confirm.visible || discard.visible || edit.visible || detail.visible
    readonly property bool ready: info.available && info.scanned === info.pageCount && !info.unreadable
    readonly property var fields: engine.pdfFields.filter(f => f.kind !== "signature")
    readonly property var signatures: engine.pdfFields.filter(f => f.kind === "signature")
    property int section: 0
    property bool showAssociated: false
    property string feedback: ""
    property bool closingWindow: false
    readonly property bool canSign: ready && !!info.certificates && !!info.canFill && !info.xfa && !info.changed
                                    && (!info.signed || !!info.canAppendSignature) && !!info.incremental
    property var results: ({})
    function verifiedText(d) {
        if (!d.signed) return qsTranslate("MoRead", "此字段尚未签署")
        if (d.timestamp) return qsTranslate("MoRead", "文档时间戳 · 请在长期验证中查看证据链")
        const result = results[d.number]
        return result ? result.title : (info.certificates ? qsTranslate("MoRead", "未验证 · 点击验证查看签名和证书链") : qsTranslate("MoRead", "本平台未提供证书验证"))
    }
    function checkSignature(d) {
        let data = engine.verifyPdfSignature(d.page, d.number)
        if (!data.title) data.title = qsTranslate("MoRead", "未能确认签名")
        let updated = Object.assign({}, results)
        updated[d.number] = data
        results = updated
        validation.report = data
        validation.open()
    }
    signal discardApproved(bool windowClose)
    signal inspectionRequested()

    function redactSelection() { organizer.show(true) }
    function organize() { organizer.show() }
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

    PdfOrganizer { id: organizer; engine: tools.engine }
    PdfTrustPanel { id: archiveTrust; engine: tools.engine }
    PdfStudio {
        id: studio
        engine: tools.engine
        onDiscardApproved: windowClose => tools.discardApproved(windowClose)
    }
    Sheet {
        id: trust
        contentItem: ColumnLayout {
            spacing: 15
            Heading { text: qsTranslate("MoRead", "信任这份 PDF 并运行脚本？") }
            LabelText {
                text: qsTranslate("MoRead", "交互表单会在 Windows AppContainer 沙箱中执行 JavaScript 和 XFA，包括打开文档时触发的脚本。仅对可信来源使用。")
            }
            LabelText { text: tools.info.filePath || ""; color: Theme.accent }
            LabelText { text: qsTranslate("MoRead", "不授予网络能力。外部文件、邮件、网址和提交回调均已停用。每次操作限时 30 秒，只能另存副本。") }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Mini { text: qsTranslate("MoRead", "取消"); onClicked: trust.close() }
                PillButton { text: qsTranslate("MoRead", "仅本次运行"); compact: true; objectName: "allowInteractivePdf"; onClicked: { trust.close(); studio.start(true) } }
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
                Heading { text: qsTranslate("MoRead", "PDF 工具") }
                LabelText {
                    text: tools.engine.title
                    elide: Text.ElideMiddle
                    maximumLineCount: 1
                    horizontalAlignment: Text.AlignRight
                    color: Theme.muted
                }
                Mini {
                    objectName: "inspectPdf"
                    text: qsTranslate("MoRead", "文档检查")
                    onClicked: { panel.close(); tools.inspectionRequested() }
                }
                Mini {
                    objectName: "organizePdf"
                    text: tools.engine.pdfOrganizer.busy ? qsTranslate("MoRead", "处理进度") : qsTranslate("MoRead", "整理与导出")
                    onClicked: { panel.close(); organizer.show() }
                }
                IconButton { icon: "x"; buttonSize: 30; tooltip: qsTranslate("MoRead", "关闭"); onClicked: panel.close() }
            }
            RowLayout {
                spacing: 6
                Repeater {
                    model: [qsTranslate("MoRead", "内嵌批注 · ") + tools.engine.embeddedNotes.length,
                            qsTranslate("MoRead", "表单 · ") + tools.fields.length, qsTranslate("MoRead", "图层 · ") + tools.engine.pdfLayers.length,
                            qsTranslate("MoRead", "页面对象"), qsTranslate("MoRead", "签名 · ") + tools.signatures.length, qsTranslate("MoRead", "文档属性")]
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
                text: !tools.info.available ? qsTranslate("MoRead", "PDF 扩展不可用 · ") + (tools.info.error || qsTranslate("MoRead", "请先解锁文档"))
                      : tools.info.unreadable ? qsTranslate("MoRead", "有 ") + tools.info.unreadable + qsTranslate("MoRead", " 页无法完整读取，已停用写入。")
                      : !tools.ready ? qsTranslate("MoRead", "正在读取批注与表单 · ") + tools.info.scanned + " / " + tools.info.pageCount
                      : qsTranslate("MoRead", "本文件含数字签名。编辑会影响签名有效性，仅可另存副本。")
            }
            RowLayout {
                visible: tools.section === 4 && (!!tools.info.certificates || tools.engine.pdfTrust.available)
                Layout.fillWidth: true
                LabelText {
                    text: tools.info.canAppendSignature ? qsTranslate("MoRead", "可在副本上追加签名。原签名覆盖先前版本，请分别检查各次签名。")
                        : tools.info.signed ? qsTranslate("MoRead", "验证使用 Windows 证书链和本机吊销缓存。后续修订将单独提示。")
                        : tools.info.changed ? qsTranslate("MoRead", "签署前请先保存表单。") : qsTranslate("MoRead", "用 Windows 个人证书签署磁盘上的 PDF，保留未签署原件。")
                }
                Mini {
                    text: qsTranslate("MoRead", "长期验证与时间戳…")
                    objectName: "openPdfTrust"
                    visible: tools.engine.pdfTrust.available
                    enabled: !!tools.info.available && !tools.info.changed
                    onClicked: archiveTrust.show()
                }
                Mini {
                    text: tools.info.signed ? qsTranslate("MoRead", "追加签名…") : qsTranslate("MoRead", "在此页签署…")
                    objectName: "newPdfSignature"
                    visible: !tools.info.signed || !!tools.info.canAppendSignature
                    enabled: tools.canSign && !!tools.info.canEdit
                    onClicked: sign.begin({page: tools.engine.currentPage, number: 0})
                }
            }
            RowLayout {
                visible: tools.engine.pdfStudio.available && (tools.section === 1 || tools.section === 3)
                Layout.fillWidth: true
                LabelText {
                    text: tools.section === 1 ? (tools.info.xfa ? qsTranslate("MoRead", "检测到 XFA，动态字段请使用交互表单。") : qsTranslate("MoRead", "标准填写不运行脚本。需要联动或计算时，请使用交互表单。"))
                           : qsTranslate("MoRead", "查看页面资源，或编辑文字、图片和路径。编辑结果另存副本。")
                }
                Mini {
                    text: tools.section === 1 ? qsTranslate("MoRead", "交互表单…") : qsTranslate("MoRead", "编辑页面对象")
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
                    placeholderText: tools.section === 0 ? qsTranslate("MoRead", "按作者、类型或批注内容筛选") : qsTranslate("MoRead", "搜索字段名称或值")
                    Accessible.name: placeholderText
                }
                Mini {
                    visible: tools.section === 0 && tools.engine.pdfAssociations.length > 0
                    text: tools.showAssociated ? qsTranslate("MoRead", "仅批注") : qsTranslate("MoRead", "含关联项")
                    onClicked: tools.showAssociated = !tools.showAssociated
                }
                Mini {
                    visible: tools.section === 0
                    text: qsTranslate("MoRead", "合并导出 Markdown")
                    enabled: tools.ready
                    onClicked: if (tools.engine.exportAnnotations("pdf-md")) panel.close()
                }
                Mini {
                    visible: tools.section === 0
                    text: qsTranslate("MoRead", "合并导出 JSON")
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
                    const permission = value => value === undefined ? qsTranslate("MoRead", "未检查")
                            : value ? qsTranslate("MoRead", "允许") : qsTranslate("MoRead", "受限")
                    let props = [[qsTranslate("MoRead", "文件"), i.filePath], [qsTranslate("MoRead", "标题"), i.Title], [qsTranslate("MoRead", "作者"), i.Author], [qsTranslate("MoRead", "主题"), i.Subject],
                        [qsTranslate("MoRead", "关键词"), i.Keywords], [qsTranslate("MoRead", "创建工具"), i.Creator], [qsTranslate("MoRead", "生成程序"), i.Producer],
                        [qsTranslate("MoRead", "创建时间"), i.CreationDate], [qsTranslate("MoRead", "修改时间"), i.ModDate],
                        [qsTranslate("MoRead", "版本与大小"), i.version + "   ·   " + i.pageCount + qsTranslate("MoRead", " 页   ·   ") + (i.fileSize / 1048576).toFixed(2) + " MB"],
                        [qsTranslate("MoRead", "权限"), (i.encrypted ? qsTranslate("MoRead", "已加密") : qsTranslate("MoRead", "未加密")) + "   ·   " + (i.canAnnotate ? qsTranslate("MoRead", "可批注") : qsTranslate("MoRead", "禁止批注"))
                                + "   ·   " + (i.canFill ? qsTranslate("MoRead", "可填表") : qsTranslate("MoRead", "禁止填表"))],
                        [qsTranslate("MoRead", "打印"), !i.canPrint ? permission(i.canPrint)
                            : i.canPrintHigh ? qsTranslate("MoRead", "允许高质量打印") : qsTranslate("MoRead", "仅低分辨率")],
                        [qsTranslate("MoRead", "复制与提取"), permission(i.canCopy)],
                        [qsTranslate("MoRead", "修改内容"), permission(i.canEdit)],
                        [qsTranslate("MoRead", "页面重组"), permission(i.canAssemble)],
                        [qsTranslate("MoRead", "辅助功能提取"), permission(i.canAccess)],
                        [qsTranslate("MoRead", "对象数"), String(i.objects)], [qsTranslate("MoRead", "保存方式"), i.incremental ? qsTranslate("MoRead", "增量写入 · 保留原来的修订记录") : qsTranslate("MoRead", "文件需修复，已停用写入")],
                        [qsTranslate("MoRead", "表单与脚本"), (i.xfa ? qsTranslate("MoRead", "含 XFA 表单") : qsTranslate("MoRead", "无 XFA")) + "   ·   " + (i.scripts ? qsTranslate("MoRead", "检测到脚本或动作") : qsTranslate("MoRead", "未发现文档级脚本"))],
                        [qsTranslate("MoRead", "关联项"), tools.engine.pdfAssociations.length + qsTranslate("MoRead", " 个链接或弹窗")]]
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
                                    let at = d.page === undefined ? "" : d.page < 0 ? qsTranslate("MoRead", "文档级  ·  ") : (qsTranslate("MoRead", "第 %1 页").arg((d.page + 1)) + "   ·   ")
                                    if (card.tab === 0) return at + (d.label || "") + (d.author ? "   ·   " + d.author : "")
                                            + (d.replyTo ? qsTranslate("MoRead", "   ↳ 回复 ") + (d.replyAuthor || "#" + d.replyTo) : "")
                                            + (d.parent ? qsTranslate("MoRead", "   ·   关联 #") + d.parent : "")
                                    if (card.tab === 1) return at + d.name + (d.required ? qsTranslate("MoRead", "   ·   必填") : "") + (d.readOnly ? qsTranslate("MoRead", "   ·   只读") : "")
                                            + (d.kind === "multi" ? qsTranslate("MoRead", "   ·   多选") : "")
                                    if (card.tab === 4) return at + d.name + (d.signed ? qsTranslate("MoRead", "   ·   已签署") : qsTranslate("MoRead", "   ·   未签署"))
                                    return d.name || d.label || ""
                                }
                            }
                            LabelText {
                                visible: text.length > 0
                                text: {
                                    let d = card.dataRow
                                    if (card.tab === 0) return d.note || d.subject || d.attachment || d.action || tools.engine.pdfMarkupText(d) || qsTranslate("MoRead", "无批注正文")
                                    if (card.tab === 1) {
                                        if (d.kind === "private") return qsTranslate("MoRead", "此类字段不予显示")
                                        if (d.kind === "check" || d.kind === "radio") return d.checked ? qsTranslate("MoRead", "已勾选") : qsTranslate("MoRead", "未勾选")
                                        return d.value || qsTranslate("MoRead", "未填写")
                                    }
                                    if (card.tab === 4) return [d.signer, d.time, d.place, d.reason, d.subFilter, d.contact,
                                                              (d.byteRanges || []).join(" / "), tools.verifiedText(d)].filter(Boolean).join("   ·   ")
                                    return d.detail || ""
                                }
                            }
                        }
                        Mini {
                            visible: card.tab === 4 && !!card.dataRow.timestamp && tools.engine.pdfTrust.available
                            text: qsTranslate("MoRead", "验证时间戳")
                            onClicked: archiveTrust.show()
                        }
                        Mini {
                            visible: card.tab === 4 && !!tools.info.certificates && !card.dataRow.timestamp && (card.dataRow.signed || !!card.dataRow.canSign)
                            enabled: !!card.dataRow.signed || tools.canSign
                            text: card.dataRow.signed ? qsTranslate("MoRead", "验证") : qsTranslate("MoRead", "签署…")
                            objectName: "signatureAction_" + card.index
                            onClicked: {
                                if (card.dataRow.signed) tools.checkSignature(card.dataRow)
                                else sign.begin(card.dataRow)
                            }
                        }
                        Mini {
                            visible: card.tab === 0 || card.tab === 4
                            text: qsTranslate("MoRead", "详情")
                            onClicked: detail.begin(card.dataRow)
                        }
                        Mini {
                            visible: card.tab === 0 || card.tab === 1 || (card.tab === 4 && card.dataRow.page >= 0)
                            text: qsTranslate("MoRead", "定位")
                            onClicked: {
                                tools.engine.locatePdfItem(card.dataRow.page, card.dataRow.rect)
                                panel.close()
                            }
                        }
                        PillButton {
                            visible: card.tab === 1 && !card.dataRow.readOnly
                            compact: true
                            objectName: "editPdfField_" + card.index
                            text: qsTranslate("MoRead", "填写")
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
                    text: tools.section <= 1 && find.text.trim() ? qsTranslate("MoRead", "没有匹配项") : [qsTranslate("MoRead", "没有其他阅读器留下的批注。墨阅本地标注可从“标注与笔记”查看。"), qsTranslate("MoRead", "未发现可列出的表单字段"),
                           qsTranslate("MoRead", "这份 PDF 没有可切换的图层"), qsTranslate("MoRead", "本页没有可列出的资源"), qsTranslate("MoRead", "未发现签名字段"), qsTranslate("MoRead", "没有可读的文档属性")][tools.section]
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
                    text: qsTranslate("MoRead", "墨阅本地标注 ") + tools.engine.annotationCount + qsTranslate("MoRead", " 条") + (tools.info.changed ? qsTranslate("MoRead", "   ·   表单修改待保存") : "")
                    color: tools.info.changed ? Theme.danger : Theme.muted
                }
                Mini {
                    objectName: "pdfWriteCurrent"
                    text: qsTranslate("MoRead", "写回当前 PDF")
                    enabled: tools.ready && !tools.info.signed
                    onClicked: tools.requestWrite()
                }
                PillButton {
                    objectName: "pdfSaveCopy"
                    text: qsTranslate("MoRead", "另存批注副本")
                    compact: true
                    enabled: tools.ready
                    onClicked: tools.saveCopy()
                }
            }
        }
    }

    Dialogs.FileDialog {
        id: saveAs
        title: qsTranslate("MoRead", "保存带标准批注的 PDF 副本")
        fileMode: Dialogs.FileDialog.SaveFile
        nameFilters: [qsTranslate("MoRead", "PDF 文档 (*.pdf)")]
        defaultSuffix: "pdf"
        onAccepted: tools.commit(selectedFile.toString(), false)
    }
    Sheet {
        id: confirm
        contentItem: ColumnLayout {
            spacing: 16
            Heading { text: tools.info.linked ? qsTranslate("MoRead", "确认写回引用的原件？") : qsTranslate("MoRead", "确认写回书库中的 PDF？") }
            LabelText {
                text: (tools.info.linked ? qsTranslate("MoRead", "此书使用引用模式，将修改原始文件。") : qsTranslate("MoRead", "将修改导入书库的文件，导入前的原件不受影响。"))
                    + qsTranslate("MoRead", "现有的墨阅批注会与本书当前标注同步，包括已删除的条目。其他阅读器的批注将保留。")
            }
            LabelText { text: tools.info.filePath || ""; color: Theme.muted }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Mini { text: qsTranslate("MoRead", "取消"); onClicked: confirm.close() }
                PillButton {
                    compact: true
                    text: qsTranslate("MoRead", "确认写回")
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
            Heading { text: qsTranslate("MoRead", "还有未保存的 PDF 表单") }
            LabelText { text: tools.engine.title + qsTranslate("MoRead", " 的表单修改会在关闭标签时丢失。书库标注已经独立保存。") }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Mini { text: qsTranslate("MoRead", "继续阅读"); onClicked: discard.close() }
                Mini {
                    text: qsTranslate("MoRead", "放弃表单")
                    objectName: "discardFormEdits"
                    onClicked: { discard.close(); tools.discardApproved(tools.closingWindow) }
                }
                PillButton { compact: true; text: qsTranslate("MoRead", "保存副本"); onClicked: tools.saveCopy() }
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
                text = [data.signed ? qsTranslate("MoRead", "已签署") : qsTranslate("MoRead", "未签署"), data.signer, data.time, data.place, data.reason,
                        data.subFilter, data.contact, (data.byteRanges || []).join(" / "),
                        tools.info.certified ? qsTranslate("MoRead", "文档含认证限制，禁止追加签署") : "",
                        tools.info.hasDss ? qsTranslate("MoRead", "含 DSS 验证资料，尚未评估长期有效性") : "",
                        tools.verifiedText(data)]
            } else if (data.kind) {
                text = [qsTranslate("MoRead", "只读字段"), data.kind === "private" ? qsTranslate("MoRead", "此类字段不予显示") : data.value]
            } else {
                const excerpt = tools.engine.pdfMarkupText(data)
                const replies = tools.engine.embeddedNotes.filter(n => data.number && n.replyTo === data.number)
                text = [qsTranslate("MoRead", "对象 #") + data.number + (data.id ? "   ·   " + data.id : ""),
                        data.author ? qsTranslate("MoRead", "作者  ") + data.author : "", data.subject, data.note,
                        data.created ? qsTranslate("MoRead", "创建  ") + data.created : "", data.modified ? qsTranslate("MoRead", "修改  ") + data.modified : "",
                        data.replyTo ? (data.replyType === "Group" ? qsTranslate("MoRead", "分组 #") : qsTranslate("MoRead", "回复 #")) + data.replyTo + "  " + (data.replyAuthor || "") + "\n" + (data.replyExcerpt || "") : "",
                        data.popup ? qsTranslate("MoRead", "弹窗 #") + data.popup : "", data.parent ? qsTranslate("MoRead", "父对象 #") + data.parent : "",
                        data.hasAppearance ? qsTranslate("MoRead", "原始外观") + (data.appearance ? " #" + data.appearance : qsTranslate("MoRead", " · 多状态")) : qsTranslate("MoRead", "未提供标准外观流"),
                        data.attachment ? qsTranslate("MoRead", "附件  ") + data.attachment : "", data.action ? qsTranslate("MoRead", "动作  ") + data.action : "",
                        data.state, excerpt && excerpt !== data.note ? qsTranslate("MoRead", "原文\n") + excerpt : "",
                        replies.length ? qsTranslate("MoRead", "回复\n") + replies.map(n => (n.author || "#" + n.number) + "  " + (n.note || n.state || "")).join("\n") : ""]
            }
            body.text = text.filter(Boolean).join("\n\n") || qsTranslate("MoRead", "没有附加文字")
            body.cursorPosition = 0
            open()
        }
        contentItem: ColumnLayout {
            spacing: 12
            Heading {
                text: (detail.item.page < 0 ? qsTranslate("MoRead", "文档级 · ") : qsTranslate("MoRead", "第 %1 页").arg(((detail.item.page || 0) + 1)) + " · ") + (detail.item.name || detail.item.label || qsTranslate("MoRead", "批注"))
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
                Mini { text: qsTranslate("MoRead", "复制文字"); onClicked: { if (!body.selectedText) body.selectAll(); body.copy() } }
                PillButton { compact: true; text: qsTranslate("MoRead", "关闭"); onClicked: detail.close() }
            }
        }
    }

    Sheet {
        id: validation
        property var report: ({})
        height: Math.min(490, Overlay.overlay.height - 30)
        contentItem: ColumnLayout {
            spacing: 15
            Heading { text: validation.report.title || "" }
            ScrollView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                TextArea {
                    text: validation.report.detail || ""
                    Accessible.name: validation.report.title || ""
                    color: Theme.ink
                    selectByMouse: true
                    readOnly: true
                    wrapMode: TextEdit.Wrap
                    textFormat: TextEdit.PlainText
                    background: null
                }
            }
            Mini { Layout.alignment: Qt.AlignRight; text: qsTranslate("MoRead", "关闭"); onClicked: validation.close() }
        }
    }
    Sheet {
        id: sign
        onClosed: { tsa.clear(); checkRevocation.checked = false }
        property var field: ({})
        property string status: ""
        function begin(data) {
            field = data
            status = ""
            reason.clear()
            location.clear()
            tsa.clear()
            corner.currentIndex = tools.info.signed ? 1 : 0
            open()
        }
        width: Math.min(526, Overlay.overlay.width - 30)
        height: Math.min(Overlay.overlay.height - 30, signFields.implicitHeight + 44)
        contentItem: ScrollView {
            id: signScroll
            clip: true
            contentWidth: availableWidth
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ColumnLayout {
                id: signFields
                width: signScroll.availableWidth - 12
                spacing: 12
                Heading { text: qsTranslate("MoRead", "数字签署 · 第 %1 页").arg((sign.field.page || 0) + 1) }
                LabelText {
                    text: sign.field.number ? qsTranslate("MoRead", "将填写空白签名字段“%1”。").arg(sign.field.name) : qsTranslate("MoRead", "将在页面边角新建可见签名栏，请避开正文。")
                }
                ComboBox {
                    id: corner
                    visible: !sign.field.number
                    Layout.fillWidth: true
                    model: [qsTranslate("MoRead", "右下角"), qsTranslate("MoRead", "左下角"), qsTranslate("MoRead", "右上角"), qsTranslate("MoRead", "左上角")]
                    Accessible.name: qsTranslate("MoRead", "签名位置")
                }
                TextField { id: reason; Layout.fillWidth: true; maximumLength: 512; placeholderText: qsTranslate("MoRead", "签署原因（可选）") }
                TextField { id: location; Layout.fillWidth: true; maximumLength: 256; placeholderText: qsTranslate("MoRead", "地点（可选）") }
                TextField {
                    id: tsa
                    objectName: "timestampEndpoint"
                    Layout.fillWidth: true
                    maximumLength: 2048
                    placeholderText: qsTranslate("MoRead", "RFC 3161 时间戳服务（可选，https://）")
                    Accessible.name: placeholderText
                    selectByMouse: true
                }
                LabelText {
                    visible: !!tsa.text
                    text: qsTranslate("MoRead", "将向此服务发送签名摘要，不上传 PDF。时间戳不可信时取消保存。")
                }
                RowLayout {
                    visible: !!tsa.text.trim()
                    Layout.fillWidth: true
                    CheckBox {
                        id: checkRevocation
                        objectName: "onlineCertificateStatus"
                        Accessible.name: networkConsent.text
                    }
                    LabelText {
                        id: networkConsent
                        text: qsTranslate("MoRead", "本次允许 Windows 向证书颁发机构查询吊销状态，可能发送证书标识。未勾选时只使用本地缓存。")
                    }
                }
                LabelText {
                    visible: !!tools.info.signed
                    color: Theme.accent
                    text: qsTranslate("MoRead", "正在追加签署。仅新增一个修订，会保留先前的签名。此操作不判断已有签名是否可信。")
                }
                LabelText {
                    text: qsTranslate("MoRead", "请选择副本路径，然后从 Windows 个人证书库选择证书。确认选择将执行数字签署。仅签署磁盘上的内容，请提前写回需要签署的批注和表单。")
                }
                LabelText { visible: !!sign.status; color: Theme.danger; text: sign.status }
                RowLayout {
                    Layout.alignment: Qt.AlignRight
                    Mini { text: qsTranslate("MoRead", "取消"); onClicked: sign.close() }
                    PillButton {
                        compact: true
                        text: qsTranslate("MoRead", "选择副本路径和证书")
                        onClicked: { signAs.selectedFile = tools.info.suggestedSigned; signAs.open() }
                    }
                }
            }
        }
    }
    Dialogs.FileDialog {
        id: signAs
        title: qsTranslate("MoRead", "保存数字签名副本")
        fileMode: Dialogs.FileDialog.SaveFile
        nameFilters: [qsTranslate("MoRead", "PDF 文档 (*.pdf)")]
        defaultSuffix: "pdf"
        onAccepted: {
            sign.status = tools.engine.signPdf(selectedFile.toString(), sign.field.page, sign.field.number,
                                                reason.text, location.text, ["bottomRight", "bottomLeft", "topRight", "topLeft"][corner.currentIndex],
                                                tsa.text.trim(), !!tsa.text.trim() && checkRevocation.checked)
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
            Heading { text: edit.field.name || qsTranslate("MoRead", "填写表单") }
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
                Accessible.name: edit.field.name || qsTranslate("MoRead", "表单值")
                font { family: Theme.uiFont; pixelSize: 15 }
                background: Rectangle { radius: 8; color: "white"; border.color: input.activeFocus ? Theme.accent : Theme.line }
            }
            LabelText {
                text: [edit.field.fullName !== edit.field.name ? edit.field.fullName : "", edit.field.required ? qsTranslate("MoRead", "必填") : "",
                       edit.field.limit ? qsTranslate("MoRead", "至多 ") + edit.field.limit + qsTranslate("MoRead", " 字") : "", edit.field.scripted ? qsTranslate("MoRead", "标准填写模式未执行脚本") : ""].filter(Boolean).join("  ·  ")
                visible: text.length > 0
            }
            ComboBox {
                id: option; visible: edit.field.kind === "choice"; editable: !!edit.field.editable
                model: edit.field.choices || []; Layout.fillWidth: true
                Accessible.name: edit.field.name || qsTranslate("MoRead", "选择一项")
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
                text: edit.field.kind === "radio" ? qsTranslate("MoRead", "选中此项") : qsTranslate("MoRead", "勾选")
            }
            LabelText { visible: !!tools.feedback; text: tools.feedback; color: Theme.danger }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Mini { text: qsTranslate("MoRead", "取消"); onClicked: edit.close() }
                PillButton {
                    text: qsTranslate("MoRead", "应用到当前文档")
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
