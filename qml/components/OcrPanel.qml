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
    property string feedback: ""
    property bool confirmClear: false
    readonly property bool exportVisible: !panel.preview && engine.isPdf && engine.ocrSupported && engine.ocrCount > 0
                                         && !!engine.pdfInfo.canEdit && !engine.pdfInfo.signed
    property string label: ""
    objectName: "ocrPanel"
    width: Math.min(540, Overlay.overlay.width - 30)
    height: Math.min(605, Overlay.overlay.height - 38)
    modal: true
    focus: true
    padding: 20
    anchors.centerIn: Overlay.overlay
    background: Rectangle { color: Theme.surface; radius: 16; border.color: Theme.line }
    Overlay.modal: Rectangle { color: "#61202A25" }
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    function show() {
        preview = false
        confirmClear = false
        feedback = ""
        label = "文字识别"
        update()
        open()
    }
    function update() {
        if (preview) return
        const body = engine.recognizedText()
        if (result.text === body) return
        result.text = body
        result.cursorPosition = 0
    }
    function present(text, title) {
        if (!text.length) return
        preview = true
        label = title
        result.text = text
        result.cursorPosition = 0
        open()
    }
    Connections {
        target: panel.engine
        function onNotice(message) { if (panel.visible) panel.feedback = message }
        function onOcrChanged() { if (panel.visible) panel.update() }
        function onOcrPreview(text, title) { panel.present(text, title) }
    }
    Dialogs.FileDialog {
        id: searchable
        title: "导出可搜索 PDF 副本"
        fileMode: Dialogs.FileDialog.SaveFile
        nameFilters: ["PDF 文档 (*.pdf)"]
        defaultSuffix: "pdf"
        onAccepted: {
            panel.feedback = ""
            if (panel.engine.saveSearchablePdf(selectedFile.toString())) panel.close()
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
        spacing: 12
        RowLayout {
            Icon { name: "scan_text"; color: Theme.accent; size: 23 }
            Hint { text: panel.label; color: Theme.ink; font.pixelSize: 18; font.weight: Font.DemiBold }
            IconButton {
                icon: "sliders_horizontal"; tooltip: "文字识别设置"; buttonSize: 32
                onClicked: { panel.close(); panel.settingsRequested() }
            }
            IconButton { icon: "x"; tooltip: "关闭"; buttonSize: 32; onClicked: panel.close() }
        }
        Hint {
            visible: !panel.preview
            text: (panel.engine.fixedLayout ? "第 " + (panel.engine.currentPage + 1) + " 页" : "本节内嵌图片")
                   + "   ·   已识别 " + panel.engine.ocrCount + (panel.engine.fixedLayout ? " 页" : " 节")
                   + "   ·   " + (library.preferences.ocrEnglish ? "英文" : "中英混合")
            color: Theme.accent
        }
        RowLayout {
            visible: !panel.preview
            Layout.fillWidth: true
            spacing: 8
            PillButton {
                objectName: "ocrCurrentPage"
                compact: true
                text: panel.engine.ocrHere ? "重新识别" : panel.engine.fixedLayout ? "识别本页" : "识别本节"
                enabled: !panel.here || panel.service.current !== (panel.engine.fixedLayout ? panel.engine.currentPage : panel.engine.currentChapter) + 1
                onClicked: { panel.confirmClear = false; panel.feedback = ""; panel.engine.recognizePage(true) }
            }
            Mini {
                text: "识别整本"
                objectName: "ocrBook"
                enabled: !panel.here
                onClicked: { panel.confirmClear = false; panel.feedback = ""; panel.engine.recognizeBook() }
            }
            Mini { visible: panel.here; text: "停止任务"; onClicked: panel.service.cancel() }
            Mini {
                visible: panel.engine.ocrCount > 0 && !panel.here
                text: panel.confirmClear ? "确认清除" : "清除本书识别"
                onClicked: {
                    if (!panel.confirmClear) { panel.confirmClear = true; return }
                    if (!panel.service.clear(panel.engine.bookId)) panel.feedback = "未能清除本书识别记录"
                    else panel.feedback = ""
                    panel.confirmClear = false
                }
            }
            Mini { visible: panel.confirmClear; text: "取消"; onClicked: panel.confirmClear = false }
        }
        Hint {
            visible: !panel.preview && panel.service.status.length > 0
            text: panel.service.status
            maximumLineCount: 3
            elide: Text.ElideRight
        }
        ProgressBar {
            visible: panel.here
            indeterminate: panel.service.count < 1
            value: panel.service.count ? panel.service.current / panel.service.count : 0
            Layout.fillWidth: true
        }
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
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
                    readOnly: true
                    wrapMode: Text.Wrap
                    color: Theme.ink
                    placeholderText: panel.here ? "正在本机识别…" : "识别结果将显示在这里。\n\n整本识别会跳过已有正文和已有缓存的页面。只有页码的扫描页也会尝试识别。手动识别本页会更新本地结果。"
                    font { family: Theme.uiFont; pixelSize: 16 }
                    background: null
                }
            }
        }
        RowLayout {
            visible: panel.exportVisible
            Layout.fillWidth: true
            Mini {
                objectName: "ocrSearchableCopy"
                text: "导出可搜索 PDF"
                enabled: !panel.here && panel.engine.pdfInfo.scanned === panel.engine.pdfInfo.pageCount
                onClicked: { searchable.selectedFile = panel.engine.pdfInfo.suggestedOcr; searchable.open() }
            }
            Hint { text: "只为已识别的扫描页添加文字层。保留原件，跳过已有正文的页面。" }
        }
        Hint {
            visible: !panel.preview && !!panel.feedback
            text: panel.feedback
            color: Theme.accent
            maximumLineCount: 2
            elide: Text.ElideRight
        }
        Hint {
            text: panel.preview ? "可选中一段文字查词或翻译。图像框选结果不会写入书库。"
                : "识别结果默认保存在本机书库。字符和坐标可能有误，分享或标注前请核对。"
        }
        RowLayout {
            Layout.fillWidth: true
            Mini { text: result.selectedText ? "复制选中" : "复制全部"; enabled: result.length > 0; onClicked: { if (!result.selectedText) result.selectAll(); result.copy(); panel.copied() } }
            Mini {
                text: "查词"
                enabled: !!result.selectedText.trim()
                onClicked: { let t = result.selectedText; panel.close(); panel.engine.lookupText(t) }
            }
            PillButton {
                text: "翻译"
                compact: true
                enabled: result.length > 0
                onClicked: { let t = result.selectedText || result.text; panel.close(); panel.engine.translateText(t, false) }
            }
        }
    }
}
