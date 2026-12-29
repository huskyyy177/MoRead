import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as Dialogs

Popup {
    id: root
    objectName: "documentResearch"
    required property var service
    readonly property var desk: service.research
    readonly property var summary: desk.overview
    readonly property var topics: desk.topics
    readonly property var documents: desk.documents
    readonly property bool combined: desk.combined
    readonly property int eligible: documents.filter(d=>d.eligible).length
    readonly property bool ready: !!summary.passages
    readonly property bool busy: desk.busy || service.busy
    readonly property bool narrow: width < 930
    readonly property bool pdf: service.report.format === "PDF"
    readonly property var nodes: topics.nodes || []
    readonly property var edges: topics.edges || []
    readonly property var references: topics.references || []
    readonly property var relations: topics.relations || []
    property int section: 0
    property int focusNode: 0
    property var chosen: []
    readonly property int flagged: desk.reviewCount
    onChosenChanged: if (approved) approved.checked = false
    property int readIndex: 0
    signal locate(int unit,int index)
    signal chooseAnother()
    parent: Overlay.overlay
    anchors.centerIn: Overlay.overlay
    width: parent ? Math.min(1260,parent.width-28) : 0
    height: parent ? Math.min(852,parent.height-26) : 0
    padding: 0
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    background: Rectangle { color: Theme.surface; radius: 17; border.color: Theme.line }
    Overlay.modal: Rectangle { color: "#98213129" }
    function letter(d) { return String.fromCharCode(65+(d || 0)) }
    function sourceName(d) {
        return letter(d) + "   " + ((documents[d || 0] || {}).name || "")
    }
    function location(n,d) {
        if (n === undefined) return ""
        const source = documents[d || 0] || ({pdf:pdf})
        return (combined ? letter(d) + " · " : "") +
            (source.pdf ? qsTranslate("MoRead", "第 %1 页") : qsTranslate("MoRead", "第 %1 节")).arg(n+1)
    }
    function go(d) {
        if (!d || d.page === undefined || busy) return
        if (d.document > 0) {
            passagePopup.select(d.document,d.id)
            return
        }
        close()
        locate(d.page,d.index)
    }
    onCombinedChanged: {
        chosen = []
        focusNode = 0
        if (approved) approved.checked = false
        if (question) question.clear()
        if (passagePopup) passagePopup.close()
    }
    function runSearch() {
        if (busy || !ready || !question.text.trim()) return
        chosen = []
        desk.search(question.text, ["hybrid","semantic","keyword"][method.currentIndex])
    }
    function toggle(i) {
        const next = chosen.slice()
        if (next.includes(i)) next.splice(next.indexOf(i),1)
        else if (next.length < 4) next.push(i)
        chosen = next
    }
    function status() {
        if (desk.task === "passages") return qsTranslate("MoRead", "正在对齐文本片段…")
        if (service.busy) return service.message
        if (desk.task === "prepare") return qsTranslate("MoRead", "正在整理筛选正文…")
        if (desk.task === "combine") return qsTranslate("MoRead", "正在关联各份材料的词语和文献…")
        if (desk.task === "search") return qsTranslate("MoRead", "正在本机建立索引并检索…")
        if (desk.task === "answer") return qsTranslate("MoRead", "Qwen 正在本机阅读所选资料…")
        if (desk.task === "translate") return qsTranslate("MoRead", "正在翻译筛选正文 · %1%").arg(desk.progress)
        return desk.message || (!ready ? service.message : "")
    }
    onOpened: {
        chosen = []
        section = 0
        focusNode = 0
        readIndex = 0
        method.currentIndex = desk.semanticAvailable ? 0 : 2
        question.text = desk.query
        question.forceActiveFocus()
    }
    onClosed: {
        review.close()
        evidencePopup.close()
        passagePopup.close()
        desk.stopSpeech()
        if (desk.busy) desk.cancel()
        question.clear()
        chosen = []
    }
    onSectionChanged: if (section !== 2) desk.stopSpeech()
    Connections {
        target: root.desk
        function onSpeechChanged() {
            if (root.desk.speaking && root.desk.spoken.id !== undefined) root.readIndex = root.desk.spoken.id
        }
    }
    Dialogs.FileDialog {
        id: bilingual
        title: qsTranslate("MoRead", "保存双语阅读副本")
        nameFilters: [parallelFormat.currentText + " (*." + defaultSuffix + ")"]
        defaultSuffix: parallelFormat.currentText.toLowerCase()
        fileMode: Dialogs.FileDialog.SaveFile
        onAccepted: root.desk.translate(String(selectedFile),direction.currentIndex === 1)
    }
    Dialogs.FileDialog {
        id: bibliography
        title: qsTranslate("MoRead", "保存词语与文献关系")
        nameFilters: ["JSON (*.json)"]
        defaultSuffix: "json"
        fileMode: Dialogs.FileDialog.SaveFile
        onAccepted: root.desk.saveReferences(String(selectedFile))
    }
    ResearchReview { id: review; host: root }
    component LabelText: Text {
        font { family: Theme.uiFont; pixelSize: 13 }
        textFormat: Text.PlainText
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        color: Theme.ink
        wrapMode: Text.Wrap
        lineHeight: 1.25
    }
    component Title: LabelText {
        color: Theme.accent
        font.weight: Font.DemiBold
        font.pixelSize: 16
    }
    component Caption: LabelText { color: "#6C655B"; font.pixelSize: 12 }
    component Action: PillButton { compact: true; primary: false; outline: true }
    component Rule: Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.line }
    component Tab: Button {
        property bool selected: false
        implicitHeight: 36
        implicitWidth: label.implicitWidth+26
        Layout.minimumWidth: 0
        Layout.fillWidth: root.narrow
        contentItem: Text {
            id: label
            text: parent.text
            elide: Text.ElideRight
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            color: parent.selected ? "white" : Theme.inkSoft
            font { family: Theme.uiFont; pixelSize: 13; weight: Font.DemiBold }
        }
        background: Rectangle {
            color: parent.selected ? Theme.accent : parent.hovered ? Theme.bgDeep : "transparent"
            border.color: Theme.gold; border.width: parent.visualFocus ? 2 : 0
            radius: 9
        }
    }
    component Jump: Action {
        required property var entry
        enabled: !root.busy
        text: root.location(entry.page,entry.document)
        icon: "file_text"
        onClicked: root.go(entry)
    }
    Popup {
        id: evidencePopup
        objectName: "researchEvidenceComparison"
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(1120, parent.width-54)
        readonly property bool brief: cards.every(item => item.text.length <= (width < 920 ? 80 : 135))
        height: Math.min(cards.length > 2 ? (brief ? 540 : 750) : (brief ? 320 : 550), parent.height-62)
        modal: true; focus: true; padding: 20
        closePolicy: Popup.CloseOnEscape
        background: Rectangle { radius: 14; color: Theme.surface; border.color: Theme.line }
        Overlay.modal: Rectangle { color: "#98213129" }
        readonly property var cards: root.chosen.map(i=>root.desk.results[i]).filter(item=>!!item)
        onCardsChanged: if (visible && cards.length<2) close()
        function measurements(text) {
            // Verbatim numeric expressions with explicit units only. A unit
            // match makes no assumption about time, comparability or intent.
            const terms = text.match(/[+−-]?(?:[0-9]+(?:[.,][0-9]+)?|\.[0-9]+)\s*(?:[%％‰]|摄氏度|毫米|厘米|千米|公里|米|毫克|千克|公斤|克|毫升|升|万元|元|小时|分钟|秒|(?:mm|cm|km|m|kg|mg|g|mL|L|°C|°F|ms|s|min|h)(?![A-Za-z]))/gi)
            return terms ? Array.from(new Set(terms)).slice(0,10).join("   ·   ") : ""
        }
        contentItem: ColumnLayout {
            spacing: 12
            RowLayout {
                Title { text: qsTranslate("MoRead", "证据对照") + "  ·  " + evidencePopup.cards.length }
                IconButton {
                    objectName: "closeEvidenceComparison"; icon: "x"; buttonSize: 32
                    tooltip: qsTranslate("MoRead", "关闭"); onClicked: evidencePopup.close()
                }
            }
            GridLayout {
                Layout.fillWidth: true; Layout.fillHeight: true
                Layout.minimumWidth: 0; Layout.minimumHeight: 0
                columns: 2; columnSpacing: 12; rowSpacing: 12
                Repeater {
                    model: evidencePopup.visible ? evidencePopup.cards : []
                    delegate: Rectangle {
                        id: card
                        required property var modelData
                        required property int index
                        Layout.fillHeight: true; Layout.fillWidth: true
                        Layout.minimumHeight: 0; Layout.minimumWidth: 0
                        Layout.preferredWidth: 1; Layout.preferredHeight: 1
                        radius: 11; color: Theme.surfaceAlt
                        ColumnLayout {
                            anchors.fill: parent; anchors.margins: 14; spacing: 10
                            RowLayout {
                                Layout.fillWidth: true
                                LabelText {
                                    text: root.sourceName(card.modelData.document)
                                    font.weight: Font.DemiBold; elide: Text.ElideMiddle
                                    wrapMode: Text.NoWrap
                                }
                                Action {
                                    objectName: "evidenceOrigin_" + card.index
                                    text: root.location(card.modelData.page,card.modelData.document)
                                    onClicked: { evidencePopup.close(); root.go(card.modelData) }
                                }
                            }
                            Caption {
                                visible: !!text
                                text: card.modelData.sectionTitle || ""
                                maximumLineCount: 2; elide: Text.ElideRight
                            }
                            ScrollView {
                                Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 0
                                contentWidth: availableWidth; clip: true
                                TextArea {
                                    text: card.modelData.text
                                    textFormat: TextEdit.PlainText; readOnly: true; selectByMouse: true
                                    padding: 4; wrapMode: TextEdit.Wrap
                                    color: Theme.ink
                                    font { family: Theme.uiFont; pixelSize: 15 }
                                    background: Item {}
                                }
                            }
                            LabelText {
                                objectName: "evidenceNumbers_" + card.index
                                visible: !!text; text: evidencePopup.measurements(card.modelData.text)
                                maximumLineCount: 2; elide: Text.ElideRight
                                font.weight: Font.DemiBold; color: Theme.accent
                            }
                        }
                    }
                }
            }
            Caption { text: qsTranslate("MoRead", "仅摘出部分带单位的数值。请按来源核对时间、单位和测量条件。") }
        }
    }
    Popup {
        id: passagePopup
        objectName: "researchSourceContext"
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        focus: true
        width: Math.min(root.width-30,670)
        height: Math.min(root.height-30,476)
        padding: 24
        property var entry: ({})
        function select(d,i) {
            entry=root.desk.context(d,i)
            if (!visible) open()
            contextScroll.contentY=0
        }
        onClosed: entry=({})
        background: Rectangle { radius:16; color:Theme.surface; border.color:Theme.line }
        Overlay.modal: Rectangle { color: "#76213129" }
        contentItem: ColumnLayout {
            spacing: 14
            RowLayout {
                Layout.fillWidth: true
                Title {
                    text: passagePopup.entry.text ? root.sourceName(passagePopup.entry.document)
                        : qsTranslate("MoRead", "原件发生变化，请重新打开后再检查")
                    wrapMode: Text.NoWrap
                    elide: Text.ElideMiddle
                }
                IconButton {
                    objectName: "researchContextClose"
                    buttonSize: 32; icon: "x"; tooltip: qsTranslate("MoRead", "关闭")
                    onClicked: passagePopup.close()
                }
            }
            Caption {
                text: qsTranslate("MoRead", "这里显示加入资料集时的筛选正文，仅在本次检查中保留。")
            }
            Rule {}
            Flickable {
                id: contextScroll
                Layout.fillWidth: true; Layout.fillHeight: true
                clip: true; boundsBehavior: Flickable.StopAtBounds
                contentWidth: width; contentHeight: contextBody.implicitHeight+8
                ScrollBar.vertical: ScrollBar {}
                LabelText {
                    id: contextBody
                    objectName: "researchContextBody"
                    width: parent.width-12
                    text: passagePopup.entry.text || ""
                    font.pixelSize: 17; lineHeight: 1.55
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Caption { text: root.location(passagePopup.entry.page,passagePopup.entry.document) }
                Action {
                    text: qsTranslate("MoRead", "上一段")
                    enabled: !!passagePopup.entry.previous
                    onClicked: passagePopup.select(passagePopup.entry.document,passagePopup.entry.id-1)
                }
                Action {
                    text: qsTranslate("MoRead", "下一段")
                    enabled: !!passagePopup.entry.next
                    onClicked: passagePopup.select(passagePopup.entry.document,passagePopup.entry.id+1)
                }
            }
        }
    }
    contentItem: ColumnLayout {
        spacing: 0
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 21; Layout.rightMargin: 14
            Layout.preferredHeight: 62; spacing: 11
            Icon { name: "book_open"; size: 23; color: Theme.accent }
            Title { text: qsTranslate("MoRead", "本地研读"); font.pixelSize: 18; Layout.fillWidth: false }
            LabelText { text: root.service.fileName; color: Theme.inkSoft; wrapMode: Text.NoWrap; elide: Text.ElideMiddle }
            Caption {
                Layout.fillWidth: false
                visible: root.ready && !root.narrow
                text: qsTranslate("MoRead", "%1 段正文 · 已隔离 %2 段").arg(root.summary.passages || 0).arg(root.service.report.quarantined || 0)
            }
            Action {
                visible: root.busy
                text: qsTranslate("MoRead", "取消")
                onClicked: root.service.busy ? root.service.cancel() : root.desk.cancel()
            }
            IconButton {
                objectName: "researchClose"
                buttonSize: 32; icon: "x"; tooltip: qsTranslate("MoRead", "关闭")
                onClicked: root.close()
            }
        }
        Rule {}
        RowLayout {
            Layout.fillWidth: true; Layout.leftMargin: 16; Layout.rightMargin: 16
            Layout.preferredHeight: 55; spacing: 6
            Repeater {
                model: [(library.lite ? qsTranslate("MoRead", "关键词检索") : qsTranslate("MoRead", "检索与问答")),qsTranslate("MoRead", "双语翻译"),
                        qsTranslate("MoRead", "朗读跟踪"),qsTranslate("MoRead", "词语关系"),qsTranslate("MoRead", "文献引用"),
                        qsTranslate("MoRead", "资料集") + (root.documents.length>1 ? " · "+root.documents.length : "")]
                Tab {
                    required property int index
                    required property string modelData
                    objectName: "researchSection_"+index
                    visible: !library.lite || index !== 1
                    text: modelData; selected: index === root.section
                    enabled: root.ready
                    onClicked: root.section = index
                }
            }
            Item { Layout.fillWidth: true; visible: !root.narrow }
            Caption {
                visible: !root.narrow; Layout.fillWidth: false
                color: root.combined ? Theme.accent : Theme.inkSoft
                text: root.combined && root.section !== 1 && root.section !== 2
                    ? qsTranslate("MoRead", "联合研读 · %1 份材料").arg(root.eligible)
                    : qsTranslate("MoRead", "仅使用本机筛选正文")
            }
        }
        Rule {}
        ProgressBar {
            Layout.fillWidth: true; visible: root.busy
            implicitHeight: 3; value: root.desk.progress/100
            indeterminate: root.service.busy || !root.desk.progress || root.desk.task === "answer"
        }
        Item {
            visible: !root.ready
            Layout.fillHeight: true; Layout.fillWidth: true
            Column {
                anchors.centerIn: parent
                width: Math.min(parent.width-64,520); spacing: 20
                BusyIndicator { anchors.horizontalCenter: parent.horizontalCenter; visible: running; running: root.busy }
                Title { width: parent.width; horizontalAlignment: Text.AlignHCenter; text: root.status() || qsTranslate("MoRead", "没有可供研读的筛选正文") }
            }
        }
        StackLayout {
            visible: root.ready
            Layout.fillHeight: true; Layout.fillWidth: true
            Layout.minimumHeight: 0
            currentIndex: root.section
            ColumnLayout {
                spacing: 0
                RowLayout {
                    Layout.fillWidth: true; Layout.margins: 16; spacing: 10
                    TextField {
                        id: question
                        objectName: "researchQuery"
                        Layout.fillWidth: true; Layout.minimumWidth: 60
                        implicitHeight: 40; font.family: Theme.uiFont; font.pixelSize: 14
                        maximumLength: 400
                        placeholderText: library.lite ? qsTranslate("MoRead", "请输入原文中的关键词")
                                                      : qsTranslate("MoRead", "输入问题或关键词，先查找原文依据")
                        selectByMouse: true
                        enabled: !root.busy
                        onTextEdited: approved.checked = false
                        onAccepted: root.runSearch()
                    }
                    ComboBox {
                        id: method
                        visible: !library.lite
                        enabled: root.desk.semanticAvailable && !root.busy
                        Layout.preferredWidth: root.narrow ? 116 : 152
                        model: [qsTranslate("MoRead", "混合检索"),qsTranslate("MoRead", "语义检索"),qsTranslate("MoRead", "关键词")]
                    }
                    PillButton {
                        objectName: "researchSearch"
                        text: qsTranslate("MoRead", "检索")
                        compact: true; icon: "search"
                        enabled: root.ready && !root.busy && !!question.text.trim()
                        onClicked: root.runSearch()
                    }
                }
                Rule {}
                RowLayout {
                    Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 0
                    spacing: 0
                    ColumnLayout {
                        Layout.fillHeight: true; Layout.fillWidth: true; Layout.preferredWidth: 1
                        Layout.minimumWidth: 0; Layout.margins: 16; spacing: 10
                        RowLayout {
                            Layout.fillWidth: true
                            Title { text: qsTranslate("MoRead", "原文依据 · %1").arg(root.desk.results.length) }
                            Action {
                                objectName: "compareEvidence"
                                visible: root.chosen.length>0
                                enabled: root.chosen.length>1 && !root.busy
                                text: qsTranslate("MoRead", "证据对照") + "  " + root.chosen.length + "/4"
                                onClicked: evidencePopup.open()
                            }
                        }
                        Caption { text: library.lite ? qsTranslate("MoRead", "勾选 2 到 4 段可并排核对出处和数值。")
                                                   : qsTranslate("MoRead", "勾选 2 到 4 段可并排对照，也可用所选片段进行本机问答。") }
                        ListView {
                            id: matches
                            Layout.fillHeight: true; Layout.fillWidth: true
                            clip: true; spacing: 8; boundsBehavior: Flickable.StopAtBounds
                            ScrollBar.vertical: ScrollBar {}
                            model: root.desk.results
                            delegate: Rectangle {
                                id: record
                                required property int index
                                required property var modelData
                                readonly property bool chosen: root.chosen.includes(index)
                                width: matches.width-11; height: contents.implicitHeight+22
                                color: chosen ? Theme.accentSoft : Theme.surfaceAlt
                                border.width: 1; border.color: chosen ? Theme.accent : Theme.line
                                radius: 10
                                ColumnLayout {
                                    id: contents
                                    anchors { top: parent.top; left: parent.left; right: parent.right; margins: 12 }
                                    spacing: 6
                                    RowLayout {
                                        Layout.fillWidth: true
                                        CheckBox {
                                            objectName: "researchEvidence_"+record.index
                                            text: record.chosen ? qsTranslate("MoRead", "已选 %1").arg(root.chosen.indexOf(record.index)+1)
                                                : qsTranslate("MoRead", "选用")
                                            checked: record.chosen
                                            enabled: !root.busy && (record.chosen || root.chosen.length<4)
                                            onClicked: root.toggle(record.index)
                                        }
                                        Item { Layout.fillWidth: true }
                                        Jump { entry: record.modelData; objectName: "researchLocate_"+record.index }
                                    }
                                    Caption { visible: !!text; text: record.modelData.sectionTitle || ""; color: Theme.accent; font.weight: Font.DemiBold }
                                    Caption {
                                        visible: root.combined
                                        text: root.sourceName(record.modelData.document)
                                        elide: Text.ElideMiddle; wrapMode: Text.NoWrap
                                    }
                                    LabelText { text: record.modelData.text; font.pixelSize: 14; lineHeight: 1.35 }
                                    Caption {
                                        text: [record.modelData.similarity ? "E5  "+record.modelData.similarity.toFixed(3) : "",
                                               record.modelData.lexical ? "BM25  "+record.modelData.lexical.toFixed(2) : ""].filter(Boolean).join("     ·     ")
                                    }
                                }
                            }
                            Caption {
                                visible: !matches.count; width: parent.width; anchors.centerIn: parent
                                horizontalAlignment: Text.AlignHCenter
                                text: !root.desk.query ? (library.lite ? qsTranslate("MoRead", "请输入原文中的关键词") : qsTranslate("MoRead", "试试用另一种语言查找同义表达")) : root.status()
                            }
                        }
                    }
                    Rectangle { visible: !library.lite; Layout.fillHeight: true; implicitWidth: 1; color: Theme.line }
                    ColumnLayout {
                        visible: !library.lite
                        Layout.fillHeight: true; Layout.fillWidth: true; Layout.preferredWidth: 1
                        Layout.minimumWidth: 0; Layout.margins: 18; spacing: 12
                        ColumnLayout {
                            Layout.fillWidth: true
                            visible: root.flagged > 0 && root.desk.answerAvailable
                            spacing: 4
                            Caption {
                                text: qsTranslate("MoRead", "查到 %1 条疑似指令或画面风险。已隔离命中的正文，请先核对勾选的资料。").arg(root.flagged)
                                color: Theme.danger
                            }
                            CheckBox {
                                id: approved
                                objectName: "researchApproveEvidence"
                                enabled: !root.busy && root.chosen.length > 0
                                text: qsTranslate("MoRead", "已核对本次问答资料")
                                font { family: Theme.uiFont; pixelSize: 13 }
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            Title { text: qsTranslate("MoRead", "本机问答") }
                            PillButton {
                                objectName: "researchAsk"
                                compact: true
                                text: qsTranslate("MoRead", "用所选资料回答")
                                enabled: root.desk.answerAvailable && !root.busy && root.chosen.length > 0 &&
                                         (!root.flagged || approved.checked) &&
                                         question.text.trim().replace(/\s+/g," ") === root.desk.query
                                onClicked: {
                                    const reviewed = approved.checked
                                    approved.checked = false
                                    root.desk.ask(root.chosen, reviewed)
                                }
                            }
                        }
                        Caption {
                            text: root.desk.answerAvailable
                                ? qsTranslate("MoRead", "Qwen2.5 · 0.5B 仅接收问题和已勾选的片段。模型可能答错或引用错误，请核对依据。")
                                : qsTranslate("MoRead", "本机问答需要完整的模型组件和支持 AVX2 的 CPU。")
                        }
                        Flickable {
                            Layout.fillWidth: true; Layout.fillHeight: true
                            clip: true; boundsBehavior: Flickable.StopAtBounds
                            contentHeight: answerBox.implicitHeight+10; contentWidth: width
                            ScrollBar.vertical: ScrollBar {}
                            ColumnLayout {
                                id: answerBox
                                width: parent.width-12; spacing: 12
                                LabelText {
                                    visible: !!text && !!root.desk.sources.length
                                    font.weight: Font.DemiBold
                                    text: root.desk.query
                                }
                                Rectangle {
                                    Layout.fillWidth: true; color: Theme.accentSoft; radius: 12
                                    implicitHeight: answerText.implicitHeight+36
                                    LabelText {
                                        id: answerText
                                        objectName: "researchAnswer"
                                        anchors { top: parent.top; left: parent.left; right: parent.right; margins: 18 }
                                        font.pixelSize: 15; lineHeight: 1.55
                                        text: root.desk.answer || (root.desk.task === "answer" ? root.status()
                                            : qsTranslate("MoRead", "检索后请先核对原文。未勾选的片段不会送入问答模型。"))
                                    }
                                }
                                Repeater {
                                    model: root.desk.sources
                                    ColumnLayout {
                                        required property int index
                                        required property var modelData
                                        Layout.fillWidth: true; spacing: 6
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Title { text: "["+(parent.parent.index+1)+"]"; font.pixelSize: 14 }
                                            Jump { entry: parent.parent.modelData }
                                        }
                                        Caption {
                                            visible: root.combined
                                            text: root.sourceName(parent.modelData.document)
                                            elide: Text.ElideMiddle; wrapMode: Text.NoWrap
                                        }
                                        LabelText { text: parent.modelData.text; color: Theme.inkSoft }
                                        Rule {}
                                    }
                                }
                            }
                        }
                    }
                }
            }
            Flickable {
                contentWidth: width; contentHeight: Math.max(height,translations.implicitHeight+48)
                clip: true; boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}
                ColumnLayout {
                    id: translations
                    anchors.centerIn: parent
                    width: Math.min(640,parent.width-60); spacing: 18
                    Title { text: qsTranslate("MoRead", "生成双语阅读副本"); font.pixelSize: 23 }
                    LabelText {
                        lineHeight: 1.5
                        text: qsTranslate("MoRead", "本机 OPUS-MT 将按顺序处理 %1 段筛选正文。HTML 左右对照，EPUB 和 DOCX 按段上下对照，保留章节和标题层级。长文档可随时取消。").arg(root.summary.passages || 0)
                    }
                    RowLayout {
                        Layout.fillWidth: true; spacing: 12
                        ComboBox {
                            id: direction
                            Layout.fillWidth: true
                            enabled: !root.busy
                            model: [qsTranslate("MoRead", "英文 → 简体中文"),qsTranslate("MoRead", "中文 → 英语")]
                        }
                        ComboBox {
                            id: parallelFormat
                            objectName: "researchParallelFormat"
                            Layout.preferredWidth: 104
                            enabled: !root.busy
                            model: root.desk.bookExportAvailable ? ["HTML","EPUB","DOCX"] : ["HTML"]
                            Accessible.name: qsTranslate("MoRead", "双语副本格式")
                        }
                        PillButton {
                            text: qsTranslate("MoRead", "导出双语副本")
                            objectName: "researchBilingual"
                            icon: "upload"
                            enabled: root.desk.translationAvailable && !root.busy
                            onClicked: bilingual.open()
                        }
                    }
                    Caption {
                        text: root.desk.translationAvailable
                            ? qsTranslate("MoRead", "省略隐藏、敏感和疑似指令片段。表格、图片及原书的复杂排版不会保留。请核对数字、专名和术语。")
                            : qsTranslate("MoRead", "缺少本机模型，请使用带 translation 目录的完整安装包")
                    }
                    Rule {}
                    LabelText { text: root.ready ? (root.desk.passage(0).text || "").slice(0,350) : ""; color: Theme.inkSoft; lineHeight: 1.45 }
                    Caption { text: qsTranslate("MoRead", "首段预览 · 仅在翻译完成后写入所选文件") }
                }
            }
            ColumnLayout {
                spacing: 0
                RowLayout {
                    Layout.fillWidth: true; Layout.margins: 15; spacing: 8
                    IconButton {
                        icon: "chevron_left"; buttonSize: 30; enabled: root.readIndex>0 && !root.desk.speaking
                        tooltip: qsTranslate("MoRead", "上一段")
                        onClicked: --root.readIndex
                    }
                    SpinBox {
                        id: paragraphNumber
                        from: 1; to: Math.max(1,root.summary.passages || 0)
                        editable: true; enabled: !root.desk.speaking
                        value: root.readIndex+1
                        onValueModified: root.readIndex = value-1
                    }
                    Caption { Layout.fillWidth: false; text: "/ " + (root.summary.passages || 0) }
                    IconButton {
                        icon: "chevron_right"; buttonSize: 30; enabled: root.readIndex+1 < (root.summary.passages || 0) && !root.desk.speaking
                        tooltip: qsTranslate("MoRead", "下一段")
                        onClicked: ++root.readIndex
                    }
                    Item { Layout.fillWidth: true }
                    Caption { Layout.fillWidth: false; text: qsTranslate("MoRead", "语速") }
                    SpinBox { id: speed; from: -5; to: 5; value: 0; enabled: !root.desk.speaking; Layout.preferredWidth: 94 }
                    PillButton {
                        compact: true
                        objectName: "researchSpeak"
                        text: root.desk.speaking ? (root.desk.paused ? qsTranslate("MoRead", "继续") : qsTranslate("MoRead", "暂停"))
                            : qsTranslate("MoRead", "开始朗读")
                        enabled: root.desk.speechAvailable && root.ready
                        onClicked: root.desk.speaking ? root.desk.pauseSpeech() : root.desk.speak(root.readIndex,speed.value)
                    }
                    Action { text: qsTranslate("MoRead", "停止"); visible: root.desk.speaking; onClicked: root.desk.stopSpeech() }
                }
                Rule {}
                Flickable {
                    Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 0
                    clip: true; boundsBehavior: Flickable.StopAtBounds
                    contentWidth: width; contentHeight: narration.implicitHeight+45
                    ScrollBar.vertical: ScrollBar {}
                    ColumnLayout {
                        id: narration
                        readonly property var segment: root.desk.speaking ? root.desk.spoken :
                            (root.ready ? root.desk.passage(root.readIndex) : ({}))
                        width: Math.min(780,parent.width-70); anchors.horizontalCenter: parent.horizontalCenter
                        y: 22; spacing: 14
                        RowLayout {
                            Layout.fillWidth: true
                            Title { text: qsTranslate("MoRead", "第 %1 段").arg(root.readIndex+1) }
                            Jump { entry: narration.segment }
                        }
                        TextEdit {
                            id: voiceLine
                            objectName: "speechText"
                            Layout.fillWidth: true; Layout.minimumWidth: 0
                            textFormat: TextEdit.PlainText; readOnly: true
                            wrapMode: TextEdit.Wrap; persistentSelection: true
                            font.family: Theme.uiFont; font.pixelSize: 22
                            color: Theme.ink; selectionColor: "#F3D78C"; selectedTextColor: Theme.ink
                            text: narration.segment.text || ""
                            Connections {
                                target: root.desk
                                function onSpeechChanged() {
                                    const state = root.desk.spoken
                                    if (state.end > state.start) {
                                        voiceLine.select(state.start,state.end)
                                        const area = voiceLine.positionToRectangle(state.start)
                                        const holder = voiceLine.parent.parent.parent
                                        if (holder && area) holder.contentY = Math.max(0, Math.min(holder.contentHeight-holder.height,area.y-holder.height/3))
                                    } else voiceLine.deselect()
                                }
                            }
                        }
                        Rule {}
                        Caption {
                            text: qsTranslate("MoRead", "使用 Windows 默认语音，跟踪当前段落。支持词边界事件的语音还会标出正在朗读的词。切换工具或关闭后停止。")
                        }
                    }
                }
            }
            Item {
                id: networkRow
                Rectangle {
                    id: network
                    height: networkRow.height; width: Math.round(networkRow.width*.59)
                    color: Theme.surfaceAlt; clip: true
                    function at(i) {
                        const angle = 2*Math.PI*i/Math.max(1,root.nodes.length)-Math.PI/2
                        return Qt.point(width/2+Math.max(0,width/2-86)*Math.cos(angle),
                                        height/2+Math.max(0,height/2-49)*Math.sin(angle))
                    }
                    Canvas {
                        id: lines
                        anchors.fill: parent
                        onWidthChanged: requestPaint()
                        onHeightChanged: requestPaint()
                        onVisibleChanged: if (visible) requestPaint()
                        Connections {
                            target: root
                            function onFocusNodeChanged() { lines.requestPaint() }
                            function onEdgesChanged() { lines.requestPaint() }
                            function onSectionChanged() { if (root.section === 3) lines.requestPaint() }
                        }
                        onPaint: {
                            const ctx = getContext("2d")
                            ctx.reset()
                            ctx.clearRect(0,0,width,height)
                            for (const edge of root.edges) {
                                const focus = edge.a === root.focusNode || edge.b === root.focusNode
                                const a = network.at(edge.a), b = network.at(edge.b)
                                ctx.beginPath()
                                ctx.moveTo(a.x,a.y)
                                ctx.lineTo(b.x,b.y)
                                ctx.strokeStyle = focus ? "#77A792" : "#E2DCD0"
                                ctx.lineWidth = focus ? Math.min(5,1+Math.log(edge.count)) : 0.7
                                ctx.stroke()
                            }
                        }
                    }
                    Repeater {
                        model: root.nodes
                        Button {
                            required property var modelData
                            required property int index
                            property bool selected: root.focusNode === index
                            x: network.at(index).x-width/2; y: network.at(index).y-height/2
                            width: Math.min(128,label.implicitWidth+22); height: 33
                            objectName: "researchNode_"+index
                            contentItem: Text {
                                id: label
                                textFormat: Text.PlainText
                                text: parent.modelData.name
                                elide: Text.ElideRight; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                                color: parent.selected ? "white" : Theme.accent
                                font { family: Theme.uiFont; weight: Font.DemiBold; pixelSize: 13 }
                            }
                            background: Rectangle {
                                radius: height/2
                                border.color: Theme.accent
                                color: parent.selected ? Theme.accent : parent.hovered ? Theme.accentSoft : Theme.surface
                            }
                            onClicked: root.focusNode=index
                        }
                    }
                }
                ColumnLayout {
                    readonly property var node: root.nodes[root.focusNode] || ({})
                    id: detail
                    anchors { top: parent.top; bottom: parent.bottom; left: network.right; right: parent.right; margins: root.narrow ? 13 : 22 }
                    spacing: 12
                    Title { text: qsTranslate("MoRead", "词语共现图") }
                    Caption { text: qsTranslate("MoRead", "从筛选正文选取最多 14 个高频词或中文双字组合。连线只代表同段出现，不能证明事实关系。") }
                    Rule {}
                    Title { text: detail.node.name || qsTranslate("MoRead", "未找到可用词语") }
                    Caption { text: qsTranslate("MoRead", "出现于 %1 个片段").arg(detail.node.count || 0) +
                         (root.combined ? "  ·  "+qsTranslate("MoRead", "%1 份材料").arg(detail.node.documents || 0) : "") }
                    RowLayout {
                        visible: !!detail.node.name
                        Jump { entry: detail.node }
                        Action {
                            text: qsTranslate("MoRead", "查找")
                            enabled: !root.busy
                            onClicked: { root.section=0; question.text=detail.node.name; method.currentIndex=2; root.runSearch() }
                        }
                    }
                    ListView {
                        id: neighbours
                        Layout.fillWidth: true; Layout.fillHeight: true
                        clip: true; boundsBehavior: Flickable.StopAtBounds
                        model: root.edges.filter(e=>e.a===root.focusNode || e.b===root.focusNode).sort((a,b)=>b.count-a.count)
                        ScrollBar.vertical: ScrollBar {}
                        delegate: Button {
                            required property var modelData
                            readonly property int other: modelData.a===root.focusNode ? modelData.b : modelData.a
                            width: Math.max(0,neighbours.width-9); height: 37
                            background: Rectangle { radius: 6; color: parent.hovered ? Theme.accentSoft : Theme.surface }
                            contentItem: RowLayout {
                                LabelText { text: (root.nodes[parent.parent.other] || {}).name || ""; maximumLineCount: 1; elide: Text.ElideRight }
                                Caption { Layout.fillWidth: false; text: "× "+parent.parent.modelData.count }
                            }
                            onClicked: root.focusNode=other
                        }
                    }
                }
            }
            ColumnLayout {
                spacing: 0
                RowLayout {
                    Layout.fillWidth: true; Layout.margins: 18
                    ColumnLayout {
                        Layout.fillWidth: true; spacing: 4
                        Title { text: qsTranslate("MoRead", "参考文献候选 · %1").arg(root.references.length) }
                        Caption { text: qsTranslate("MoRead", "根据编号、作者年份和 DOI 推断。导出的 JSON 含引用原文和词语关系，请核实后分享。") }
                        Caption {
                            visible: !!root.topics.limited; color: Theme.danger
                            text: qsTranslate("MoRead", "部分文献或引用位置超出显示上限。")
                        }
                    }
                    Action {
                        enabled: root.ready && !root.busy
                        text: qsTranslate("MoRead", "保存关系 JSON")
                        onClicked: bibliography.open()
                    }
                }
                Rule {}
                ListView {
                    id: citations
                    Layout.fillWidth: true; Layout.fillHeight: true; Layout.margins: 16
                    spacing: 10; clip: true; boundsBehavior: Flickable.StopAtBounds
                    model: root.references
                    ScrollBar.vertical: ScrollBar {}
                    delegate: Rectangle {
                        id: citation
                        required property var modelData
                        width: citations.width-12; height: citationBox.implicitHeight+28
                        radius: 10; color: Theme.surfaceAlt
                        ColumnLayout {
                            id: citationBox
                            anchors { top: parent.top; left: parent.left; right: parent.right; margins: 14 }
                            spacing: 9
                            RowLayout {
                                Layout.fillWidth: true
                                Title { text: citation.modelData.doi ? "DOI   "+citation.modelData.doi
                                    : citation.modelData.number ? "["+citation.modelData.number+"]" : citation.modelData.authorYear || ""
                                    font.pixelSize: 14 }
                                Jump { entry: citation.modelData }
                            }
                            Caption { visible: root.combined; text: root.sourceName(citation.modelData.document) }
                            Caption {
                                visible: !!citation.modelData.ambiguous; color: Theme.danger
                                text: qsTranslate("MoRead", "编号或作者年份重复，未按重复的标识关联正文。")
                            }
                            LabelText { text: citation.modelData.text }
                            Flow {
                                visible: !!(citation.modelData.links || []).length
                                Layout.fillWidth: true; spacing: 6
                                Repeater {
                                    model: citation.modelData.links || []
                                    Action {
                                        required property var modelData
                                        text: qsTranslate("MoRead", "引用位置 · %1").arg(root.location(modelData.page,modelData.document))
                                        enabled: !root.busy
                                        onClicked: root.go(modelData)
                                    }
                                }
                            }
                        }
                    }
                    Caption {
                        visible: !citations.count; anchors.centerIn: parent
                        width: parent.width; horizontalAlignment: Text.AlignHCenter
                        text: qsTranslate("MoRead", "没有找到可识别的参考文献。")
                    }
                }
            }
            ColumnLayout {
                spacing: 0
                RowLayout {
                    Layout.fillWidth: true; Layout.margins: 18; spacing: 10
                    ColumnLayout {
                        Layout.fillWidth: true; spacing: 5
                        Title { text: qsTranslate("MoRead", "本次检查的资料集") }
                        Caption {
                            text: qsTranslate("MoRead", "可保留 7 份筛选正文，与当前文件一起检索。关闭文档检查后清空。")
                        }
                    }
                    Action {
                        objectName: "researchKeepNext"
                        text: qsTranslate("MoRead", "保留并选择下一份")
                        enabled: !root.busy && root.documents.length<=7
                        onClicked: {
                            if (!root.desk.keepCurrent(true)) return
                            root.close()
                            root.chooseAnother()
                        }
                    }
                    PillButton {
                        objectName: "researchCombine"
                        text: root.combined ? qsTranslate("MoRead", "仅当前文档") : qsTranslate("MoRead", "联合研读")
                        enabled: !root.busy && root.eligible>1
                        compact: true
                        onClicked: { root.chosen=[]; root.desk.combine(!root.combined) }
                    }
                }
                Rule {}
                GridLayout {
                    Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 0
                    Layout.margins: 18; columns: root.narrow ? 1 : 2
                    columnSpacing: 24; rowSpacing: 15
                    ColumnLayout {
                        Layout.fillWidth: true; Layout.fillHeight: true
                        Layout.preferredWidth: 5; Layout.preferredHeight: 5
                        Layout.minimumWidth: 0; Layout.minimumHeight: 0
                        spacing: 10
                        Title { text: qsTranslate("MoRead", "材料与筛选范围") }
                        ListView {
                            id: volumes
                            Layout.fillWidth: true; Layout.fillHeight: true
                            clip: true; spacing: 9; boundsBehavior: Flickable.StopAtBounds
                            model: root.documents
                            ScrollBar.vertical: ScrollBar {}
                            delegate: Rectangle {
                                id: volume
                                required property int index
                                required property var modelData
                                width: volumes.width-11; height: volumeInfo.implicitHeight+24
                                radius: 10
                                color: index===0 ? Theme.accentSoft : Theme.surfaceAlt
                                border.color: Theme.line
                                RowLayout {
                                    id: volumeInfo
                                    anchors { top: parent.top; left: parent.left; right: parent.right; margins: 12 }
                                    spacing: 12
                                    Rectangle {
                                        implicitHeight: 32; implicitWidth: 32; radius: 16
                                        color: volume.modelData.eligible ? Theme.accent : Theme.inkSoft
                                        Text { anchors.centerIn: parent; text: root.letter(volume.index); font.pixelSize: 15; color: "white" }
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true; Layout.minimumWidth: 0; spacing: 5
                                        LabelText {
                                            text: volume.modelData.name
                                            elide: Text.ElideMiddle; wrapMode: Text.NoWrap; font.weight: Font.DemiBold
                                        }
                                        Caption {
                                            text: (volume.index===0 ? qsTranslate("MoRead", "当前文档") + "   ·   " : "") +
                                                qsTranslate("MoRead", "%1 段").arg(volume.modelData.passages) + "   ·   " +
                                                (volume.modelData.strict ? qsTranslate("MoRead", "仅 OCR 印证") : qsTranslate("MoRead", "筛选正文"))
                                        }
                                        Caption {
                                            visible: !!text; color: Theme.danger
                                            text: !volume.modelData.valid ? qsTranslate("MoRead", "原件已改变，请移除后重新检查")
                                                : !volume.modelData.eligible ? qsTranslate("MoRead", "未启用 OCR 印证，已从联合研读中排除")
                                                : volume.modelData.review ? (library.lite ? qsTranslate("MoRead", "已提示 %1 项风险，请核对依据") : qsTranslate("MoRead", "已提示 %1 项风险，问答前需确认依据")).arg(volume.modelData.review) : ""
                                        }
                                    }
                                    Action {
                                        objectName: "researchKeep_"+volume.index
                                        text: volume.index===0 ? (root.desk.kept ? qsTranslate("MoRead", "取消保留") : qsTranslate("MoRead", "保留本份"))
                                            : qsTranslate("MoRead", "移除")
                                        enabled: !root.busy
                                        onClicked: {
                                            if (volume.index===0) root.desk.keepCurrent(!root.desk.kept)
                                            else { root.chosen=[]; root.desk.forgetDocument(volume.index) }
                                        }
                                    }
                                }
                            }
                        }
                        Caption {
                            text: (library.lite ? qsTranslate("MoRead", "联合范围适用于检索、词语与文献。朗读使用当前文档。") : qsTranslate("MoRead", "联合范围适用于检索、问答、词语和文献。翻译与朗读始终使用当前文档。"))
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true; Layout.fillHeight: true
                        Layout.preferredWidth: 5; Layout.preferredHeight: 5
                        Layout.minimumWidth: 0; Layout.minimumHeight: 0
                        spacing: 10
                        RowLayout {
                            Layout.fillWidth: true
                            Title {
                                text: qsTranslate("MoRead", "文献关联 · %1").arg(root.relations.length)
                                wrapMode: Text.NoWrap; elide: Text.ElideRight
                            }
                            Action {
                                objectName: "researchCompare"
                                visible: root.combined
                                enabled: !root.busy
                                text: qsTranslate("MoRead", "正文对照")
                                onClicked: review.present(false)
                            }
                            Action {
                                objectName: "researchGraph"
                                visible: root.combined
                                enabled: !root.busy
                                text: qsTranslate("MoRead", "关系图")
                                onClicked: review.present(true)
                            }
                            Action {
                                visible: root.combined
                                objectName: "researchCombinedSearch"
                                enabled: !root.busy
                                text: qsTranslate("MoRead", "去检索")
                                onClicked: { root.section=0; question.forceActiveFocus() }
                            }
                        }
                        ListView {
                            id: links
                            Layout.fillWidth: true; Layout.fillHeight: true
                            clip: true; spacing: 9; boundsBehavior: Flickable.StopAtBounds
                            model: root.relations
                            ScrollBar.vertical: ScrollBar {}
                            delegate: Rectangle {
                                id: relation
                                required property int index
                                required property var modelData
                                width: links.width-11; height: linkInfo.implicitHeight+26; radius:10
                                color: Theme.surfaceAlt; border.color: Theme.line
                                ColumnLayout {
                                    id: linkInfo
                                    anchors { top: parent.top; left: parent.left; right: parent.right; margins: 13 }
                                    spacing: 9
                                    Title {
                                        text: (relation.modelData.kind==="cites" ? qsTranslate("MoRead", "%1 可能引用了 %2") :
                                              qsTranslate("MoRead", "%1 和 %2 引用了同一文献"))
                                              .arg(root.letter(relation.modelData.from.document)).arg(root.letter(relation.modelData.to.document))
                                        font.pixelSize: 15
                                    }
                                    LabelText { text: "DOI   " + relation.modelData.doi }
                                    RowLayout {
                                        Layout.fillWidth: true; spacing: 10
                                        Jump { entry: relation.modelData.from; objectName: "researchFrom_"+relation.index }
                                        Jump { entry: relation.modelData.to; objectName: "researchTo_"+relation.index }
                                        Item { Layout.fillWidth: true }
                                    }
                                }
                            }
                            Caption {
                                anchors.centerIn: parent
                                width: Math.max(1,parent.width-34)
                                visible: !links.count
                                horizontalAlignment: Text.AlignHCenter
                                text: root.combined ? qsTranslate("MoRead", "没有找到可匹配的 DOI。仍可搜索各份材料的正文。")
                                    : root.eligible>1 ? qsTranslate("MoRead", "点「联合研读」以查找各份文献之间的联系。")
                                    : qsTranslate("MoRead", "保留当前材料，选择下一份文件并完成检查，再到这里联合研读。")
                            }
                        }
                        Caption {
                            text: qsTranslate("MoRead", "根据文首 DOI 声明及参考文献推断，未经外部数据库核实。点两处位置可查看依据。")
                        }
                    }
                }
            }
        }
        Rule {}
        Caption {
            Layout.margins: 13; Layout.leftMargin: 19
            maximumLineCount: 2; elide: Text.ElideMiddle
            text: root.status() || qsTranslate("MoRead", "筛选规则可能漏检。请核对原文和引用编号，模型输出仅供参考。")
        }
    }
}
