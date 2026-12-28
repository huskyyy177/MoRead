import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as Dialogs

Popup {
    id: panel
    required property var engine
    signal settingsRequested()
    signal copied()
    readonly property var service: library.ocr
    readonly property bool here: service.book === engine.bookId && service.busy
    property bool preview: false
    property var analysis: ({})
    property bool editing: false
    property string original: ""
    property bool discard: false
    readonly property bool modified: editing && result.text !== original
    readonly property var blocks: analysis.blocks || []
    readonly property var labels: ({
        abstract: qsTranslate("MoRead", "摘要"), algorithm: qsTranslate("MoRead", "算法"), aside_text: qsTranslate("MoRead", "边栏"), chart: qsTranslate("MoRead", "图表"), content: qsTranslate("MoRead", "目录"),
        display_formula: qsTranslate("MoRead", "独立公式"), doc_title: qsTranslate("MoRead", "文档标题"), figure_title: qsTranslate("MoRead", "图注"), footer: qsTranslate("MoRead", "页脚"),
        footer_image: qsTranslate("MoRead", "页脚图像"), footnote: qsTranslate("MoRead", "脚注"), formula_number: qsTranslate("MoRead", "公式编号"), header: qsTranslate("MoRead", "页眉"),
        header_image: qsTranslate("MoRead", "页眉图像"), image: qsTranslate("MoRead", "图像"), inline_formula: qsTranslate("MoRead", "行内公式"), number: qsTranslate("MoRead", "页码"),
        paragraph_title: qsTranslate("MoRead", "段落标题"), reference: qsTranslate("MoRead", "参考文献"), reference_content: qsTranslate("MoRead", "文献条目"),
        seal: qsTranslate("MoRead", "印章"), table: qsTranslate("MoRead", "表格"), text: qsTranslate("MoRead", "正文"), vertical_text: qsTranslate("MoRead", "竖排"), vision_footnote: qsTranslate("MoRead", "图表注释")
    })
    function leave() {
        if (modified && !discard) { discard = true; feedback = qsTranslate("MoRead", "有未保存的校正。再次关闭将放弃更改。"); return }
        editing = false
        close()
    }
    property string feedback: ""
    property bool confirmClear: false
    readonly property bool queued: panel.service.pendingBooks.indexOf(panel.engine.bookId) >= 0
    property int pane: 0
    property var chosen: ({})
    property int selectedVersion: 0
    property bool confirmRestore: false
    readonly property var history: analysis.history || []
    function escaped(text) {
        return text.replace(/&/g,"&amp;").replace(/</g,"&lt;").replace(/>/g,"&gt;").replace(/\n/g,"<br>")
    }
    function confidenceHtml() {
        const text = editing ? original : result.text
        let out = "", pos = 0
        for (const item of (analysis.uncertain || [])) {
            if (item[0] < pos || item[1] > text.length || item[1] <= item[0]) continue
            out += escaped(text.slice(pos, item[0])) + '<span style="color:#952F00; background-color:#FFE4B9">'
                   + escaped(text.slice(item[0], item[1])) + '</span>'
            pos = item[1]
        }
        return out + escaped(text.slice(pos))
    }
    function choose(index) {
        const item = history[index]
        selectedVersion = item ? item.version : 0
        chosen = selectedVersion ? engine.ocrVersion(analysis.page,selectedVersion) : ({})
        confirmRestore = false
    }
    function togglePane(value) {
        pane = pane === value ? 0 : value
        if (pane === 3) { versions.currentIndex = 0; choose(0) }
    }
    readonly property bool exportVisible: !panel.preview && engine.isPdf && engine.ocrSupported && engine.ocrCount > 0
                                         && !!engine.pdfInfo.canEdit && !engine.pdfInfo.signed
    property string label: ""
    objectName: "ocrPanel"
    width: Math.min(pane ? 1150 : 780, Overlay.overlay.width - 30)
    height: Math.min(pane ? 865 : 756, Overlay.overlay.height - 26)
    modal: true
    focus: true
    padding: 20
    anchors.centerIn: Overlay.overlay
    background: Rectangle { color: Theme.surface; radius: 16; border.color: Theme.line }
    Overlay.modal: Rectangle { color: "#61202A25" }
    closePolicy: modified ? Popup.NoAutoClose : Popup.CloseOnEscape | Popup.CloseOnPressOutside
    Shortcut { sequence: "Escape"; enabled: panel.visible && panel.modified; onActivated: panel.leave() }
    onClosed: { pane = 0; chosen = ({}); editing = false; discard = false; feedback = ""; analysis = ({}); original = "" }
    function show() {
        preview = false
        confirmClear = false; pane = 0
        feedback = ""
        label = qsTranslate("MoRead", "文字识别")
        update()
        open()
    }
    function update() {
        if (preview || editing) return
        analysis = engine.ocrAnalysis()
        if (pane === 3) choose(versions.currentIndex)
        if (!engine.ocrHere) pane = 0
        const body = engine.recognizedText()
        if (result.text === body) return
        result.text = body
        result.cursorPosition = 0
    }
    function present(text, title) {
        if (!text.length || editing) return
        feedback = ""
        pane = 0
        preview = true
        label = title
        result.text = text
        result.cursorPosition = 0
        open()
    }
    function extractBlock(mode) {
        feedback = ""
        const block = blocks[regionList.currentIndex]
        const cached = block && (mode === "formula" ? block.latex : block.tsv)
        if (cached) {
            present(cached, mode === "formula" ? qsTranslate("MoRead", "公式转 LaTeX") : qsTranslate("MoRead", "提取表格"))
            return
        }
        if (!engine.recognizeOcrBlock(analysis.page, regionList.currentIndex, mode) && !feedback)
            feedback = qsTranslate("MoRead", "此区域暂时无法提取，请重新选择。")
    }
    Connections {
        target: panel.engine
        function onNotice(message) { if (panel.visible) panel.feedback = message }
        function onOcrChanged() { if (panel.visible) panel.update() }
        function onOcrPreview(text, title) { panel.present(text, title) }
    }
    Dialogs.FileDialog {
        id: searchable
        title: qsTranslate("MoRead", "导出可搜索 PDF 副本")
        fileMode: Dialogs.FileDialog.SaveFile
        nameFilters: [qsTranslate("MoRead", "PDF 文档 (*.pdf)")]
        defaultSuffix: "pdf"
        onAccepted: {
            panel.feedback = ""
            if (panel.engine.saveSearchablePdf(selectedFile.toString())) panel.close()
        }
    }
    Dialogs.FileDialog {
        id: structured
        title: qsTranslate("MoRead", "导出结构化 OCR 文档")
        fileMode: Dialogs.FileDialog.SaveFile
        nameFilters: [qsTranslate("MoRead", "HTML 文档 (*.html)")]
        defaultSuffix: "html"
        onAccepted: {
            panel.feedback = ""
            if (panel.engine.exportStructuredOcr(selectedFile.toString())) panel.close()
            else panel.feedback = qsTranslate("MoRead", "结构化 OCR 导出失败，原件和书库未改变。")
        }
    }
    component Hint: Text {
        Layout.fillWidth: true
        color: Theme.inkSoft
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
        font { family: Theme.uiFont; pixelSize: 13 }
    }
    component Mini: PillButton { compact: true; primary: false; outline: true }

    contentItem: ColumnLayout {
        spacing: panel.height < 545 ? 6 : 11
        RowLayout {
            Icon { name: "scan_text"; color: Theme.accent; size: 23 }
            Hint { text: panel.label; color: Theme.ink; font.pixelSize: 18; font.weight: Font.DemiBold }
            Mini {
                visible: panel.preview && panel.engine.ocrHere
                text: qsTranslate("MoRead", "返回本页文字")
                onClicked: panel.show()
            }
            IconButton {
                enabled: !panel.editing; icon: "sliders_horizontal"; tooltip: qsTranslate("MoRead", "文字识别设置"); buttonSize: 32
                onClicked: { panel.close(); panel.settingsRequested() }
            }
            IconButton { icon: "x"; tooltip: qsTranslate("MoRead", "关闭"); buttonSize: 32; onClicked: panel.leave() }
        }
        Hint {
            visible: !panel.preview
            text: (panel.engine.fixedLayout ? qsTranslate("MoRead", "第 %1 页").arg((panel.engine.currentPage + 1)) : qsTranslate("MoRead", "本节内嵌图片"))
                   + qsTranslate("MoRead", "   ·   已识别 ") + panel.engine.ocrCount + (panel.engine.fixedLayout ? qsTranslate("MoRead", " 页") : qsTranslate("MoRead", " 节"))
                   + "   ·   " + (library.preferences.ocrHandwriting && panel.service.supports("handwriting")
                   ? qsTranslate("MoRead", "手写与复杂文字") : library.preferences.ocrEnglish ? qsTranslate("MoRead", "英文") : qsTranslate("MoRead", "中英混合"))
                   + (panel.analysis.rotation ? " · " + panel.analysis.rotation + "°" : "")
                   + (panel.analysis.corrected ? qsTranslate("MoRead", " · 已校正") : "")
            color: Theme.accent
        }
        RowLayout {
            visible: !panel.preview && !panel.editing
            Layout.fillWidth: true
            spacing: 8
            PillButton {
                objectName: "ocrCurrentPage"
                compact: true
                text: panel.engine.ocrHere ? qsTranslate("MoRead", "重新识别") : panel.engine.fixedLayout ? qsTranslate("MoRead", "识别本页") : qsTranslate("MoRead", "识别本节")
                enabled: panel.service.paused || !panel.here || panel.service.current !== (panel.engine.fixedLayout ? panel.engine.currentPage : panel.engine.currentChapter) + 1
                onClicked: {
                    panel.confirmClear = false
                    panel.feedback = panel.analysis.corrected ? qsTranslate("MoRead", "保留人工校正，新结果可在历史记录中对照。") : ""
                    panel.engine.recognizePage(true)
                }
            }
            Mini {
                text: qsTranslate("MoRead", "补识别缺页")
                objectName: "ocrMissing"
                enabled: !panel.queued
                onClicked: { panel.confirmClear = false; panel.feedback = ""; panel.engine.recognizeBook(false) }
            }
            Mini {
                text: qsTranslate("MoRead", "整本重扫")
                objectName: "ocrBook"
                enabled: !panel.queued
                onClicked: {
                    panel.confirmClear = false
                    panel.feedback = qsTranslate("MoRead", "强制逐页识别，保留人工校正。可在历史记录中查看新结果。")
                    if (!panel.engine.recognizeBook(true)) panel.feedback = panel.service.status
                }
            }
            Mini {
                visible: panel.service.queuedBooks > 0
                text: panel.service.paused ? qsTranslate("MoRead", "继续") : qsTranslate("MoRead", "暂停")
                onClicked: panel.service.setPaused(!panel.service.paused)
            }
            Mini { visible: panel.here; text: qsTranslate("MoRead", "停止任务"); onClicked: panel.service.cancel() }
            Mini {
                visible: panel.engine.ocrCount > 0 && !panel.here
                text: panel.confirmClear ? qsTranslate("MoRead", "确认清除") : qsTranslate("MoRead", "清除本书识别")
                onClicked: {
                    if (!panel.confirmClear) { panel.confirmClear = true; panel.feedback = qsTranslate("MoRead", "清除将删除本书的识别结果和校正历史。"); return }
                    if (!panel.service.clear(panel.engine.bookId)) panel.feedback = qsTranslate("MoRead", "未能清除本书识别记录")
                    else panel.feedback = ""
                    panel.confirmClear = false
                }
            }
            Mini { visible: panel.confirmClear; text: qsTranslate("MoRead", "取消"); onClicked: panel.confirmClear = false }
        }
        Hint {
            visible: !panel.preview && !panel.editing && panel.service.status.length > 0
            text: panel.service.status + (panel.service.backend ? " · " + panel.service.backend : "")
            maximumLineCount: 3
            elide: Text.ElideRight
        }
        ProgressBar {
            visible: panel.here && !panel.service.paused
            indeterminate: panel.service.count < 1
            value: panel.service.count ? panel.service.current / panel.service.count : 0
            Layout.fillWidth: true
        }
        RowLayout {
            visible: !panel.preview && panel.engine.ocrHere
            Layout.fillWidth: true
            ComboBox {
                id: regionList
                objectName: "ocrRegionList"
                Layout.fillWidth: true
                Layout.minimumWidth: 80
                visible: panel.blocks.length && !panel.editing
                Accessible.name: qsTranslate("MoRead", "按阅读顺序定位版面区域")
                model: panel.blocks.map((block, i) =>
                   (i + 1) + " · " + (panel.labels[block.type] || block.type)
                   + (block.start >= 0 && block.end > block.start ? "    " + result.text.slice(block.start, Math.min(block.end, block.start + 22)) : ""))
                currentIndex: -1
                displayText: currentIndex < 0 ? qsTranslate("MoRead", "版面区域 · ") + panel.blocks.length : currentText
                onActivated: i => {
                    const b = panel.blocks[i]
                    if (b.start >= 0 && b.end > b.start && b.end <= result.length) {
                        result.forceActiveFocus()
                        result.select(b.end, b.start)
                        panel.feedback = ""
                    } else panel.feedback = qsTranslate("MoRead", "此区域没有可定位的文字")
                }
            }
            Hint {
                visible: panel.editing || !panel.blocks.length
                text: panel.editing ? qsTranslate("MoRead", "请保留换行。保存后会更新文字层和索引。") : qsTranslate("MoRead", "本机识别文字")
            }
            Mini {
                visible: !panel.editing
                objectName: "editOcr"
                text: qsTranslate("MoRead", "人工校正")
                enabled: (!panel.here || panel.service.paused) && result.length > 0
                onClicked: {
                    panel.original = result.text
                    panel.editing = true
                    panel.feedback = ""
                    panel.discard = false
                    result.forceActiveFocus()
                }
            }
            Mini {
                visible: panel.editing
                text: qsTranslate("MoRead", "取消")
                onClicked: { panel.editing = false; panel.update(); panel.feedback = "" }
            }
            PillButton {
                visible: panel.editing
                objectName: "saveOcrCorrection"
                text: qsTranslate("MoRead", "保存校正")
                compact: true
                enabled: panel.modified
                onClicked: if (panel.engine.correctOcr(panel.analysis.page, panel.original, result.text)) {
                    panel.editing = false
                    panel.update()
                }
            }
        }
        RowLayout {
            visible: !panel.preview && !panel.editing && panel.engine.fixedLayout && regionList.currentIndex >= 0
                     && panel.blocks.length > 0 && (panel.service.supports("formula") || panel.service.supports("table"))
            Layout.fillWidth: true
            Hint { text: qsTranslate("MoRead", "提取所选区域") }
            Mini {
                objectName: "ocrRegionFormula"
                visible: panel.service.supports("formula")
                enabled: !panel.here || panel.service.paused
                text: qsTranslate("MoRead", "公式转 LaTeX")
                onClicked: panel.extractBlock("formula")
            }
            Mini {
                objectName: "ocrRegionTable"
                visible: panel.service.supports("table")
                enabled: !panel.here || panel.service.paused
                text: qsTranslate("MoRead", "提取表格")
                onClicked: panel.extractBlock("table")
            }
        }
        RowLayout {
            visible: !panel.preview && panel.engine.ocrHere
            Layout.fillWidth: true
            Mini {
                visible: panel.engine.fixedLayout
                text: qsTranslate("MoRead", "对照原图")
                primary: panel.pane === 1
                onClicked: panel.togglePane(1)
            }
            Mini {
                text: qsTranslate("MoRead", "低置信度") + " · " + (panel.analysis.uncertain || []).length
                enabled: (panel.analysis.uncertain || []).length > 0
                primary: panel.pane === 2
                onClicked: panel.togglePane(2)
            }
            Mini {
                text: qsTranslate("MoRead", "校正历史") + " · " + panel.history.length
                enabled: panel.history.length > 0
                primary: panel.pane === 3
                objectName: "ocrHistory"
                onClicked: panel.togglePane(3)
            }
            Hint {
                visible: panel.pane === 2
                text: qsTranslate("MoRead", "橙色标出了平均置信度低于 82% 的字词。")
            }
            Slider {
                id: proofZoom
                visible: panel.pane === 1
                Layout.fillWidth: true
                from: 1; to: 3; value: 1
                Accessible.name: qsTranslate("MoRead", "原图缩放")
            }
        }
        RowLayout {
            visible: panel.pane === 3
            Layout.fillWidth: true
            ComboBox {
                id: versions
                Layout.fillWidth: true
                Layout.minimumWidth: 105
                Accessible.name: qsTranslate("MoRead", "校正历史")
                model: panel.history.map(item => (item.kind === "model" ? qsTranslate("MoRead", "原始识别")
                       : item.kind === "candidate" ? qsTranslate("MoRead", "重扫候选") : qsTranslate("MoRead", "人工校正"))
                       + " · " + item.time + " · " + item.size)
                onActivated: i => panel.choose(i)
            }
            Mini {
                text: qsTranslate("MoRead", "合并到草稿")
                visible: !!panel.chosen.merged && !panel.editing
                enabled: !panel.here || panel.service.paused
                onClicked: {
                    panel.original = result.text
                    panel.editing = true
                    result.text = panel.chosen.merged
                    panel.feedback = qsTranslate("MoRead", "冲突行保留校正，未匹配的新行请手动核对。冲突行号 %1，未匹配 %2 行。")
                        .arg(panel.chosen.conflicts.slice(0,30).join(", ") || "—").arg(panel.chosen.unmatched)
                    result.forceActiveFocus()
                }
            }
            Mini {
                text: panel.confirmRestore ? qsTranslate("MoRead", "确认恢复") : qsTranslate("MoRead", "恢复此版")
                enabled: !panel.editing && !!panel.chosen.text && (!panel.here || panel.service.paused)
                onClicked: {
                    if (!panel.confirmRestore) { panel.confirmRestore = true; return }
                    if (panel.engine.restoreOcrVersion(panel.analysis.page,panel.selectedVersion,result.text)) panel.pane = 0
                    panel.confirmRestore = false
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Rectangle {
                visible: panel.pane !== 0
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                Layout.fillHeight: true
                color: "white"; border.color: Theme.line; radius: 10
                ScrollView {
                    anchors.fill: parent; anchors.margins: 8; clip: true
                    visible: panel.pane === 1
                    id: picture
                    Image {
                        width: Math.max(1,picture.availableWidth) * proofZoom.value
                        height: sourceSize.width ? width * sourceSize.height/sourceSize.width : 1
                        cache: false
                        source: panel.pane === 1 && panel.analysis.page >= 0 ? panel.engine.ocrProofImage(panel.analysis.page) : ""
                        Accessible.name: qsTranslate("MoRead", "原图")
                    }
                }
                ScrollView {
                    anchors.fill: parent; anchors.margins: 8; clip: true
                    visible: panel.pane === 2 || panel.pane === 3
                    TextArea {
                        readOnly: true; selectByMouse: true; wrapMode: Text.Wrap
                        color: Theme.ink; font { family: Theme.uiFont; pixelSize: 16 }
                        textFormat: panel.pane === 2 ? TextEdit.RichText : TextEdit.PlainText
                        text: panel.pane === 2 ? panel.confidenceHtml() : panel.pane === 3 ? (panel.chosen.text || "") : ""
                        background: null
                    }
                }
            }
            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredWidth: 1
                Layout.minimumHeight: 62
                color: "white"
                border.color: Theme.line
                radius: 10
                ScrollView {
                    anchors.fill: parent
                    anchors.margins: 9
                    clip: true
                    TextArea {
                        id: result
                        objectName: "ocrText"
                        textFormat: TextEdit.PlainText
                        selectByMouse: true
                        readOnly: !panel.editing
                        persistentSelection: true
                        Accessible.name: panel.editing ? qsTranslate("MoRead", "校正识别文字") : panel.label
                        onTextChanged: panel.discard = false
                        wrapMode: Text.Wrap
                        color: Theme.ink
                        placeholderText: panel.here ? qsTranslate("MoRead", "正在本机识别…") : qsTranslate("MoRead", "识别结果将显示在这里。\n\n补识别会跳过已有正文或识别文字的页面。扫描页含水印、隐藏文字或旧缓存时，可选整本重扫。重扫保留你的校正。")
                        font { family: Theme.uiFont; pixelSize: 16 }
                        background: null
                    }
                }
            }
        }
        RowLayout {
            visible: !panel.preview && !panel.editing && panel.engine.ocrSupported && panel.engine.ocrCount > 0
            Layout.fillWidth: true
            Mini {
                objectName: "ocrSearchableCopy"
                visible: panel.exportVisible
                text: qsTranslate("MoRead", "导出可搜索 PDF")
                enabled: !panel.here && panel.engine.pdfInfo.scanned === panel.engine.pdfInfo.pageCount
                onClicked: { searchable.selectedFile = panel.engine.pdfInfo.suggestedOcr; searchable.open() }
            }
            Hint { Layout.fillWidth: true; visible: panel.exportVisible; text: qsTranslate("MoRead", "只为已识别的扫描页添加文字层。保留原件，跳过已有正文的页面。") }
            Mini {
                objectName: "ocrStructuredCopy"
                text: panel.engine.exportingOcr ? qsTranslate("MoRead", "取消 HTML 导出") : qsTranslate("MoRead", "导出结构化 HTML")
                enabled: panel.engine.exportingOcr || !panel.here
                onClicked: {
                    if (panel.engine.exportingOcr) { panel.engine.cancelStructuredOcr(); return }
                    structured.selectedFile = panel.engine.title.replace(/[\\\\/:*?"<>|]/g,"_") + "-ocr.html"
                    structured.open()
                }
            }
        }
        Hint {
            visible: !panel.preview && !!panel.feedback
            text: panel.feedback
            color: Theme.accent
            maximumLineCount: 2
            elide: Text.ElideRight
        }
        Hint {
            visible: !panel.editing && (panel.preview || panel.height >= 550)
            text: panel.preview ? qsTranslate("MoRead", "可选中一段文字查词或翻译。图像框选结果不会写入书库。")
                : qsTranslate("MoRead", "识别结果默认保存在本机书库。字符和坐标可能有误，分享或标注前请核对。")
        }
        RowLayout {
            Layout.fillWidth: true
            visible: !panel.editing
            Mini { text: result.selectedText ? qsTranslate("MoRead", "复制选中") : qsTranslate("MoRead", "复制全部"); enabled: result.length > 0; onClicked: { if (!result.selectedText) result.selectAll(); result.copy(); panel.copied() } }
            Mini {
                text: qsTranslate("MoRead", "查词")
                enabled: !!result.selectedText.trim()
                onClicked: { let t = result.selectedText; panel.close(); panel.engine.lookupText(t) }
            }
            PillButton {
                text: qsTranslate("MoRead", "翻译")
                compact: true
                enabled: result.length > 0
                onClicked: { let t = result.selectedText || result.text; panel.close(); panel.engine.translateText(t, false) }
            }
        }
    }
}
