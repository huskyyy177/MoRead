import QtQuick
import QtQuick.Window
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: bar
    required property var pane
    readonly property var engine: pane.reader
    readonly property var tc: engine.themeColors
    readonly property bool standard: width >= 790
    readonly property bool wide: width >= (Theme.english ? 1300 : 1120)
    readonly property bool small: width < 565
    readonly property bool editablePdf: engine.isPdf && !engine.recipientPdf
    readonly property bool toolsOpen: palette.visible
    readonly property string selectionHelp: engine.hasSelection ? "" : qsTranslate("MoRead", "请先选中文字或框选区域")
    signal pdfRequested(int section)
    signal pdfCopyRequested()
    signal organizeRequested()
    signal ocrRequested()
    signal textRequested()
    signal extensionsRequested()

    color: tc.paper
    height: engine.focusMode ? 0 : (pane.height < 600 ? 46 : 56)
    visible: !engine.focusMode
    Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: bar.tc.paperEdge }

    function toggleSpeech() {
        if (engine.speaking) engine.stopSpeaking()
        else if (engine.hasSelection) engine.speakSelection()
        else engine.speakCurrentPage()
    }
    function showTools() { palette.showAt(moreButton) }
    component Action: ReaderAction {
        tones: bar.tc
        controlSize: bar.small ? 30 : 34
        showLabel: bar.wide
    }
    component Pointer: Action {
        required property string tool
        objectName: "tool_" + tool
        selected: tool === "pen" ? bar.engine.penMode : bar.pane.pointerTool === tool && !bar.engine.penMode
        showLabel: bar.width >= (Theme.english ? 1000 : 876)
        onClicked: {
            if (tool === "pen") {
                bar.engine.setPenMode(!bar.engine.penMode)
                bar.pane.forceActiveFocus()
            } else bar.pane.chooseTool(tool)
        }
    }
    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: bar.small ? 7 : 16
        anchors.rightMargin: anchors.leftMargin
        spacing: bar.small ? 1 : 5

        Row {
            spacing: bar.wide ? 5 : 2
            Action {
                objectName: "thumbnailToggle"
                visible: bar.engine.fixedLayout && !bar.small
                showLabel: false
                symbol: "layers"; text: qsTranslate("MoRead", "缩略图")
                selected: bar.pane.thumbOpen
                onClicked: bar.pane.thumbOpen = !bar.pane.thumbOpen
            }
            Action {
                objectName: "tocToggle"
                symbol: "list_tree"; text: qsTranslate("MoRead", "目录")
                selected: bar.pane.activePanel === "toc"
                onClicked: bar.pane.togglePanel("toc")
            }
            Action {
                objectName: "searchToggle"
                visible: !bar.engine.recipientPdf
                symbol: "search"; text: qsTranslate("MoRead", "搜索")
                hint: bar.pane.keyHint(qsTranslate("MoRead", "全文搜索"), "search")
                selected: bar.pane.activePanel === "search"
                onClicked: bar.pane.togglePanel("search")
            }
            Action {
                objectName: "markPage"
                visible: bar.standard
                symbol: bar.engine.bookmarked ? "bookmark_check" : "bookmark_plus"
                text: qsTranslate("MoRead", "书签")
                hint: bar.pane.keyHint(bar.engine.bookmarked ? qsTranslate("MoRead", "移除当前页书签") : qsTranslate("MoRead", "为当前页添加书签"), "bookmark")
                selected: bar.engine.bookmarked
                showLabel: false
                onClicked: bar.engine.toggleBookmark()
            }
        }

        Item { Layout.fillWidth: true }
        Rectangle {
            Layout.preferredWidth: tools.implicitWidth + 6
            Layout.preferredHeight: tools.implicitHeight + 6
            color: bar.pane.softHover
            radius: 11
            Row {
                id: tools
                anchors.centerIn: parent
                spacing: 2
                Pointer {
                    visible: bar.pane.canSelectText
                    tool: "select"; symbol: "select_text"; text: qsTranslate("MoRead", "选字")
                    hint: bar.pane.keyHint(qsTranslate("MoRead", "选择文字"), "selectTool") + qsTranslate("MoRead", " · 放大后左键拖选，中键临时平移")
                }
                Pointer {
                    tool: "hand"; symbol: "drag_hand"; text: qsTranslate("MoRead", "拖动")
                    hint: bar.pane.keyHint(qsTranslate("MoRead", "拖动页面"), "handTool") + qsTranslate("MoRead", " · 按住 Ctrl 临时选字")
                }
                Pointer {
                    visible: bar.engine.fixedLayout && !bar.engine.recipientPdf
                    tool: "area"; symbol: "selection_box"; text: qsTranslate("MoRead", "框选")
                    hint: bar.pane.keyHint(qsTranslate("MoRead", "框选页面区域"), "areaTool") + qsTranslate("MoRead", " · 也可按住 Shift 拖动")
                }
                Pointer {
                    visible: !bar.engine.recipientPdf
                    tool: "pen"; symbol: "feather"; text: qsTranslate("MoRead", "画笔")
                    hint: bar.engine.penMode ? qsTranslate("MoRead", "退出画笔 (Esc)") : bar.pane.keyHint(text, "pen")
                }
            }
        }
        Item { Layout.fillWidth: true }

        Row {
            spacing: bar.wide ? 5 : 2
            Action {
                visible: bar.engine.speaking
                symbol: "book_audio"; text: qsTranslate("MoRead", "停止朗读")
                selected: true; showLabel: false
                onClicked: bar.engine.stopSpeaking()
            }
            Action {
                objectName: "annotationsToggle"
                symbol: "highlighter"; text: qsTranslate("MoRead", "标注")
                hint: qsTranslate("MoRead", "标注与笔记 (") + bar.engine.annotationCount + ")"
                selected: bar.pane.activePanel === "annotations"
                onClicked: bar.pane.togglePanel("annotations")
            }
            Action {
                objectName: "marginToggle"
                visible: !bar.small
                showLabel: false
                symbol: "panel_right"; text: qsTranslate("MoRead", "边注")
                hint: (library.lite ? qsTranslate("MoRead", "边注栏：查词、打字与手绘") : qsTranslate("MoRead", "边注栏：划词翻译、打字与手绘"))
                selected: bar.pane.marginOpen
                onClicked: bar.pane.marginOpen = !bar.pane.marginOpen
            }
            Action {
                objectName: "displaySettings"
                showLabel: false
                symbol: "settings_2"; text: qsTranslate("MoRead", "显示")
                hint: qsTranslate("MoRead", "排版与主题")
                selected: bar.pane.activePanel === "settings"
                onClicked: bar.pane.togglePanel("settings")
            }
        }
        Item {
            visible: bar.standard
            Layout.preferredWidth: 15
            Rectangle { anchors.centerIn: parent; width: 1; height: 19; color: bar.tc.paperEdge }
        }
        Action {
            objectName: "ocrButton"
            visible: bar.width >= 1080 && bar.engine.ocrSupported
            symbol: "scan_text"; text: "OCR"; showLabel: true
            selected: library.ocr.busy && library.ocr.book === bar.engine.bookId
            hint: selected ? library.ocr.status : qsTranslate("MoRead", "文字识别 · 本页与整本")
            onClicked: bar.ocrRequested()
        }
        Action {
            objectName: "pdfToolsButton"
            visible: bar.standard && bar.editablePdf
            symbol: "pdf_edit"; text: "PDF"; showLabel: true
            hint: qsTranslate("MoRead", "PDF 工具 · 内嵌批注、表单、图层与写回 (Ctrl+S)")
            selected: !!bar.engine.pdfInfo.changed
            onClicked: bar.pdfRequested(0)
        }
        Action {
            id: moreButton
            objectName: "readingMore"
            symbol: "layout_grid"; text: qsTranslate("MoRead", "工具")
            hint: qsTranslate("MoRead", "更多阅读工具") + "  Ctrl+K"
            showLabel: bar.standard; prominent: true
            onClicked: bar.showTools()
        }
    }

    ToolPalette {
        id: palette
        objectName: "readerTools"
        tones: bar.tc
        groups: [
            { name: qsTranslate("MoRead", "文档处理"), symbol: "file_text", items: [
                { key:"inspect", label:qsTranslate("MoRead", "文档检查"), symbol:"scan_text", shortcut:"Ctrl+Shift+I",
                  detail:qsTranslate("MoRead", "属性、隐藏内容、版本比较与本地研读"), run:()=>bar.pane.inspectionRequested() },
                { key:"ocr", label:qsTranslate("MoRead", "文字识别 · OCR"), symbol:"scan_text", visible:bar.engine.ocrSupported,
                  detail:qsTranslate("MoRead", "识别本页、整本或导出文字层"), run:()=>bar.ocrRequested() },
                { key:"pdf", label:qsTranslate("MoRead", "PDF 工具与写回"), symbol:"pdf_edit", visible:bar.editablePdf,
                  detail:qsTranslate("MoRead", "批注、表单、图层、页面对象与签名"), run:()=>bar.pdfRequested(0) },
                { key:"organize", label:qsTranslate("MoRead", "整理与导出"), symbol:"layers", visible:bar.editablePdf,
                  detail:qsTranslate("MoRead", "合并、拆分、重排与导出页面"), run:()=>bar.organizeRequested() },
                { key:"save", shortcut:"Ctrl+Shift+S", label:qsTranslate("MoRead", "另存 PDF 副本"), symbol:"book_copy", visible:bar.editablePdf,
                  detail:qsTranslate("MoRead", "包含本地标注和表单修改，保留原件"), run:()=>bar.pdfCopyRequested() },
                { key:"css", label:qsTranslate("MoRead", "EPUB 原书排版 · CSS"), symbol:"book_open", visible:bar.engine.publication.supported, run:()=>bar.pane.openCss() },
                { key:"external", label:qsTranslate("MoRead", "在独立窗口打开原书排版"), symbol:"external_link", visible:bar.engine.publication.supported, run:()=>bar.pane.openCss(true) },
                { key:"extensions", label:qsTranslate("MoRead", "阅读扩展"), symbol:"sparkles", shortcut:"Ctrl+Shift+P", run:()=>bar.extensionsRequested() }
            ]},
            { name: qsTranslate("MoRead", "标注与笔记"), symbol: "highlighter", items: [
                { key:"notes", label:qsTranslate("MoRead", "标注与笔记"), symbol:"highlighter", run:()=>bar.pane.togglePanel("annotations") },
                { key:"color", label:qsTranslate("MoRead", "标注颜色"), symbol:"sliders_horizontal", visible:!bar.engine.recipientPdf,
                  detail:qsTranslate("MoRead", "自定义颜色")+" · HEX / RGB", run:()=>bar.pane.chooseMarkColor(moreButton) },
                { key:"underline", label:qsTranslate("MoRead", "下划线"), symbol:"underline", shortcut:"Ctrl+U", detail:bar.selectionHelp,
                  visible:!bar.engine.recipientPdf, enabled:bar.engine.hasSelection, run:()=>bar.pane.applySelection("underline") },
                { key:"highlight", label:qsTranslate("MoRead", "高亮"), symbol:"highlighter", shortcut:"Ctrl+H", detail:bar.selectionHelp,
                  visible:!bar.engine.recipientPdf, enabled:bar.engine.hasSelection, run:()=>bar.pane.applySelection("highlight") },
                { key:"addNote", label:qsTranslate("MoRead", "添加笔记"), symbol:"text_quote", detail:bar.selectionHelp,
                  visible:!bar.engine.recipientPdf, enabled:bar.engine.hasSelection, run:()=>bar.pane.addSelectionNote() },
                { key:"margin", label:bar.pane.marginOpen ? qsTranslate("MoRead", "关闭边注栏") : qsTranslate("MoRead", "打开边注栏"), symbol:"panel_right", run:()=>bar.pane.marginOpen = !bar.pane.marginOpen },
                { key:"pen", label:bar.engine.penMode ? qsTranslate("MoRead", "退出画笔") : qsTranslate("MoRead", "画笔"), symbol:"feather", visible:!bar.engine.recipientPdf, shortcut:bar.pane.keySeq("pen","P"), run:()=>bar.engine.setPenMode(!bar.engine.penMode) }
            ]},
            { name: qsTranslate("MoRead", "阅读辅助"), symbol: "book_open", items: [
                { key:"lookup", label:(library.lite ? qsTranslate("MoRead", "离线查词") : qsTranslate("MoRead", "划词查词 / 翻译")), symbol:"languages", shortcut:bar.pane.keySeq("lookup","D"), run:()=>bar.pane.openLookup() },
                { key:"text", label:qsTranslate("MoRead", "文本阅读与键盘选字"), symbol:"type", shortcut:"F6", visible:!bar.engine.recipientPdf, run:()=>bar.textRequested() },
                { key:"read", label:bar.engine.speaking ? qsTranslate("MoRead", "停止朗读") : qsTranslate("MoRead", "朗读选区或当前页"), symbol:"book_audio", visible:!bar.engine.recipientPdf, run:()=>bar.toggleSpeech() }
            ]},
            { name: qsTranslate("MoRead", "页面导航"), symbol: "compass", items: [
                { key:"toc", label:qsTranslate("MoRead", "目录"), symbol:"list_tree", run:()=>bar.pane.togglePanel("toc") },
                { key:"thumbnails", label:qsTranslate("MoRead", "页面缩略图"), symbol:"layers", visible:bar.engine.fixedLayout, run:()=>bar.pane.thumbOpen = !bar.pane.thumbOpen },
                { key:"search", label:qsTranslate("MoRead", "全文搜索"), symbol:"search", visible:!bar.engine.recipientPdf, shortcut:bar.pane.keySeq("search","Ctrl+F"), run:()=>bar.pane.openSearchPanel() },
                { key:"bookmarks", label:qsTranslate("MoRead", "书签列表"), symbol:"bookmark", run:()=>bar.pane.togglePanel("bookmarks") },
                { key:"bookmark", label:bar.engine.bookmarked ? qsTranslate("MoRead", "移除本页书签") : qsTranslate("MoRead", "添加书签"), symbol:"bookmark_plus", shortcut:bar.pane.keySeq("bookmark","Ctrl+B"), run:()=>bar.engine.toggleBookmark() },
                { key:"back", label:qsTranslate("MoRead", "后退"), symbol:"arrow_left", enabled:bar.engine.canGoBack, shortcut:bar.pane.keySeq("back","Alt+Left"), run:()=>bar.engine.goBack() },
                { key:"forward", label:qsTranslate("MoRead", "前进"), symbol:"arrow_right", enabled:bar.engine.canGoForward, shortcut:bar.pane.keySeq("forward","Alt+Right"), run:()=>bar.engine.goForward() }
            ]},
            { name: qsTranslate("MoRead", "显示与设置"), symbol: "settings_2", items: [
                { key:"settings", label:qsTranslate("MoRead", "排版与主题"), symbol:"sliders_horizontal", run:()=>bar.pane.togglePanel("settings") },
                { key:"focus", label:qsTranslate("MoRead", "专注模式"), symbol:"fullscreen", run:()=>bar.engine.setFocusMode(true) },
                { key:"fullscreen", label:qsTranslate("MoRead", "切换全屏"), symbol:"maximize_2", shortcut:"F11", run:()=>bar.pane.fullscreenRequested() },
                { key:"continuous", label:bar.engine.continuous ? qsTranslate("MoRead", "切回分页") : qsTranslate("MoRead", "连续滚动"), symbol:"scroll_text", shortcut:bar.pane.keySeq("continuous","C"), run:()=>bar.engine.setContinuous(!bar.engine.continuous) },
                { key:"fit", label:bar.engine.fitWidth ? qsTranslate("MoRead", "适合页面") : qsTranslate("MoRead", "适合宽度"), symbol:"expand", visible:bar.engine.fixedLayout, shortcut:bar.pane.keySeq("fitWidth","W"), run:()=>bar.engine.setFitWidth(!bar.engine.fitWidth) },
                { key:"rotate", label:qsTranslate("MoRead", "顺时针旋转 90°"), symbol:"rotate_ccw", visible:bar.engine.fixedLayout, shortcut:bar.pane.keySeq("rotate","R"), run:()=>bar.engine.rotateClockwise() },
                { key:"preferences", label:qsTranslate("MoRead", "应用设置"), symbol:"settings_2", shortcut:"Ctrl+,", run:()=>bar.pane.settingsRequested(0) }
            ]}
        ]
    }
}
