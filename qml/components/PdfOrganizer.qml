import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as Dialogs

Popup {
    id: root
    required property var engine
    readonly property var service: engine.pdfOrganizer
    readonly property var info: engine.pdfInfo
    readonly property var modes: ["pages", "merge", "split", "optimize", "redact", "archive", "validate"]
    readonly property string mode: modes[method.currentIndex]
    readonly property bool hasChoice: mode === "redact" || mode === "archive"
    readonly property bool preserving: hasChoice && keepObjects.checked && service.nativeAvailable
    readonly property bool raster: hasChoice && !preserving
    readonly property var profiles: mode === "validate" ? ["1b","1a","2b","2u","2a","3b","3u","3a","4","4e","4f","ua1","ua2"]
                                       : preserving ? ["2b","2u","2a","1b","1a","3b","3u","3a","4","4e","4f","ua1","ua2"] : ["1b"]
    readonly property string profile: profiles[standard.currentIndex] || profiles[0]
    readonly property bool selectable: mode === "pages" || mode === "split"
    readonly property bool permitted: !!info.available && !info.changed && !info.encrypted && !info.signed
        && !info.xfa && !info.unreadable && info.canCopy && info.canEdit && info.scanned === info.pageCount
    property var files: []
    property var masks: []
    property bool confirmed: false
    property string feedback: ""
    objectName: "pdfOrganizer"
    anchors.centerIn: Overlay.overlay
    width: Math.min(694, Overlay.overlay.width - 40)
    height: Math.min(638, Overlay.overlay.height - 32)
    modal: true
    focus: true
    padding: 21
    closePolicy: Popup.CloseOnEscape
    background: Rectangle { color: Theme.surface; border.color: Theme.line; radius: 18 }
    Overlay.modal: Rectangle { color: "#66212722" }

    function show(redact = false) {
        if (!service.busy) {
            service.reset()
            feedback = ""
            confirmed = false
            if (redact) {
                const item = engine.redactionSelection()
                if (!item.rect || masks.length >= 1000) return
                masks = masks.concat([item])
                method.currentIndex = 4
            }
        }
        open()
    }
    onModeChanged: {
        confirmed = false
        feedback = ""
        if (service) service.reset()
        if (keepObjects) keepObjects.checked = mode === "archive" && service.nativeAvailable
        if (imagePixels) imagePixels.checked = false
        if (embedBaseFonts) embedBaseFonts.checked = false
        if (standard) standard.currentIndex = 0
    }
    Connections {
        target: root.engine
        function onBookChanged() {
            root.masks = []
            root.files = []
            selection.text = ""
            root.confirmed = false
            method.currentIndex = 0
            root.close()
        }
        function onNotice(message) { if (root.visible) root.feedback = message }
    }
    function run(target) {
        feedback = ""
        confirmed = false
        const operation = preserving ? (mode === "redact" ? "nativeRedact" : "nativeArchive") : mode
        engine.processPdf(operation, target, {files: files, pages: selection.text, group: interval.value, profile: profile,
                          embedBaseFonts: mode === "archive" && preserving && embedBaseFonts.checked,
                          turn: rotate.currentIndex * 90, dpi: [144,180,240,300][resolution.currentIndex],
                          redactions: masks, imagePixels: mode === "redact" && preserving && imagePixels.checked})
    }
    function browse() {
        if (mode === "validate") { run(""); return }
        if (mode === "split") { splitFolder.open(); return }
        save.selectedFile = info.suggestedEdit.toString().replace(/\.pdf$/i, "-" + mode + ".pdf")
        save.open()
    }
    component LabelText: Text {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        color: Theme.inkSoft
        font { family: Theme.uiFont; pixelSize: 13 }
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
    }
    component Mini: PillButton { compact: true; primary: false; outline: true }
    component Heading: LabelText { font.weight: Font.DemiBold; color: Theme.ink; font.pixelSize: 15 }

    contentItem: ColumnLayout {
        spacing: 13
        RowLayout {
            Icon { name: "layers"; color: Theme.accent; size: 21 }
            Heading { text: qsTranslate("MoRead", "整理与导出 PDF"); font.pixelSize: 19 }
            IconButton { tooltip: qsTranslate("MoRead", "关闭"); icon: "x"; buttonSize: 32; onClicked: root.close() }
        }
        LabelText {
            text: root.engine.title + "   ·   " + (root.info.pageCount || 0) + qsTranslate("MoRead", " 页")
            elide: Text.ElideMiddle; maximumLineCount: 1
        }
        ComboBox {
            id: method
            Layout.fillWidth: true
            enabled: !root.service.busy
            objectName: "pdfOperation"
            Accessible.name: qsTranslate("MoRead", "PDF 操作")
            model: [qsTranslate("MoRead", "提取、重排与旋转"), qsTranslate("MoRead", "合并多个 PDF"), qsTranslate("MoRead", "按页拆分"), qsTranslate("MoRead", "无损压缩与清理"), qsTranslate("MoRead", "永久涂黑副本"), qsTranslate("MoRead", "转换为 PDF/A 或 PDF/UA"), qsTranslate("MoRead", "验证 PDF/A 或 PDF/UA")]
        }
        Flickable {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: width
            contentHeight: body.implicitHeight + 6
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            ColumnLayout {
                id: body
                width: parent.width - 15
                spacing: 12
                enabled: !root.service.busy
                LabelText {
                    color: Theme.danger
                    visible: root.mode !== "validate" && !root.permitted
                    text: qsTranslate("MoRead", "请等待页面读取完成并先保存表单。已签署、受保护或动态 XFA 文件无法使用此操作。")
                }
                CheckBox {
                    id: keepObjects
                    objectName: "pdfKeepObjects"
                    visible: root.hasChoice && root.service.nativeAvailable
                    text: qsTranslate("MoRead", "保留原生文字和矢量对象")
                    font { family: Theme.uiFont; pixelSize: 14 }
                    onToggled: { root.confirmed = false; embedBaseFonts.checked = false; standard.currentIndex = 0; root.service.reset() }
                }
                CheckBox {
                    id: embedBaseFonts
                    objectName: "pdfEmbedBaseFonts"
                    visible: root.mode === "archive" && root.preserving
                    text: qsTranslate("MoRead", "为缺失的标准西文字体嵌入兼容字形")
                    font { family: Theme.uiFont; pixelSize: 14 }
                    onToggled: root.service.reset()
                }
                LabelText {
                    visible: embedBaseFonts.visible && embedBaseFonts.checked
                    text: qsTranslate("MoRead", "仅对未嵌入且未自定义字宽的 Helvetica、Times 和 Courier 使用内置 Nimbus 字体。字形外观可能变化，请核对副本。")
                }
                CheckBox {
                    id: imagePixels
                    objectName: "pdfRedactPixels"
                    visible: root.mode === "redact" && root.preserving
                    text: qsTranslate("MoRead", "同时清除选区内的原图像素")
                    font { family: Theme.uiFont; pixelSize: 14 }
                    onToggled: { root.confirmed = false; root.service.reset() }
                }
                RowLayout {
                    visible: root.mode === "archive" || root.mode === "validate"
                    Heading { text: qsTranslate("MoRead", "验证标准"); Layout.fillWidth: false }
                    ComboBox {
                        id: standard
                        objectName: "pdfStandard"
                        Layout.preferredWidth: 166
                        model: root.profiles.map(p => p.startsWith("ua") ? "PDF/UA-"+p.slice(2) : "PDF/A-"+p)
                        Accessible.name: qsTranslate("MoRead", "验证标准")
                        onActivated: root.service.reset()
                    }
                    LabelText { text: "veraPDF"; horizontalAlignment: Text.AlignRight }
                }
                LabelText {
                    text: [
                        qsTranslate("MoRead", "按输入的顺序生成副本。可倒序、重复或省略页面。旋转会应用到所有选中的页面。"),
                        qsTranslate("MoRead", "当前 PDF 排在最前面。按下列顺序追加文件，每份文件都将检查编辑权限。"),
                        qsTranslate("MoRead", "将所选页面按每份页数拆分。在所选目录中新建文件夹，保留原件。"),
                        qsTranslate("MoRead", "清除未引用对象并压缩内容、字体和图像流。保留页面对象和表单。已压缩的文档可能不会变小。"),
                        root.preserving ? (imagePixels.checked
                            ? qsTranslate("MoRead", "删除相交文字、矢量图形和选区像素，向外留少量余量。支持同页多幅独立图像，拒绝共享、蒙版和斜切图像。移除元数据、目录和历史，请检查其他位置的副本。")
                            : qsTranslate("MoRead", "仅适用于简单静态页面。删除相交文字和矢量图形，重建页面并清除文档元数据、目录和历史。遇到图片交叠、图层、批注或复杂对象会停止。请核对选区外的重复内容。"))
                            : qsTranslate("MoRead", "每一页都会转为图像。黑色区域直接写入像素，副本不含原文、可选文字、附件、表单或历史修订。请检查所有敏感内容是否均已覆盖。"),
                        root.preserving ? (root.profile.startsWith("ua")
                            ? qsTranslate("MoRead", "仅处理已带标签、语言和标题的 PDF。保留原有结构，设置标题显示和 PDF/UA 标识。通过机器检查后仍需人工复核阅读顺序和替代文字。")
                            : qsTranslate("MoRead", "保留页面对象、原有结构和可解析的 XMP 属性，更新归档标识。缺少输出意图时指定 sRGB。A级需要原有标签。仅在本机验证通过后保存。"))
                            : qsTranslate("MoRead", "页面将转为图像，不保留可选文字、表单和链接。仅在本机 veraPDF 验证通过后保存，文件可能变大。"),
                        qsTranslate("MoRead", "按所选标准检查磁盘原件，不修改文件。PDF/UA 的自动检查无法代替阅读顺序、图片替代文字等人工审核。")
                    ][method.currentIndex] || ""
                }
                RowLayout {
                    visible: root.selectable
                    Heading { text: qsTranslate("MoRead", "页码顺序"); Layout.fillWidth: false }
                    TextField {
                        id: selection
                        objectName: "pageOrder"
                        placeholderText: qsTranslate("MoRead", "留空为全部，例如 3,1-2,6-4")
                        Accessible.name: qsTranslate("MoRead", "页码顺序")
                        Layout.fillWidth: true
                        selectByMouse: true
                        maximumLength: 200000
                    }
                    Mini { text: qsTranslate("MoRead", "当前页"); onClicked: selection.text = String(root.engine.currentPage + 1) }
                }
                RowLayout {
                    visible: root.mode === "split"
                    Heading { text: qsTranslate("MoRead", "每份页数") }
                    SpinBox { id: interval; from: 1; to: Math.max(1, root.info.pageCount || 1); editable: true; Accessible.name: qsTranslate("MoRead", "每份页数") }
                }
                RowLayout {
                    visible: root.mode === "pages"
                    Heading { text: qsTranslate("MoRead", "顺时针旋转") }
                    ComboBox { id: rotate; model: ["0°", "90°", "180°", "270°"]; Accessible.name: qsTranslate("MoRead", "顺时针旋转") }
                }
                RowLayout {
                    visible: root.mode === "merge"
                    Heading { text: qsTranslate("MoRead", "追加文件 · ") + root.files.length }
                    Mini { text: qsTranslate("MoRead", "添加 PDF…"); onClicked: choose.open() }
                    Mini { text: qsTranslate("MoRead", "清空"); enabled: root.files.length > 0; onClicked: root.files = [] }
                }
                Repeater {
                    model: root.mode === "merge" ? root.files : []
                    delegate: RowLayout {
                        id: fileRow
                        required property string modelData
                        required property int index
                        Layout.fillWidth: true
                        LabelText {
                            text: (fileRow.index+2) + "   " + fileRow.modelData.split("/").pop()
                            elide: Text.ElideMiddle; maximumLineCount: 1
                        }
                        Mini {
                            text: qsTranslate("MoRead", "上移"); enabled: fileRow.index > 0
                            onClicked: {
                                let copy = root.files.slice()
                                const item = copy.splice(fileRow.index, 1)[0]
                                copy.splice(fileRow.index - 1, 0, item)
                                root.files = copy
                            }
                        }
                        Mini { text: qsTranslate("MoRead", "移除"); onClicked: root.files = root.files.filter((_, i) => i !== fileRow.index) }
                    }
                }
                LabelText {
                    visible: root.selectable || root.mode === "merge"
                    text: qsTranslate("MoRead", "仅复制页面内容和资源。文档目录、链接、交互字段和批注可能丢失。")
                    color: Theme.danger
                }
                RowLayout {
                    visible: root.raster
                    Heading { text: qsTranslate("MoRead", "页面分辨率") }
                    ComboBox { id: resolution; Accessible.name: qsTranslate("MoRead", "页面分辨率"); currentIndex: 1; model: ["144 dpi", "180 dpi", "240 dpi", "300 dpi"] }
                }
                RowLayout {
                    visible: root.mode === "redact"
                    LabelText { text: qsTranslate("MoRead", "按 A 框选区域，点「永久涂黑」加入列表。关闭此窗口可继续框选。") }
                    Mini { text: qsTranslate("MoRead", "继续框选"); onClicked: root.close() }
                    Mini { text: qsTranslate("MoRead", "清空"); enabled: root.masks.length > 0; onClicked: { root.confirmed = false; root.masks = [] } }
                }
                Repeater {
                    model: root.mode === "redact" ? root.masks : []
                    delegate: RowLayout {
                        id: area
                        required property var modelData
                        required property int index
                        Layout.fillWidth: true
                        readonly property rect box: modelData.rect
                        Rectangle {
                            color: "white"; border.color: Theme.line
                            Layout.preferredWidth: 58; Layout.preferredHeight: 68
                            Image {
                                id: preview
                                anchors.fill: parent
                                source: area.modelData.thumbnail
                                fillMode: Image.PreserveAspectFit
                                Rectangle {
                                    color: "black"
                                    x: (preview.width - preview.paintedWidth)/2 + preview.paintedWidth*area.box.x
                                    y: (preview.height - preview.paintedHeight)/2 + preview.paintedHeight*area.box.y
                                    width: area.box.width*preview.paintedWidth
                                    height: area.box.height*preview.paintedHeight
                                }
                            }
                        }
                        LabelText {
                            text: qsTranslate("MoRead", "第 %1 页").arg((area.modelData.page+1)) + "   ·   "
                                  + Math.round(area.box.width*100) + "% × " + Math.round(area.box.height*100) + "%"
                        }
                        Mini { text: qsTranslate("MoRead", "移除"); onClicked: { root.confirmed = false; root.masks = root.masks.filter((_, i) => i !== area.index) } }
                    }
                }
                LabelText { visible: root.mode !== "validate"; text: qsTranslate("MoRead", "从磁盘原件生成新文件，未写回的本地标注不包含在内。") }
                LabelText {
                    color: Theme.danger
                    visible: (root.mode === "archive" || root.mode === "validate") && !root.service.validationAvailable
                    text: qsTranslate("MoRead", "缺少本地 veraPDF 验证组件")
                }
            }
        }
        ProgressBar { Layout.fillWidth: true; visible: root.service.busy; indeterminate: root.service.progress === 0; value: root.service.progress / 100 }
        LabelText {
            visible: !!text
            color: root.service.progress === 100 ? Theme.accent : Theme.danger
            maximumLineCount: 3; elide: Text.ElideMiddle
            text: root.feedback || root.service.message
            onTextChanged: if (visible && !!text && library.preferences.readerAnnouncements) Accessible.announce(text)
        }
        RowLayout {
            Item { Layout.fillWidth: true }
            Mini {
                visible: root.service.busy
                text: qsTranslate("MoRead", "取消任务")
                onClicked: root.service.cancel()
            }
            Mini { text: root.service.busy ? qsTranslate("MoRead", "在后台继续") : qsTranslate("MoRead", "关闭"); onClicked: root.close() }
            PillButton {
                objectName: "pdfProcess"
                visible: !root.service.busy
                compact: true
                text: root.mode === "validate" ? qsTranslate("MoRead", "验证原件") : root.mode === "split" ? qsTranslate("MoRead", "选择目录…")
                      : root.mode === "redact" ? (root.confirmed ? qsTranslate("MoRead", "确认并另存…") : qsTranslate("MoRead", "已核对涂黑区域")) : qsTranslate("MoRead", "另存副本…")
                accentColor: root.mode === "redact" ? Theme.danger : Theme.accent
                enabled: (root.mode === "validate" || root.permitted) && (root.mode !== "redact" || root.masks.length > 0)
                      && (root.mode !== "merge" || root.files.length > 0)
                      && (root.service.validationAvailable || (root.mode !== "archive" && root.mode !== "validate"))
                onClicked: { if (root.mode === "redact" && !root.confirmed) root.confirmed = true; else root.browse() }
            }
        }
    }
    Dialogs.FileDialog {
        id: choose
        fileMode: Dialogs.FileDialog.OpenFiles
        nameFilters: [qsTranslate("MoRead", "PDF 文档 (*.pdf)")]
        onAccepted: {
            let list = root.files.slice()
            for (let url of selectedFiles) if (list.length < 100) list.push(url.toString())
            root.files = list
        }
    }
    Dialogs.FileDialog {
        id: save
        fileMode: Dialogs.FileDialog.SaveFile
        defaultSuffix: "pdf"
        nameFilters: [qsTranslate("MoRead", "PDF 文档 (*.pdf)")]
        onAccepted: root.run(selectedFile.toString())
    }
    Dialogs.FolderDialog {
        id: splitFolder
        title: qsTranslate("MoRead", "选择拆分结果的保存目录")
        onAccepted: root.run(selectedFolder.toString())
    }
}
