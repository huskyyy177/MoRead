import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as Dialogs

Popup {
    id: root
    objectName: "readingCopyEditor"
    required property var service
    readonly property bool compact: width < 800
    readonly property bool active: !service.busy && current >= 0
    readonly property string kind: ["epub","docx","md"][format.currentIndex] || "epub"
    property int current: -1
    property bool loading: false
    property bool dirty: false
    property bool closing: false
    property var structureUndo: null
    property string feedback: ""
    parent: Overlay.overlay
    anchors.centerIn: Overlay.overlay
    width: parent ? Math.min(1040, parent.width - 32) : 0
    height: parent ? Math.min(766, parent.height - 32) : 0
    padding: 20
    modal: true
    focus: true
    closePolicy: dirty || service.busy ? Popup.NoAutoClose : Popup.CloseOnEscape
    background: Rectangle { color: Theme.surface; radius: 16; border.color: Theme.line }
    Overlay.modal: Rectangle { color: "#99202A26" }
    ListModel { id: sections }
    function begin() {
        if (service.prepareCopy()) open()
    }
    function touch() {
        if (loading || !visible || current < 0) return
        dirty = true
        closing = false
        structureUndo = null
        feedback = ""
    }
    function storeSection() {
        if (current < 0 || current >= sections.count) return
        const item = sections.get(current)
        if (manuscript.text !== item.body) {
            sections.setProperty(current,"changed",true)
            sections.setProperty(current,"body",manuscript.text)
        }
        sections.setProperty(current,"caption",caption.text.trim())
    }
    function jump(index, save = true) {
        if (index < 0 || index >= sections.count) return
        if (save) storeSection()
        loading = true
        current = index
        const entry = sections.get(current)
        caption.text = entry.caption
        manuscript.text = entry.body
        manuscript.cursorPosition = 0
        catalogue.positionViewAtIndex(index,ListView.Contain)
        loading = false
    }
    function snapshot(at) {
        const item = sections.get(at)
        return {page:item.page, caption:item.caption, body:item.body, changed:item.changed}
    }
    function remember(at, count, saved, focus) {
        touch()
        structureUndo = {at:at,count:count,saved:saved,focus:focus}
    }
    function revertStructure() {
        const action = structureUndo
        if (!action) return
        if (action.count) sections.remove(action.at,action.count)
        for (let i=0; i<action.saved.length; ++i)
            sections.insert(action.at+i,action.saved[i])
        jump(action.focus,false)
        touch()
    }
    function splitSection() {
        const cut = manuscript.cursorPosition
        if (cut <= 0 || cut >= manuscript.length || sections.count >= 5000) return
        const before = manuscript.text.slice(0,cut).trim()
        const after = manuscript.text.slice(cut).trim()
        if (!before || !after || before.length>240000 || after.length>240000 ||
            /[\uD800-\uDBFF]$/.test(before) || /^[\uDC00-\uDFFF]/.test(after)) {
            feedback = qsTranslate("MoRead", "请把光标放在正文中间，两节都要有文字，每节最多 24 万字。")
            return
        }
        storeSection()
        const at = current
        const saved = [snapshot(at)]
        const heading = after.match(/^##\s+([^\n]{1,150})(?:\n|$)/)
        sections.setProperty(at,"body",before)
        sections.setProperty(at,"changed",true)
        sections.insert(at+1,{page:-1,caption:heading ? heading[1].trim() : qsTranslate("MoRead", "新章节"),body:after,changed:true})
        jump(at+1,false)
        remember(at,2,saved,at)
        caption.forceActiveFocus()
        caption.selectAll()
    }
    function mergeSection() {
        if (current<0 || current+1>=sections.count) return
        storeSection()
        const at = current
        const saved = [snapshot(at),snapshot(at+1)]
        const next = saved[1]
        const first = next.body.trim().split("\n",1)[0]
        const body = [saved[0].body.trim(), next.caption && first !== "## "+next.caption ? "## "+next.caption : "",
                      next.body.trim()].filter(Boolean).join("\n\n")
        if (body.length>240000) {
            feedback=qsTranslate("MoRead", "合并后超过 24 万字，请先拆分较长的章节。")
            return
        }
        sections.setProperty(at,"body",body)
        sections.setProperty(at,"changed",true)
        sections.remove(at+1)
        jump(at,false)
        manuscript.cursorPosition = Math.min(saved[0].body.trim().length,manuscript.length)
        remember(at,1,saved,at)
    }
    function insertSection() {
        storeSection()
        const at = current+1
        sections.insert(at,{page:-1,caption:qsTranslate("MoRead", "新章节"),body:"",changed:true})
        jump(at,false)
        remember(at,1,[],at-1)
        caption.forceActiveFocus()
        caption.selectAll()
    }
    function moveSection(delta) {
        storeSection()
        const at = current+delta
        const start = Math.min(current,at)
        const old = current
        const saved = [snapshot(start),snapshot(start+1)]
        sections.move(current,at,1)
        jump(at,false)
        remember(start,2,saved,old)
    }
    function removeSection() {
        if (sections.count < 2) return
        storeSection()
        const at = current
        const saved = [snapshot(at)]
        sections.remove(at)
        jump(Math.min(at,sections.count-1),false)
        remember(at,0,saved,at)
    }
    function edition() {
        storeSection()
        const result = []
        for (let i=0;i<sections.count;++i) {
            const item=sections.get(i)
            const out={page:item.page,caption:item.caption}
            if (item.changed) out.body=item.body
            result.push(out)
        }
        return {title:bookTitle.text,author:author.text,language:["","zh","en","ja","ko","fr","de","es"][language.currentIndex],
                sections:result}
    }
    function nameOf(n) {
        return (service.report.format === "PDF" ? qsTranslate("MoRead", "第 %1 页") : qsTranslate("MoRead", "第 %1 节")).arg(n+1)
    }
    onClosed: {
        loading=true
        current=-1
        structureUndo=null
        sections.clear()
        manuscript.clear()
        caption.clear()
        bookTitle.clear()
        author.clear()
        language.currentIndex=0
        closing=dirty=loading=false
        feedback=""
    }
    Connections {
        target: root.service
        function onChanged() { if (root.visible && root.service.busy) root.feedback="" }
        function onReportChanged() { if (root.visible && !root.service.report.format) root.close() }
        function onCopyReady(units) {
            if (!root.visible) return
            root.loading=true
            for (const unit of units) {
                const rows=unit[1]
                if (!rows.length) continue
                const title=rows[0][2] ? String(rows[0][1]).slice(0,150) : root.nameOf(unit[0])
                const body=rows.map(row => (row[2] ? "## " : "")+row[1]).join("\n\n")
                sections.append({page:unit[0],caption:title,body:body,changed:false})
            }
            root.jump(0,false)
            root.loading=false
            root.dirty=false
            root.feedback=qsTranslate("MoRead", "只在内存中编辑筛选正文。保存前会重新检查敏感内容和指令。")
        }
        function onCopySaved() {
            if (!root.visible) return
            root.dirty=false
            root.closing=false
            root.structureUndo=null
            root.feedback=root.service.message
        }
    }
    Dialogs.FileDialog {
        id: output
        fileMode: Dialogs.FileDialog.SaveFile
        title: qsTranslate("MoRead", "另存编辑副本")
        defaultSuffix: root.kind
        nameFilters: [root.kind.toUpperCase()+" (*."+root.kind+")"]
        onAccepted: {
            root.feedback=""
            root.service.exportEditedCopy(String(selectedFile),root.kind,root.edition())
        }
    }
    component Note: Text {
        color: Theme.inkSoft
        textFormat: Text.PlainText
        font { family: Theme.uiFont; pixelSize: 13 }
        elide: Text.ElideRight
        Layout.minimumWidth: 0
    }
    component Tool: PillButton {
        compact: true
        primary: false
        outline: true
    }
    component Input: TextField {
        Layout.fillWidth: true
        Layout.minimumWidth: 40
        maximumLength: 200
        implicitHeight: 38
        color: Theme.ink
        leftPadding: 12
        font { family: Theme.uiFont; pixelSize: 14 }
        background: Rectangle { color: "#fffefb"; radius: 7; border.color: parent.activeFocus ? Theme.accent : Theme.line }
        onTextEdited: root.touch()
    }
    contentItem: ColumnLayout {
        spacing: 13
        RowLayout {
            Layout.fillWidth: true
            Note {
                text: qsTranslate("MoRead", "编辑阅读副本")
                color: Theme.accent
                font { pixelSize: 19; weight: Font.DemiBold }
            }
            Note { Layout.fillWidth: true; text: root.service.fileName }
            ComboBox {
                id: format
                objectName: "copyFormat"
                model: ["EPUB","DOCX","Markdown"]
                Accessible.name: qsTranslate("MoRead", "文件格式")
                implicitWidth: 121
            }
            PillButton {
                objectName: "copySave"
                text: qsTranslate("MoRead", "另存副本…")
                enabled: root.active
                compact: true
                onClicked: output.open()
            }
            IconButton {
                objectName: "copyClose"
                icon: "x"
                buttonSize: 30
                tooltip: qsTranslate("MoRead", "关闭")
                enabled: !root.service.busy
                onClicked: { if (root.dirty) root.closing=true; else root.close() }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            enabled: root.active
            Input {
                id: bookTitle
                objectName: "copyTitle"
                Layout.preferredWidth: 360
                placeholderText: qsTranslate("MoRead", "书名（可选）")
                Accessible.name: placeholderText
            }
            Input {
                id: author
                objectName: "copyAuthor"
                Layout.preferredWidth: 196
                placeholderText: qsTranslate("MoRead", "作者（可选）")
                Accessible.name: placeholderText
            }
            ComboBox {
                id: language
                model: [qsTranslate("MoRead", "自动识别语言"),"中文","English","日本語","한국어","Français","Deutsch","Español"]
                implicitWidth: root.compact ? 120 : 160
                Accessible.name: qsTranslate("MoRead", "正文语言")
                onActivated: root.touch()
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            enabled: root.active
            spacing: 16
            ColumnLayout {
                Layout.fillHeight: true
                Layout.preferredWidth: root.compact ? 172 : 236
                spacing: 9
                RowLayout {
                    Layout.fillWidth: true
                    Note {
                        Layout.fillWidth: true
                        text: qsTranslate("MoRead", "目录 · %1").arg(sections.count)
                        font.weight: Font.DemiBold
                    }
                    Tool {
                        objectName: "copyNewSection"
                        enabled: sections.count < 5000
                        text: qsTranslate("MoRead", "新增")
                        onClicked: root.insertSection()
                    }
                }
                ListView {
                    id: catalogue
                    Layout.fillHeight: true
                    Layout.fillWidth: true
                    clip: true
                    model: sections
                    spacing: 4
                    ScrollBar.vertical: ScrollBar {}
                    delegate: ItemDelegate {
                        id: section
                        required property int index
                        required property string caption
                        required property string body
                        objectName: "copySection_"+index
                        width: ListView.view.width
                        height: 56
                        padding: 9
                        background: Rectangle {
                            radius: 8
                            color: root.current === section.index ? Theme.accentSoft :
                                   section.hovered ? Theme.surfaceAlt : "transparent"
                        }
                        contentItem: ColumnLayout {
                            spacing: 3
                            Note {
                                Layout.fillWidth: true
                                color: Theme.accent
                                font.weight: Font.DemiBold
                                text: (section.index+1)+"   "+section.caption
                            }
                            Note {
                                Layout.fillWidth: true
                                font.pixelSize: 12
                                text: section.body.slice(0,80).replace(/^## /,"").replace(/\s+/g," ")
                            }
                        }
                        onClicked: root.jump(index)
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Tool {
                        objectName: "copyMoveUp"
                        text: "↑"
                        Accessible.name: qsTranslate("MoRead", "上移")
                        enabled: root.current>0
                        onClicked: root.moveSection(-1)
                    }
                    Tool {
                        objectName: "copyMoveDown"
                        text: "↓"
                        Accessible.name: qsTranslate("MoRead", "下移")
                        enabled: root.current+1<sections.count
                        onClicked: root.moveSection(1)
                    }
                    Tool {
                        objectName: "copyRemove"
                        text: qsTranslate("MoRead", "移除")
                        enabled: sections.count>1
                        onClicked: root.removeSection()
                    }
                }
            }
            ColumnLayout {
                Layout.fillHeight: true
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 8
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    Input {
                        id: caption
                        objectName: "copyCaption"
                        placeholderText: qsTranslate("MoRead", "章节名称")
                        Accessible.name: placeholderText
                        onTextEdited: {
                            if (root.current>=0) sections.setProperty(root.current,"caption",text)
                            root.touch()
                        }
                    }
                    Tool {
                        objectName: "copySplit"
                        text: root.compact ? qsTranslate("MoRead", "拆分") : qsTranslate("MoRead", "从光标拆分")
                        enabled: sections.count<5000 && manuscript.cursorPosition>0 && manuscript.cursorPosition<manuscript.length
                        onClicked: root.splitSection()
                    }
                    Tool {
                        objectName: "copyMerge"
                        text: root.compact ? qsTranslate("MoRead", "合并") : qsTranslate("MoRead", "合并下一节")
                        enabled: root.current+1<sections.count
                        onClicked: root.mergeSection()
                    }
                }
                ScrollView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumWidth: 40
                    clip: true
                    background: Rectangle { color: "#fffefb"; border.color: Theme.line; radius: 9 }
                    TextArea {
                        id: manuscript
                        objectName: "copyBody"
                        placeholderText: qsTranslate("MoRead", "输入正文")
                        Accessible.name: placeholderText
                        textFormat: TextEdit.PlainText
                        wrapMode: TextEdit.Wrap
                        selectByMouse: true
                        padding: 18
                        font { family: Theme.uiFont; pixelSize: 16 }
                        color: Theme.ink
                        onTextChanged: root.touch()
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Note {
                        Layout.fillWidth: true
                        text: qsTranslate("MoRead", "每行一段。用 ## 和空格标出小标题。")
                        font.pixelSize: 12
                    }
                    Tool {
                        objectName: "copyUndoStructure"
                        visible: !!root.structureUndo
                        text: qsTranslate("MoRead", "撤销目录操作")
                        onClicked: root.revertStructure()
                    }
                    Tool { visible: !root.structureUndo; text: qsTranslate("MoRead", "撤销"); enabled: manuscript.canUndo; onClicked: manuscript.undo() }
                    Tool { text: qsTranslate("MoRead", "重做"); enabled: manuscript.canRedo; onClicked: manuscript.redo() }
                }
            }
        }
        Rectangle { implicitHeight: 1; Layout.fillWidth: true; color: Theme.line }
        RowLayout {
            Layout.fillWidth: true
            Note {
                Layout.fillWidth: true
                text: root.closing ? qsTranslate("MoRead", "关闭会丢弃未保存的修订。")
                     : (root.service.busy ? root.service.message : root.feedback || root.service.message)
                wrapMode: Text.Wrap
                maximumLineCount: 2
                color: root.closing ? Theme.danger : Theme.inkSoft
            }
            Tool { visible: root.closing; text: qsTranslate("MoRead", "继续编辑"); onClicked: root.closing=false }
            Tool {
                objectName: "copyDiscard"
                visible: root.closing
                text: qsTranslate("MoRead", "放弃修订")
                onClicked: root.close()
            }
        }
    }
}
