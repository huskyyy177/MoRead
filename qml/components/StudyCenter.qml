import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as Dialogs

Item {
    id: root
    readonly property bool opened: panel.visible || editor.visible || chooser.visible || confirm.visible
    property int section: 0
    property int limit: 100
    property var entries: []
    property var selected: []
    property string message: ""
    property string definition: ""
    readonly property var dictionaryReader: reader.createSession(root)
    readonly property string provider: ({"auto": qsTranslate("MoRead", "Google，失败后转 MyMemory"), "google": qsTranslate("MoRead", "Google 翻译"),
                                         "memory": "MyMemory", "libre": qsTranslate("MoRead", "自建 LibreTranslate")})[library.preferences.translationService]
    Connections {
        target: root.dictionaryReader
        function onLookupChanged() {
            if (root.dictionaryReader.lookupVisible)
                root.definition = root.dictionaryReader.lookupStatus + "\n" + root.dictionaryReader.lookupResult
        }
    }
    function translate() {
        delay.stop()
        if (dictionaryReader.lookupLoading) {
            dictionaryReader.closeLookup()
            definition = ""
        } else if (search.text.trim()) dictionaryReader.translateText(search.text, true)
    }
    readonly property string filter: ["", "highlight", "underline", "note", "ink", "margin"][kind.currentIndex] || ""
    signal jumpRequested(var entry)

    function refresh() {
        if (!panel.visible) return
        delay.stop()
        entries = section === 0 ? library.researchEntries(search.text, filter, limit + 1)
                                : section === 1 ? library.citationBooks(search.text) : library.localDictionaries()
        if (section === 2) define()
    }
    function define() {
        delay.stop()
        dictionaryReader.closeLookup()
        definition = search.text.trim().length ? library.localDefinition(search.text) ||
                     (library.lexiconInfo().heads ? (library.lite ? qsTranslate("MoRead", "离线词典未收录这段文字，请尝试选取单个词语。") : qsTranslate("MoRead", "未命中，可尝试选取单个词语或使用联网翻译。")) : qsTranslate("MoRead", "缺少 English.lex，请恢复安装包内的词库。")) : ""
    }
    function switchSection(n) {
        dictionaryReader.closeLookup()
        entries = []
        section = n
        limit = 100
        message = ""
        search.clear()
        refresh()
        search.forceActiveFocus()
    }
    function open(which = 0) {
        selected = []
        panel.open()
        switchSection(which)
    }
    function toggle(id) {
        selected = selected.indexOf(id) >= 0 ? selected.filter(value => value !== id) : selected.concat([id])
    }
    function jump(entry) {
        panel.close()
        jumpRequested(entry)
    }
    function exportBooks(format) {
        if (selected.length > 0) library.exportCitations(selected, format)
    }
    function askImport(url) {
        const s = decodeURIComponent(String(url).split("/").pop()).replace(/\.[^.]+$/, "").trim()
        if (entries.some(d => !d.builtin && d.name === s)) {
            confirm.key = s
            confirm.path = String(url)
            confirm.open()
        } else library.loadDictionary(String(url))
    }
    Timer { id: delay; interval: 180; onTriggered: root.refresh() }
    Connections {
        target: library
        function onStudyChanged() { root.refresh() }
        function onFileCreated(label, path) { if (panel.visible) root.message = label + " · " + path }
        function onErrorOccurred(message) { if (panel.visible) root.message = message }
        function onDictionaryLoaded(name, count, error) {
            root.message = error || qsTranslate("MoRead", "已导入 ") + name + " · " + count + qsTranslate("MoRead", " 词")
        }
    }

    component Sheet: Popup {
        anchors.centerIn: Overlay.overlay
        padding: 20
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        background: Rectangle { radius: 16; color: Theme.surface; border.color: Theme.line }
        Overlay.modal: Rectangle { color: "#61201F18" }
    }
    component LabelText: Text {
        Layout.fillWidth: true
        color: Theme.ink
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        font { family: Theme.uiFont; pixelSize: 14 }
    }
    component Caption: LabelText { font.pixelSize: 12; color: Theme.muted }
    component Mini: PillButton { compact: true; primary: false; outline: true }
    component Input: TextField {
        Layout.fillWidth: true
        implicitHeight: 36
        leftPadding: 12
        selectByMouse: true
        color: Theme.ink
        placeholderTextColor: Theme.muted
        font { family: Theme.uiFont; pixelSize: 14 }
        Accessible.name: placeholderText
        background: Rectangle { radius: 9; color: Theme.bg; border.color: parent.activeFocus ? Theme.accent : Theme.line }
    }
    component Card: Rectangle {
        width: ListView.view.width - 14
        radius: 9
        color: Theme.bg
        border.color: Theme.line
    }
    component Empty: Caption {
        visible: parent.count === 0
        width: parent.width - 20
        anchors.centerIn: parent
        horizontalAlignment: Text.AlignHCenter
    }
    Sheet {
        id: panel
        objectName: "studyCenter"
        width: Math.min(780, Overlay.overlay.width - 34)
        height: Math.min(654, Overlay.overlay.height - 30)
        onOpened: root.refresh()
        onClosed: { root.entries = []; delay.stop(); root.dictionaryReader.closeLookup() }
        contentItem: ColumnLayout {
            spacing: 12
            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                Icon { name: "book_marked"; size: 22; color: Theme.accent }
                LabelText { text: qsTranslate("MoRead", "笔记与文献"); font.pixelSize: 19; font.weight: Font.DemiBold }
                Repeater {
                    model: [qsTranslate("MoRead", "全库笔记"), qsTranslate("MoRead", "参考文献"), (library.lite ? qsTranslate("MoRead", "离线词典") : qsTranslate("MoRead", "词典与翻译"))]
                    delegate: PillButton {
                        required property int index
                        required property string modelData
                        objectName: "studyTab" + index
                        text: modelData
                        compact: true
                        primary: root.section === index
                        onClicked: root.switchSection(index)
                    }
                }
                IconButton { icon: "x"; buttonSize: 32; tooltip: qsTranslate("MoRead", "关闭"); onClicked: panel.close() }
            }
            RowLayout {
                Layout.fillWidth: true
                Input {
                    id: search
                    objectName: "studySearch"
                    placeholderText: [qsTranslate("MoRead", "搜索书名、作者、摘录或笔记"), qsTranslate("MoRead", "搜索书名、作者、DOI 或期刊"), qsTranslate("MoRead", "输入中文或英文，回车查词")][root.section]
                    onTextEdited: { root.dictionaryReader.closeLookup(); root.limit = 100; delay.restart() }
                    onAccepted: root.refresh()
                }
                ComboBox {
                    id: kind
                    visible: root.section === 0
                    model: [qsTranslate("MoRead", "全部类型"), qsTranslate("MoRead", "高亮"), qsTranslate("MoRead", "下划线"), qsTranslate("MoRead", "含笔记"), qsTranslate("MoRead", "手绘"), qsTranslate("MoRead", "边注")]
                    Layout.preferredWidth: 128
                    Accessible.name: qsTranslate("MoRead", "标注类型")
                    onActivated: { root.limit = 100; root.refresh() }
                }
                Mini {
                    visible: root.section === 1
                    text: qsTranslate("MoRead", "选择筛选结果")
                    enabled: root.entries.length > 0
                    onClicked: root.selected = root.entries.map(v => v.id)
                }
                Mini { visible: root.section === 2; text: qsTranslate("MoRead", "离线查词"); onClicked: root.define() }
                Mini {
                    visible: root.section === 2 && root.dictionaryReader.localTranslationAvailable()
                    text: qsTranslate("MoRead", "本机翻译")
                    enabled: !!search.text.trim() && !root.dictionaryReader.lookupLoading
                    onClicked: { delay.stop(); root.dictionaryReader.translateLocal(search.text) }
                }
                PillButton {
                    visible: !library.lite && root.section === 2
                    objectName: "shelfTranslate"
                    compact: true
                    enabled: !!search.text.trim()
                    text: root.dictionaryReader.lookupLoading ? qsTranslate("MoRead", "取消") : qsTranslate("MoRead", "单次翻译")
                    onClicked: root.translate()
                }
            }

            StackLayout {
                currentIndex: root.section
                Layout.fillWidth: true
                Layout.fillHeight: true
                ListView {
                    clip: true
                    spacing: 8
                    ScrollBar.vertical: ScrollBar {}
                    model: root.section === 0 ? root.entries.slice(0, root.limit) : []
                    Empty { text: qsTranslate("MoRead", "暂无匹配的笔记") }
                    delegate: Card {
                        required property int index
                        required property var modelData
                        id: note
                        objectName: "studyNote" + index
                        activeFocusOnTab: true
                        height: summary.implicitHeight + 24
                        color: hovered.hovered || activeFocus ? Theme.accentSoft : Theme.bg
                        Accessible.role: Accessible.Button
                        Accessible.name: modelData.title + " " + modelData.location + " " + (modelData.note || modelData.text || modelData.label)
                        Accessible.onPressAction: jump()
                        Keys.onReturnPressed: jump()
                        function jump() {
                            root.jump(modelData)
                        }
                        HoverHandler { id: hovered; cursorShape: Qt.PointingHandCursor }
                        TapHandler { onTapped: note.jump() }
                        ColumnLayout {
                            id: summary
                            anchors { left: parent.left; right: parent.right; margins: 14; verticalCenter: parent.verticalCenter }
                            spacing: 6
                            RowLayout {
                                LabelText {
                                    text: note.modelData.title + "  ·  " + note.modelData.location
                                    font.weight: Font.DemiBold
                                    maximumLineCount: 1
                                    elide: Text.ElideRight
                                }
                                Caption {
                                    Layout.fillWidth: false
                                    text: note.modelData.label + "    " + note.modelData.date
                                    color: Theme.accent
                                }
                            }
                            LabelText {
                                text: note.modelData.text || (note.modelData.strokes && note.modelData.strokes.length ? qsTranslate("MoRead", "手写边注") : note.modelData.label || "")
                                color: Theme.inkSoft
                                maximumLineCount: 3
                                elide: Text.ElideRight
                            }
                            LabelText {
                                text: note.modelData.note || ""
                                visible: text.length > 0
                                maximumLineCount: 2
                                elide: Text.ElideRight
                                color: Theme.accent
                            }
                        }
                    }
                    footer: Mini {
                        visible: root.entries.length > root.limit
                        height: visible ? 34 : 0
                        text: qsTranslate("MoRead", "继续加载")
                        onClicked: { root.limit += 100; root.refresh() }
                    }
                }
                ListView {
                    clip: true
                    spacing: 7
                    model: root.section === 1 ? root.entries : []
                    ScrollBar.vertical: ScrollBar {}
                    Empty { text: qsTranslate("MoRead", "没有匹配的文献") }
                    delegate: Card {
                        required property var modelData
                        required property int index
                        id: book
                        height: 74
                        RowLayout {
                            anchors { fill: parent; margins: 11 }
                            CheckBox {
                                objectName: "citeCheck" + book.index
                                Accessible.name: book.modelData.title
                                checked: root.selected.indexOf(book.modelData.id) >= 0
                                onClicked: root.toggle(book.modelData.id)
                            }
                            ColumnLayout {
                                spacing: 5
                                Layout.fillWidth: true
                                LabelText {
                                    font.weight: Font.DemiBold
                                    text: book.modelData.title || ""
                                    maximumLineCount: 1
                                    elide: Text.ElideRight
                                }
                                Caption {
                                    text: [book.modelData.author, book.modelData.year, book.modelData.journal || book.modelData.publisher,
                                           book.modelData.doi || book.modelData.isbn].filter(s => s).join("  ·  ") || qsTranslate("MoRead", "尚未补充出版信息")
                                    maximumLineCount: 1
                                    elide: Text.ElideRight
                                }
                            }
                            Mini {
                                text: qsTranslate("MoRead", "查询与补录")
                                objectName: "citeEdit" + book.index
                                onClicked: editor.begin(book.modelData)
                            }
                        }
                    }
                }
                ColumnLayout {
                    spacing: 10
                    Caption { visible: !library.lite; text: qsTranslate("MoRead", "输入时仅查本地。点击单次翻译会将输入内容发送至 ") + root.provider + "。" }
                    ScrollView {
                        visible: root.definition.length > 0
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.min(135, Math.max(70, panel.height * 0.21))
                        clip: true
                        background: Rectangle { radius: 8; color: Theme.accentSoft }
                        TextArea {
                            selectByMouse: true
                            readOnly: true
                            textFormat: TextEdit.PlainText
                            objectName: "shelfDefinition"
                            text: root.definition
                            onTextChanged: cursorPosition = 0
                            color: Theme.ink
                            padding: 12
                            wrapMode: TextEdit.Wrap
                            font { family: Theme.uiFont; pixelSize: 14 }
                        }
                    }
                    Caption {
                        text: qsTranslate("MoRead", "UTF-8 双列 TSV、TXT、CSV · JSON 键值对 · StarDict 选择 .ifo，支持 .dict.dz 和同义词")
                    }
                    ListView {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        spacing: 8
                        model: root.section === 2 ? root.entries : []
                        ScrollBar.vertical: ScrollBar {}
                        delegate: Card {
                            id: dict
                            required property var modelData
                            height: 54
                            RowLayout {
                                anchors { fill: parent; leftMargin: 14; rightMargin: 10 }
                                Icon { name: "book_open"; size: 18; color: Theme.accent }
                                LabelText {
                                    text: dict.modelData.name || ""
                                    maximumLineCount: 1
                                    elide: Text.ElideMiddle
                                }
                                Caption { Layout.fillWidth: false; text: (dict.modelData.builtin ? qsTranslate("MoRead", "内置  ·  ") : "") + dict.modelData.count + qsTranslate("MoRead", " 词") }
                                IconButton {
                                    visible: !dict.modelData.builtin
                                    enabled: !library.busy
                                    tooltip: qsTranslate("MoRead", "移除词典")
                                    icon: "trash"
                                    onClicked: { confirm.key = dict.modelData.name; confirm.path = ""; confirm.open() }
                                }
                            }
                        }
                    }
                }
            }

            Caption {
                visible: root.message.length > 0
                text: root.message
                color: Theme.accent
                maximumLineCount: 2
                elide: Text.ElideMiddle
            }
            RowLayout {
                Layout.fillWidth: true
                visible: root.section === 0
                Caption { text: root.entries.length > root.limit ? qsTranslate("MoRead", "超过 ") + root.limit + qsTranslate("MoRead", " 条 · 导出全部匹配项") : root.entries.length + qsTranslate("MoRead", " 条笔记") }
                Mini { text: "Markdown"; enabled: root.entries.length > 0; onClicked: library.exportResearch(search.text, root.filter, "md") }
                Mini { text: "JSON"; enabled: root.entries.length > 0; onClicked: library.exportResearch(search.text, root.filter, "json") }
            }
            RowLayout {
                Layout.fillWidth: true
                visible: root.section === 1
                Caption { text: qsTranslate("MoRead", "已选择 ") + root.selected.length + qsTranslate("MoRead", " 项") }
                Mini { text: qsTranslate("MoRead", "清空"); enabled: root.selected.length > 0; onClicked: root.selected = [] }
                Repeater {
                    model: ["BibTeX", "RIS", "CSL JSON"]
                    delegate: Mini {
                        required property int index
                        required property string modelData
                        text: modelData
                        enabled: root.selected.length > 0
                        onClicked: root.exportBooks(["bib", "ris", "csl"][index])
                    }
                }
            }
            RowLayout {
                visible: root.section === 2
                Caption { text: library.busy ? library.importStatus : root.entries.length + qsTranslate("MoRead", " 本离线词典") }
                PillButton {
                    compact: true
                    enabled: !library.busy
                    icon: "plus"
                    text: qsTranslate("MoRead", "导入词典")
                    onClicked: chooser.open()
                }
            }
        }
    }

    Sheet {
        id: editor
        objectName: "citationEditor"
        width: Math.min(660, Overlay.overlay.width - 40)
        height: Math.min(750, Overlay.overlay.height - 30)
        property var book: ({})
        readonly property var lookup: library.citations
        readonly property var fields: ["doi", "title", "author", "publisher", "year", "journal", "volume", "issue", "pages", "url"]
        property string localDoi: ""
        function begin(data) {
            book = data
            lookup.cancel()
            localDoi = data.doi ? "" : library.suggestDoi(data.id)
            for (let i = 0; i < fields.length; ++i) values.itemAt(i).content = data[fields[i]] || (i ? "" : localDoi)
            warning.text = ""
            editScroll.contentY = 0
            open()
            if (library.preferences.autoDoi && values.itemAt(0).content)
                lookup.query(values.itemAt(0).content, false)
        }
        function apply() {
            const meta = lookup.results[candidates.currentIndex]
            if (!meta) return
            for (let i = 0; i < fields.length; ++i)
                if (meta[fields[i]]) values.itemAt(i).content = meta[fields[i]]
            lookup.cancel()
            warning.text = qsTranslate("MoRead", "已填入查询结果，请核对后保存。书架资料不受影响。")
        }
        function save() {
            const data = {}
            for (let i = 0; i < fields.length; ++i) data[fields[i]] = values.itemAt(i).content
            if (library.saveCitation(book.id, data)) close()
            else warning.text = root.message
        }
        onClosed: lookup.cancel()
        contentItem: ColumnLayout {
            spacing: 10
            LabelText { text: qsTranslate("MoRead", "参考文献"); font.pixelSize: 19; font.weight: Font.DemiBold }
            Caption { text: library.preferences.autoDoi && (editor.localDoi || editor.book.doi)
                           ? qsTranslate("MoRead", "已启用 Crossref 自动 DOI 查询。请核对候选文献后再填入和保存。")
                           : editor.localDoi ? qsTranslate("MoRead", "已从本机文献提取 DOI，请核对。点击查询只会向 Crossref 发送对应的 DOI 或题名。")
                                            : qsTranslate("MoRead", "点击查询只会向 Crossref 发送对应的 DOI 或题名。修改仅用于文献引用。") }
            RowLayout {
                Mini { objectName: "fetchDoi"; text: qsTranslate("MoRead", "按 DOI 查询"); enabled: !editor.lookup.busy
                       onClicked: { warning.text = ""; editor.lookup.query(values.itemAt(0).content, false) } }
                Mini { objectName: "fetchTitle"; text: qsTranslate("MoRead", "按题名查询"); enabled: !editor.lookup.busy
                       onClicked: { warning.text = ""; editor.lookup.query(values.itemAt(1).content, true) } }
                Mini { visible: editor.lookup.busy; text: qsTranslate("MoRead", "停止"); onClicked: editor.lookup.cancel() }
                Item { Layout.fillWidth: true }
            }
            Caption { text: editor.lookup.message; visible: !!text; color: Theme.accent }
            RowLayout {
                visible: editor.lookup.results.length > 0
                Layout.fillWidth: true
                ComboBox {
                    id: candidates
                    Layout.fillWidth: true
                    Layout.minimumWidth: 100
                    Accessible.name: qsTranslate("MoRead", "匹配的文献")
                    model: editor.lookup.results.map(entry => [entry.year, entry.title, entry.author].filter(Boolean).join(" · "))
                    onModelChanged: currentIndex = count ? 0 : -1
                }
                Mini { text: qsTranslate("MoRead", "填入表单"); onClicked: editor.apply() }
            }
            Caption {
                visible: candidates.currentIndex >= 0 && editor.lookup.results.length > 0
                text: {
                    const record = editor.lookup.results[candidates.currentIndex]
                    return record ? [record.title, record.author, record.journal, record.doi].filter(Boolean).join(" · ") : ""
                }
                maximumLineCount: 3; elide: Text.ElideRight; color: Theme.ink
            }
            Flickable {
                id: editScroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                contentWidth: width
                clip: true
                contentHeight: fieldsColumn.implicitHeight + 8
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}
                ColumnLayout {
                    id: fieldsColumn
                    width: editScroll.width - 14
                    spacing: 8
                    Repeater {
                        id: values
                        model: ["DOI", qsTranslate("MoRead", "题名"), qsTranslate("MoRead", "作者"), qsTranslate("MoRead", "出版社"), qsTranslate("MoRead", "出版年份"), qsTranslate("MoRead", "期刊名"), qsTranslate("MoRead", "卷"), qsTranslate("MoRead", "期"), qsTranslate("MoRead", "页码范围"), qsTranslate("MoRead", "网址")]
                        delegate: RowLayout {
                            required property int index
                            required property string modelData
                            property alias content: value.text
                            Layout.fillWidth: true
                            LabelText { Layout.fillWidth: false; Layout.preferredWidth: 102; text: modelData }
                            Input {
                                id: value
                                objectName: "citation_" + editor.fields[parent.index]
                                placeholderText: parent.modelData
                                maximumLength: 1024
                                onActiveFocusChanged: if (activeFocus) {
                                    const top = parent.y
                                    editScroll.contentY = Math.max(0, Math.min(top, Math.max(editScroll.contentY, top + height - editScroll.height)))
                                }
                            }
                        }
                    }
                }
            }
            Caption { id: warning; visible: text !== ""; color: Theme.accent }
            RowLayout {
                Item { Layout.fillWidth: true }
                Mini { text: qsTranslate("MoRead", "取消"); onClicked: editor.close() }
                PillButton { compact: true; text: qsTranslate("MoRead", "保存"); objectName: "saveCitation"; onClicked: editor.save() }
            }
        }
    }

    Dialogs.FileDialog {
        id: chooser
        title: qsTranslate("MoRead", "选择词典文件")
        nameFilters: [qsTranslate("MoRead", "本地词典 (*.tsv *.txt *.csv *.json *.ifo)")]
        onAccepted: root.askImport(selectedFile)
    }
    Sheet {
        id: confirm
        property string key
        property string path
        width: Math.min(434, Overlay.overlay.width - 35)
        contentItem: ColumnLayout {
            spacing: 18
            LabelText {
                text: confirm.path ? qsTranslate("MoRead", "导入成功后会替换词典「") + confirm.key + qsTranslate("MoRead", "」。继续吗？")
                                   : qsTranslate("MoRead", "从书库移除词典「") + confirm.key + qsTranslate("MoRead", "」？源文件会保留。")
            }
            RowLayout {
                Item { Layout.fillWidth: true }
                Mini { text: qsTranslate("MoRead", "取消"); onClicked: confirm.close() }
                PillButton {
                    compact: true
                    text: confirm.path ? qsTranslate("MoRead", "替换") : qsTranslate("MoRead", "移除")
                    onClicked: {
                        if (confirm.path) library.loadDictionary(confirm.path)
                        else library.removeDictionary(confirm.key)
                        confirm.close()
                    }
                }
            }
        }
    }
}
