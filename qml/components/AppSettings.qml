import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Popup {
    id: panel
    required property var host
    readonly property var prefs: library.preferences
    readonly property var services: ["auto", "google", "memory", "libre"]
    readonly property var directions: ["auto", "zh", "en"]
    readonly property var sections: ["外观与阅读", "查词与翻译", "性能与缓存", "快捷键", "版本与数据", "文字识别"]
    readonly property var glyphs: ["book_open", "languages", "layers", "sliders_horizontal", "info", "scan_text"]
    property int section: 0
    property string message: ""
    property real used: 0
    property int limit: 0
    property var lexicon: ({})
    property bool confirmReset: false
    property bool confirmClear: false
    property var ocrUsage: ({})
    objectName: "appSettings"
    width: Math.min(768, Overlay.overlay.width - 36)
    height: Math.min(590, Overlay.overlay.height - 30)
    anchors.centerIn: Overlay.overlay
    modal: true
    focus: true
    padding: 0
    closePolicy: Popup.CloseOnEscape
    background: Rectangle { radius: 18; color: Theme.surface; border.color: Theme.line }
    Overlay.modal: Rectangle { color: "#66212722" }
    function refreshUsage() {
        let n = 0
        for (let tab of host.tabs) n += tab.engine.pageCacheBytes()
        used = n / 1048576
        limit = host.primaryEngine.pageCacheLimitMiB()
    }
    function show(which = 0) {
        section = which
        lexicon = library.lexiconInfo()
        ocrUsage = library.ocr.stats()
        confirmClear = false
        message = ""
        confirmReset = false
        endpoint.text = prefs.translationUrl
        author.text = prefs.pdfAuthor
        refreshUsage()
        open()
    }
    function set(key, value) {
        if (!library.setPreference(key, value)) {
            message = key === "translationUrl" ? "请输入 HTTPS 地址或本机回环地址，不含凭据、参数和片段。" : "设置未保存，请检查输入。"
            return false
        }
        message = ""
        return true
    }
    onSectionChanged: {
        message = ""
        confirmReset = confirmClear = false
        if (scroller) scroller.contentY = 0
        if (section === 5) ocrUsage = library.ocr.stats()
    }
    Connections {
        target: library.ocr
        function onFinished() { if (panel.visible) panel.ocrUsage = library.ocr.stats() }
    }
    Timer { interval: 1300; running: panel.visible && panel.section === 2; repeat: true; onTriggered: panel.refreshUsage() }
    Connections {
        target: panel.host.primaryEngine
        function onNotice(message) { if (panel.visible && panel.section === 3) panel.message = message }
    }

    component LabelText: Text {
        Layout.fillWidth: true
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        color: Theme.ink
        font { family: Theme.uiFont; pixelSize: 14; weight: Font.Medium }
    }
    component Hint: LabelText {
        color: "#706D63"
        font.pixelSize: 12
        font.weight: Font.Normal
        lineHeight: 1.32
    }
    component Divider: Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.line }
    component PlainInput: TextField {
        Layout.fillWidth: true
        color: Theme.ink
        font { family: Theme.uiFont; pixelSize: 13 }
        selectByMouse: true
        implicitHeight: 36
        leftPadding: 11
        background: Rectangle { radius: 7; color: "white"; border.color: parent.activeFocus ? Theme.accent : Theme.line }
    }
    component Mini: PillButton { compact: true; primary: false; outline: true }
    component Option: RowLayout {
        id: option
        required property string label
        required property string setting
        property string caption: ""
        Layout.fillWidth: true
        spacing: 12
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4
            LabelText { text: option.label }
            Hint { visible: !!text; text: option.caption }
        }
        Switch {
            id: toggle
            objectName: "setting_" + option.setting
            checked: !!panel.prefs[option.setting]
            Accessible.name: option.label
            onToggled: panel.set(option.setting, checked)
            implicitWidth: 46
            implicitHeight: 32
            indicator: Rectangle {
                implicitWidth: 44; implicitHeight: 24; radius: 12
                anchors.centerIn: parent
                color: toggle.checked ? Theme.accent : "#CBC8BC"
                border.color: toggle.activeFocus ? Theme.gold : color
                Rectangle {
                    width: 18; height: 18; radius: 9; color: "white"; y: 3
                    x: toggle.checked ? 23 : 3
                    Behavior on x { NumberAnimation { duration: 110 } }
                }
            }
        }
    }
    component RangeRow: RowLayout {
        id: range
        required property string label
        required property string setting
        required property int lo
        required property int hi
        property int step: 1
        property string unit: " px"
        Layout.fillWidth: true
        spacing: 14
        LabelText { Layout.fillWidth: false; Layout.preferredWidth: 120; text: range.label }
        AppSlider {
            id: slider
            objectName: "setting_" + range.setting
            Layout.fillWidth: true
            from: range.lo; to: range.hi; stepSize: range.step
            snapMode: Slider.SnapAlways
            value: panel.prefs[range.setting]
            Accessible.name: range.label
            onPressedChanged: if (!pressed && panel.visible) panel.set(range.setting, Math.round(value))
            onMoved: if (!pressed) panel.set(range.setting, Math.round(value))
        }
        LabelText {
            Layout.fillWidth: false; Layout.preferredWidth: 70
            horizontalAlignment: Text.AlignRight
            color: Theme.accent
            text: Math.round(slider.value) + range.unit
        }
    }
    component Choice: ComboBox {
        Layout.preferredWidth: 227
        implicitHeight: 36
        font { family: Theme.uiFont; pixelSize: 13 }
        background: Rectangle { color: "white"; radius: 8; border.color: parent.activeFocus ? Theme.accent : Theme.line }
    }

    contentItem: RowLayout {
        spacing: 0
        Rectangle {
            Layout.fillHeight: true
            Layout.preferredWidth: 191
            color: "#EEECE3"
            radius: 18
            Rectangle { anchors.right: parent.right; height: parent.height; width: 18; color: parent.color }
            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 15
                spacing: 6
                RowLayout {
                    Layout.topMargin: 9
                    Layout.bottomMargin: 20
                    Layout.leftMargin: 11
                    spacing: 11
                    Icon { name: "settings_2"; size: 23; color: Theme.accent }
                    LabelText { text: "设置"; font.pixelSize: 21; font.weight: Font.DemiBold }
                }
                Repeater {
                    model: panel.sections
                    delegate: Rectangle {
                        id: category
                        required property string modelData
                        required property int index
                        readonly property bool selected: panel.section === index
                        objectName: "settingsSection_" + index
                        Layout.fillWidth: true
                        implicitHeight: 42
                        radius: 10
                        activeFocusOnTab: true
                        Accessible.role: Accessible.PageTab
                        Accessible.name: modelData
                        Accessible.selected: selected
                        Accessible.onPressAction: panel.section = index
                        Keys.onReturnPressed: panel.section = index
                        color: selected ? Theme.accent : hit.containsMouse ? Theme.surface : "transparent"
                        border.width: activeFocus ? 1 : 0
                        border.color: Theme.gold
                        RowLayout {
                            anchors { fill: parent; margins: 12 }
                            spacing: 12
                            Icon { name: panel.glyphs[category.index]; size: 17; color: category.selected ? "#FBF7EA" : Theme.inkSoft }
                            LabelText { text: category.modelData; color: category.selected ? "white" : Theme.inkSoft }
                        }
                        MouseArea { id: hit; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: panel.section = category.index }
                    }
                }
                Item { Layout.fillHeight: true }
                Hint { Layout.leftMargin: 10; text: "墨阅  MoRead  " + Qt.application.version }
            }
        }

        ColumnLayout {
            Layout.fillHeight: true
            Layout.fillWidth: true
            Layout.leftMargin: 26; Layout.rightMargin: 22; Layout.topMargin: 18; Layout.bottomMargin: 18
            spacing: 15
            RowLayout {
                LabelText { text: panel.sections[panel.section]; font.pixelSize: 19; font.weight: Font.DemiBold }
                IconButton { objectName: "closeAppSettings"; icon: "x"; buttonSize: 32; iconSize: 18; tooltip: "关闭设置"; onClicked: panel.close() }
            }
            Divider {}
            Flickable {
                id: scroller
                Layout.fillHeight: true; Layout.fillWidth: true
                contentWidth: width
                contentHeight: body.implicitHeight + 8
                boundsBehavior: Flickable.StopAtBounds
                clip: true
                ScrollBar.vertical: ScrollBar {}
                ColumnLayout {
                    id: body
                    width: scroller.width - 12
                    spacing: 17
                    ColumnLayout {
                        visible: panel.section === 0
                        Layout.fillWidth: true
                        spacing: 17
                        Option { label: "精简书架侧栏"; setting: "compactShelf"; caption: "仅显示图标，为书籍留出更多宽度。" }
                        Option { label: "显示继续阅读"; setting: "showContinue"; caption: "在书架首页展示最近打开的书。" }
                        Divider {}
                        RangeRow { label: "页面缩略栏宽度"; setting: "thumbnailWidth"; lo: 120; hi: 240; step: 2 }
                        RangeRow { label: "边注栏宽度"; setting: "marginWidth"; lo: 300; hi: 520; step: 2 }
                        RangeRow { label: "边注与释义字号"; setting: "marginFont"; lo: 12; hi: 22 }
                        Divider {}
                        RowLayout {
                            LabelText { text: "PDF 批注署名" }
                            PlainInput {
                                id: author; objectName: "setting_pdfAuthor"
                                Layout.maximumWidth: 235; maximumLength: 80
                                Accessible.name: "新建 PDF 批注署名"
                                onEditingFinished: if (!panel.set("pdfAuthor", text)) text = panel.prefs.pdfAuthor
                            }
                        }
                        Hint { text: "署名只用于新写入的批注。正文字体、主题、行距和翻页方式在阅读页的「排版与主题」中按书保存。" }
                    }
                    ColumnLayout {
                        visible: panel.section === 1
                        Layout.fillWidth: true
                        spacing: 14
                        Option { label: "查词未命中时自动联网翻译"; setting: "allowLookup"
                            caption: "主动查词时先查本地。在边注栏也可单独翻译选区，或仅使用离线词典。" }
                        RowLayout {
                            LabelText { text: "翻译服务" }
                            Choice {
                                objectName: "translationProvider"
                                Accessible.name: "翻译服务"
                                model: ["自动切换", "Google 翻译", "MyMemory", "自建 LibreTranslate"]
                                currentIndex: panel.services.indexOf(panel.prefs.translationService)
                                onActivated: index => panel.set("translationService", panel.services[index])
                            }
                        }
                        RowLayout {
                            visible: panel.prefs.translationService === "libre"
                            PlainInput { id: endpoint; objectName: "translationEndpoint"; placeholderText: "服务完整地址，含 /translate"; Accessible.name: placeholderText }
                            Mini { text: "保存地址"; onClicked: if (panel.set("translationUrl", endpoint.text)) panel.message = "服务地址已保存" }
                        }
                        Hint {
                            text: ["选区先发给 Google，服务不可用时再发给 MyMemory。两者均失败时尝试本机模型。", "选区仅发给 Google 翻译。", "选区仅发给 MyMemory，使用中英互译，免费额度有限。", "选区仅发给已保存的自建地址。支持 HTTPS 或本机 HTTP，无需密钥的 /translate 接口。"][panel.services.indexOf(panel.prefs.translationService)] + " 请勿发送敏感文字。"
                        }
                        RowLayout {
                            LabelText { text: "目标语言" }
                            Choice {
                                Accessible.name: "目标语言"
                                model: ["自动 · 中英互译", "简体中文", "英语"]
                                currentIndex: panel.directions.indexOf(panel.prefs.translationDirection)
                                onActivated: index => panel.set("translationDirection", panel.directions[index])
                            }
                        }
                        RangeRow { label: "每段请求超时"; setting: "translationTimeout"; lo: 4; hi: 45; unit: " 秒" }
                        Divider {}
                        LabelText { text: panel.lexicon.heads ? "离线词库已就绪" : "词库缺失或格式不匹配"; color: panel.lexicon.heads ? Theme.accent : Theme.danger }
                        Hint {
                            text: panel.lexicon.heads ? "英汉 " + Number(panel.lexicon.heads).toLocaleString(Qt.locale(), 'f', 0) + " 条，中文释义反查 " + Number(panel.lexicon.reverse).toLocaleString(Qt.locale(), 'f', 0) + " 条。自定义词典优先。"
                                                      : "请恢复安装包中的 English.lex 到程序目录。"
                        }
                        Hint { text: panel.host.primaryEngine.localTranslationAvailable() ? "本机中英互译已就绪，无需联网。默认查不到整句时会使用本机模型。" : "未安装离线翻译组件，仍可查词或使用在线服务。" }
                        Mini { text: "查询与管理词典"; icon: "book_open"; onClicked: { panel.close(); panel.host.openDictionary() } }
                    }
                    ColumnLayout {
                        visible: panel.section === 2
                        Layout.fillWidth: true
                        spacing: 17
                        RowLayout {
                            LabelText { text: "每个窗格的页面缓存" }
                            Choice {
                                id: capacity
                                objectName: "cacheCapacity"
                                Accessible.name: "每个窗格的页面缓存"
                                readonly property var amounts: [0, 32, 64, 96, 128, 192, 256, 384, 512]
                                model: ["自动 · 随可用内存调整", "32 MiB", "64 MiB", "96 MiB", "128 MiB", "192 MiB", "256 MiB", "384 MiB", "512 MiB"]
                                currentIndex: amounts.indexOf(panel.prefs.pageCacheMiB)
                                onActivated: index => { panel.set("pageCacheMiB", amounts[index]); panel.refreshUsage() }
                            }
                        }
                        Hint { text: "当前目标 " + panel.limit + " MiB，作用于 PDF 图块和固定页面图像。自动模式按可用内存分配 24 至 144 MiB。单张大图可能短时超出目标。" }
                        Option { label: "预取下一页 PDF"; setting: "prefetch"; caption: "在当前页显示后准备下一页。高倍放大时自动暂停预取。" }
                        Divider {}
                        RowLayout {
                            ColumnLayout {
                                LabelText { text: "已打开文档的图像缓存" }
                                LabelText { text: panel.used.toFixed(1) + " MiB"; font.pixelSize: 25; color: Theme.accent }
                            }
                            Mini {
                                objectName: "clearCaches"
                                text: "清理缓存"
                                icon: "trash"
                                onClicked: { library.clearPageCaches(); panel.refreshUsage(); panel.message = "已清理页面缓存，可见页面会按需重新加载。" }
                            }
                        }
                        Hint { text: "统计页面图像和缩略图，未计入显存和排版引擎占用。清理时保留书籍、笔记、词典、进度和索引。" }
                    }
                    ColumnLayout {
                        visible: panel.section === 5
                        Layout.fillWidth: true
                        spacing: 14
                        Hint {
                            text: library.ocr.available ? "PaddleOCR · PP-OCRv5 轻量模型 / ONNX Runtime CPU。图片只在本机识别，结果存入本地书库。"
                                                        : "缺少 OCR 组件，请安装包含 ocr 目录的完整发行包。"
                        }
                        Option { label: "自动识别阅读页"; setting: "ocrAuto"; caption: "停留在无文字层的页面或含有插图的 EPUB 章节时，在本机识别文字。"; enabled: library.ocr.available }
                        Option { label: "导入时识别整本"; setting: "ocrImport"; caption: "后台识别扫描页和书中插图，加入全库正文检索。"; enabled: library.ocr.available }
                        RowLayout {
                            LabelText { text: "识别精度" }
                            Choice {
                                model: ["快速 · 896", "均衡 · 1280", "精细 · 1792"]
                                currentIndex: panel.prefs.ocrDetail
                                Accessible.name: "识别精度"
                                onActivated: index => panel.set("ocrDetail", index)
                            }
                        }
                        Option { label: "纯英文教材模式"; setting: "ocrEnglish"; caption: "切换至英文专用模型。中文和混排文档请关闭。" }
                        Divider {}
                        RowLayout {
                            LabelText {
                                text: "已存 " + (panel.ocrUsage.pages || 0) + " 页或章节   ·   " + ((panel.ocrUsage.bytes || 0) < 1048576
                                    ? Math.ceil((panel.ocrUsage.bytes || 0) / 1024) + " KiB"
                                    : (panel.ocrUsage.bytes / 1048576).toFixed(2) + " MiB")
                                color: Theme.accent
                            }
                            Mini {
                                text: library.ocr.busy ? "停止识别" : "识别全库"
                                objectName: "scanLibraryOcr"
                                enabled: library.ocr.available
                                onClicked: {
                                    if (library.ocr.busy) library.ocr.cancel()
                                    else { let n = library.scanLibraryOcr(); panel.message = n ? n + " 本已加入本机队列" : "没有需要识别的图书" }
                                }
                            }
                        }
                        Hint { visible: !!library.ocr.status; text: library.ocr.status }
                        RowLayout {
                            Mini {
                                text: panel.confirmClear ? "确认清除" : "清除识别记录"
                                onClicked: {
                                    if (!panel.confirmClear) { panel.confirmClear = true; return }
                                    if (library.ocr.clear()) panel.ocrUsage = library.ocr.stats()
                                    else panel.message = "清理失败，请检查书库是否可写"
                                    panel.confirmClear = false
                                }
                            }
                            Mini { text: "取消"; visible: panel.confirmClear; onClicked: panel.confirmClear = false }
                        }
                        Hint { text: "清除时会停止识别，并移除 OCR 文字、位置和检索记录。书籍、批注和原始文字层会保留。" }
                    }
                    ColumnLayout {
                        visible: panel.section === 3
                        Layout.fillWidth: true
                        spacing: 9
                        Hint { text: "输入按键组合后回车保存，留空回车可恢复该项默认值。应用设置使用 Ctrl+,。" }
                        Repeater {
                            model: panel.section === 3 ? panel.host.primaryEngine.shortcutList : []
                            delegate: RowLayout {
                                id: shortcutRow
                                required property var modelData
                                Layout.fillWidth: true
                                LabelText { text: shortcutRow.modelData.label }
                                PlainInput {
                                    Layout.maximumWidth: 187
                                    text: shortcutRow.modelData.sequence
                                    placeholderText: shortcutRow.modelData.defaultSequence
                                    Accessible.name: shortcutRow.modelData.label
                                    onAccepted: {
                                        panel.message = ""
                                        const d = shortcutRow.modelData
                                        if (!panel.host.primaryEngine.setShortcut(d.action, text)) text = d.sequence
                                    }
                                }
                            }
                        }
                    }
                    ColumnLayout {
                        visible: panel.section === 4
                        Layout.fillWidth: true
                        spacing: 16
                        RowLayout {
                            LabelText { text: "墨阅 MoRead  " + Qt.application.version; font.pixelSize: 18 }
                            Mini { text: "检查更新"; onClicked: { panel.close(); panel.host.checkForUpdates() } }
                        }
                        Hint { text: "仅在手动检查时连接 GitHub。版本说明和下载地址来自此项目的正式发布页。" }
                        Divider {}
                        RowLayout {
                            LabelText { text: "本机书库  ·  " + library.totalCount + " 本" }
                            Mini { text: "打开书库目录"; icon: "folder_open"; onClicked: if (!library.openDataFolder()) panel.message = "无法打开书库目录" }
                        }
                        Hint { text: "书架的「更多」中可备份或恢复书库。引用的外部原件需单独保管。" }
                        Divider {}
                        Hint { text: "恢复本页设置会重置界面、翻译、PDF 署名与缓存偏好。保留阅读记录、每本书的排版和自定义快捷键。" }
                        RowLayout {
                            Mini {
                                text: panel.confirmReset ? "确认恢复默认设置" : "恢复默认设置"
                                onClicked: {
                                    if (!panel.confirmReset) { panel.confirmReset = true; return }
                                    library.resetPreferences()
                                    endpoint.text = panel.prefs.translationUrl
                                    author.text = panel.prefs.pdfAuthor
                                    panel.confirmReset = false
                                    panel.message = "已恢复默认设置"
                                }
                            }
                            Mini { visible: panel.confirmReset; text: "取消"; onClicked: panel.confirmReset = false }
                        }
                    }
                }
            }
            Hint { visible: !!panel.message; text: panel.message; color: Theme.accent }
        }
    }
}
