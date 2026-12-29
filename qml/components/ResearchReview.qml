import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as Dialogs

Popup {
    id: review
    required property var host
    readonly property var desk: host.desk
    readonly property var documents: host.documents.filter(d => d.eligible)
    readonly property var comparison: desk.comparison
    readonly property var counts: comparison.counts || ({})
    readonly property bool compared: comparison.schema === 1 &&
        comparison.original === first.currentValue && comparison.revision === second.currentValue
    readonly property bool compact: width < 930
    property bool graph: false
    property int focusDoc: -1
    property bool byTerm: false
    property string chosenTerm: ""
    readonly property var terms: host.nodes.filter(n => n.documents > 1 &&
        (focusDoc < 0 || n.sources.some(s => s.document === focusDoc)))
    readonly property var term: byTerm ? (terms.find(n => n.name === chosenTerm) || terms[0] || null) : null
    readonly property var evidence: host.relations.filter(r => focusDoc < 0 ||
        r.from.document === focusDoc || r.to.document === focusDoc)
    parent: Overlay.overlay
    anchors.centerIn: Overlay.overlay
    width: Math.min(1170, parent.width - 38)
    height: Math.min(790, parent.height - 42)
    modal: true
    focus: true
    padding: 18
    closePolicy: Popup.CloseOnEscape
    background: Rectangle { color: Theme.surface; radius: 16; border.color: Theme.line }
    Overlay.modal: Rectangle { color: "#98132620" }

    function present(asGraph) {
        graph = asGraph
        focusDoc = -1
        chosenTerm = ""
        byTerm = !host.relations.length && terms.length > 0
        kind.currentIndex = 0
        first.currentIndex = 0
        second.currentIndex = 1
        open()
        if (graph) paths.requestPaint()
        else if (!compared) compare()
    }
    function compare() {
        if (first.currentIndex >= 0 && second.currentIndex >= 0 && first.currentIndex !== second.currentIndex)
            desk.comparePassages(first.currentValue,second.currentValue)
    }
    function locate(entry) {
        if (!entry || entry.page === undefined || desk.busy) return
        close()
        host.go(entry)
    }
    function caption(kind) {
        return kind === "added" ? qsTranslate("MoRead", "新增") :
            kind === "removed" ? qsTranslate("MoRead", "删除") : qsTranslate("MoRead", "修改")
    }
    onClosed: if (desk.task === "passages") desk.cancel()
    onEvidenceChanged: if (visible && graph && paths) paths.requestPaint()
    onTermChanged: if (visible && graph && paths) paths.requestPaint()
    onByTermChanged: if (visible && graph && paths) paths.requestPaint()
    Connections {
        target: review.desk
        function onResultsChanged() { if (!review.desk.combined && review.visible) review.close() }
    }
    Dialogs.FileDialog {
        id: save
        fileMode: Dialogs.FileDialog.SaveFile
        nameFilters: ["JSON (*.json)"]
        defaultSuffix: "json"
        title: qsTranslate("MoRead", "保存对照位置与统计")
        onAccepted: review.desk.saveComparison(String(selectedFile))
    }
    component LabelText: Text {
        font { family: Theme.uiFont; pixelSize: 13 }
        textFormat: Text.PlainText
        color: Theme.ink
        elide: Text.ElideRight
        Layout.minimumWidth: 0
    }
    component Jump: PillButton {
        required property var entry
        visible: entry.page !== undefined
        enabled: !review.desk.busy
        text: review.host.location(entry.page,entry.document)
        compact: true; primary: false; outline: true
        onClicked: review.locate(entry)
    }
    component Source: ComboBox {
        Layout.fillWidth: true; Layout.minimumWidth: 0; Layout.preferredWidth: 1
        model: review.documents.map(d => ({label:review.host.sourceName(d.document),value:d.document}))
        textRole: "label"; valueRole: "value"
        enabled: !review.desk.busy
        implicitHeight: 36
        font { family: Theme.uiFont; pixelSize: 13 }
        ToolTip.visible: hovered
        ToolTip.text: displayText
    }
    component Extract: Rectangle {
        required property var entry
        property color tint: Theme.bgDeep
        Layout.fillWidth: true; Layout.fillHeight: true; Layout.preferredWidth: 1; Layout.minimumWidth: 0
        implicitHeight: inside.implicitHeight+24
        radius: 9; color: entry.text ? tint : Theme.bgDeep
        ColumnLayout {
            id: inside
            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 12 }
            spacing: 7
            Jump { entry: inside.parent.entry }
            LabelText {
                Layout.fillWidth: true
                lineHeight: 1.32
                wrapMode: Text.Wrap
                text: inside.parent.entry.text || "—"
            }
        }
    }

    contentItem: ColumnLayout {
        spacing: 12
        RowLayout {
            Layout.fillWidth: true; spacing: 12
            Icon { name: review.graph ? "book_marked" : "columns_2"; size: 22; color: Theme.accent }
            LabelText {
                font.pixelSize: 18; font.weight: Font.DemiBold
                text: review.graph ? qsTranslate("MoRead", "文献关系图") : qsTranslate("MoRead", "正文对照")
            }
            LabelText {
                Layout.fillWidth: true
                color: Theme.muted
                text: review.graph ? (review.byTerm ? qsTranslate("MoRead", "%1 个共同词语").arg(review.terms.length)
                   : qsTranslate("MoRead", "%1 份材料 · %2 条关联").arg(review.documents.length).arg(review.host.relations.length))
                                   : qsTranslate("MoRead", "只比较两份材料的筛选正文")
            }
            RowLayout {
                visible: review.graph
                spacing: 6
                PillButton {
                    compact: true; primary: !review.byTerm; outline: review.byTerm
                    text: qsTranslate("MoRead", "引用关系")
                    onClicked: review.byTerm=false
                }
                PillButton {
                    objectName: "termGraph"
                    compact: true; primary: review.byTerm; outline: !review.byTerm
                    text: qsTranslate("MoRead", "共同词语")
                    onClicked: review.byTerm=true
                }
            }
            PillButton {
                visible: !review.graph
                primary: false; outline: true; compact: true
                enabled: review.compared && !review.desk.busy
                text: qsTranslate("MoRead", "导出位置与统计")
                onClicked: save.open()
            }
            IconButton {
                objectName: review.graph ? "closeReferenceGraph" : "closePassageDiff"
                icon: "x"; buttonSize: 32; tooltip: qsTranslate("MoRead", "关闭")
                onClicked: review.close()
            }
        }
        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.line }
        ColumnLayout {
            visible: !review.graph
            Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 0
            spacing: 12
            RowLayout {
                Layout.fillWidth: true; spacing: 10
                Source { id: first; Accessible.name: qsTranslate("MoRead", "原件") }
                Icon { name: "arrow_right"; size: 18; color: Theme.inkSoft }
                Source { id: second; Accessible.name: qsTranslate("MoRead", "对照件") }
                PillButton {
                    compact: true
                    enabled: first.currentIndex !== second.currentIndex && !review.desk.busy
                    text: qsTranslate("MoRead", "比较")
                    onClicked: review.compare()
                }
            }
            RowLayout {
                visible: review.compared
                Layout.fillWidth: true; spacing: 16
                Repeater {
                    model: ["changed","added","removed","same"]
                    LabelText {
                        required property string modelData
                        color: modelData === "removed" ? Theme.danger : modelData === "added" ? Theme.accent : Theme.inkSoft
                        text: (modelData === "same" ? qsTranslate("MoRead", "相同") : review.caption(modelData)) +
                            "  " + (review.counts[modelData] || 0)
                        font.weight: Font.DemiBold
                    }
                }
                Item { Layout.fillWidth: true }
                ComboBox {
                    id: kind
                    Layout.preferredWidth: 146
                    model: [qsTranslate("MoRead", "全部差异"),review.caption("changed"),review.caption("added"),review.caption("removed")]
                }
            }
            ListView {
                id: rows
                objectName: "passageDiffRows"
                Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 0
                clip: true; spacing: 12; boundsBehavior: Flickable.StopAtBounds
                model: review.compared ? review.comparison.rows.filter(r => !kind.currentIndex || r.kind === ["","changed","added","removed"][kind.currentIndex]) : []
                ScrollBar.vertical: ScrollBar {}
                LabelText {
                    anchors.centerIn: parent
                    visible: !rows.count
                    text: review.desk.busy ? qsTranslate("MoRead", "正在对齐文本片段…") : review.compared ?
                          qsTranslate("MoRead", "当前范围未见差异") : qsTranslate("MoRead", "选择不同的材料后点「比较」")
                }
                delegate: RowLayout {
                    required property var modelData
                    width: rows.width-14; spacing: 9
                    LabelText {
                        Layout.preferredWidth: Theme.english ? 72 : 40
                        text: review.caption(modelData.kind)
                        color: modelData.kind === "removed" ? Theme.danger : Theme.inkSoft
                    }
                    Extract { entry: modelData.left; tint: "#fff0e8" }
                    Extract { entry: modelData.right; tint: "#e9f5ef" }
                }
            }
            LabelText {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                font.pixelSize: 12; color: Theme.inkSoft
                text: (!review.compared && review.desk.message) || ((review.comparison.limited ? qsTranslate("MoRead", "仅列前 2,000 项，统计覆盖全部片段。") : "") +
                    (review.counts.approximate ? qsTranslate("MoRead", "长段落按顺序近似配对。") : "") +
                    (review.compared && !review.counts.same ? qsTranslate("MoRead", "未找到完全相同的片段。") : "") +
                    qsTranslate("MoRead", "按原文顺序配对，差异需人工核对。点击页码或节号查看原文。导出时省略正文和文件名。"))
            }
            LabelText {
                visible: review.compared && !!review.desk.message
                text: review.desk.message
                color: Theme.inkSoft; font.pixelSize: 12
                Layout.fillWidth: true
            }
        }
        RowLayout {
            visible: review.graph
            Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 0
            spacing: 14
            Rectangle {
                Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 0
                Layout.minimumWidth: 0; Layout.preferredWidth: review.compact ? 310 : 530
                radius: 12; color: Theme.surfaceAlt
                Item {
                    id: graphArea
                    anchors { fill: parent; topMargin: 16; bottomMargin: 42; leftMargin: 6; rightMargin: 6 }
                    function at(doc) {
                        const count = Math.max(1,review.documents.length)
                        const i = review.documents.findIndex(d=>d.document === doc)
                        const angle = 2*Math.PI*i/count + (count === 2 ? Math.PI : -Math.PI/2)
                        return Qt.point(width/2 + Math.cos(angle)*(width/2-56),height/2 + Math.sin(angle)*(height/2-45))
                    }
                    Canvas {
                        id: paths
                        anchors.fill: parent
                        onWidthChanged: requestPaint()
                        onHeightChanged: requestPaint()
                        onPaint: {
                            const ctx = getContext("2d")
                            ctx.clearRect(0,0,width,height)
                            if (review.byTerm) {
                                if (!review.term) return
                                ctx.strokeStyle = Theme.accent
                                for (const source of review.term.sources) {
                                    const p = graphArea.at(source.document)
                                    ctx.lineWidth = Math.min(5, 1 + Math.log2(1+source.count))
                                    ctx.beginPath()
                                    ctx.moveTo(p.x,p.y)
                                    ctx.lineTo(width/2,height/2)
                                    ctx.stroke()
                                }
                                return
                            }
                            const seen = new Set()
                            for (const r of review.evidence) {
                                const from = r.from.document, to = r.to.document
                                const key = r.kind + "-" + from + "-" + to
                                if (seen.has(key)) continue
                                seen.add(key)
                                const a = graphArea.at(from), b = graphArea.at(to)
                                const len = Math.hypot(b.x-a.x,b.y-a.y)
                                if (len < 1) continue
                                const dx=(b.x-a.x)/len, dy=(b.y-a.y)/len, isCitation = r.kind === "cites"
                                const offset = isCitation ? 7 : 0
                                const x=a.x-dy*offset, y=a.y+dx*offset
                                ctx.strokeStyle = isCitation ? Theme.accent : "#BD7839"
                                ctx.lineWidth=2
                                ctx.beginPath()
                                if (isCitation) {
                                    const endX=x+dx*(len-29),endY=y+dy*(len-29)
                                    ctx.moveTo(x,y);ctx.lineTo(endX,endY)
                                    ctx.moveTo(endX-dx*10-dy*5,endY-dy*10+dx*5)
                                    ctx.lineTo(endX,endY)
                                    ctx.lineTo(endX-dx*10+dy*5,endY-dy*10-dx*5)
                                } else for (let t=0;t<len;t+=11) {
                                    ctx.moveTo(x+dx*t,y+dy*t);ctx.lineTo(x+dx*(t+6),y+dy*(t+6))
                                }
                                ctx.stroke()
                            }
                        }
                    }
                    Repeater {
                        model: review.graph && review.term && review.documents.length === 2 && graphArea.height >= 330
                               ? review.term.sources : []
                        Rectangle {
                            id: excerpt
                            required property var modelData
                            required property int index
                            readonly property var entry: modelData.document === 0
                                ? review.desk.passage(modelData.id) : review.desk.context(modelData.document, modelData.id)
                            width: graphArea.width - 32
                            height: Math.min(graphArea.height/2 - 62, excerptColumn.implicitHeight + 26)
                            visible: !!entry.text
                            x: 16
                            y: (index ? graphArea.height * 0.75 + 30 : graphArea.height * 0.25 - 30) - height / 2
                            radius: 10
                            color: Theme.surface
                            ColumnLayout {
                                id: excerptColumn
                                anchors.fill: parent
                                anchors.margins: 12
                                spacing: 6
                                RowLayout {
                                    Layout.fillWidth: true
                                    Jump { entry: excerpt.modelData }
                                    LabelText {
                                        text: review.host.documents[excerpt.modelData.document].name
                                        Layout.fillWidth: true
                                        color: Theme.inkSoft
                                        elide: Text.ElideMiddle
                                    }
                                }
                                LabelText {
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    Layout.minimumHeight: 0
                                    lineHeight: 1.35
                                    wrapMode: Text.Wrap
                                    text: {
                                        const raw = excerpt.entry.text || ""
                                        const word = review.term ? review.term.name : ""
                                        const at = raw.toLowerCase().indexOf(word.toLowerCase())
                                        return at > 38 ? "…" + raw.slice(at - 32) : raw
                                    }
                                }
                            }
                        }
                    }
                    Rectangle {
                        visible: review.byTerm && !!review.term
                        anchors.centerIn: parent
                        width: Math.max(64,Math.min(graphArea.width-180,termTitle.implicitWidth+40))
                        height: 55; radius: 14; color: Theme.accent
                        LabelText {
                            id: termTitle
                            anchors.centerIn: parent
                            width: parent.width-20
                            horizontalAlignment: Text.AlignHCenter
                            text: review.term ? review.term.name : ""
                            font.weight: Font.DemiBold; font.pixelSize: 16; color: "white"
                        }
                    }
                    Repeater {
                        model: review.documents
                        AbstractButton {
                            id: node
                            required property var modelData
                            readonly property var pos: graphArea.at(modelData.document)
                            readonly property bool marked: review.focusDoc === modelData.document
                            objectName: "referenceNode_" + modelData.document
                            x: pos.x-width/2; y: pos.y-height/2
                            width: 50; height: 50
                            text: review.host.letter(modelData.document)
                            Accessible.name: review.host.sourceName(modelData.document)
                            Accessible.checked: marked
                            hoverEnabled: true
                            onClicked: review.focusDoc = marked ? -1 : modelData.document
                            ToolTip.visible: hovered || visualFocus
                            ToolTip.text: modelData.name
                            background: Rectangle {
                                radius: 25; color: node.marked ? Theme.accent : Theme.surface
                                border.color: node.visualFocus ? Theme.gold : Theme.accent
                                border.width: node.hovered || node.visualFocus ? 3 : 1
                            }
                            contentItem: Text {
                                horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                                text: node.text; color: node.marked ? "white" : Theme.accent
                                font { family: Theme.uiFont; pixelSize: 18; weight: Font.Bold }
                            }
                            LabelText {
                                anchors.horizontalCenter: parent.horizontalCenter; anchors.top: parent.bottom; anchors.topMargin: 4
                                width: 100; horizontalAlignment: Text.AlignHCenter
                                text: node.modelData.name; font.pixelSize: 11; elide: Text.ElideMiddle
                            }
                        }
                    }
                }
                LabelText {
                    anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 12 }
                    width: parent.width-16
                    horizontalAlignment: Text.AlignHCenter
                    color: Theme.inkSoft; font.pixelSize: 12
                    text: review.byTerm ? qsTranslate("MoRead", "连线越粗，含该词的片段越多") : qsTranslate("MoRead", "→ 可能引用     ┄ 共同参考文献")
                }
            }
            ColumnLayout {
                Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 0
                Layout.preferredWidth: review.compact ? 315 : 395
                LabelText {
                    Layout.fillWidth: true; font.pixelSize: 15; font.weight: Font.DemiBold
                    text: review.focusDoc<0 ? qsTranslate("MoRead", "全部关联") : review.host.sourceName(review.focusDoc)
                }
                ListView {
                    id: evidenceList
                    objectName: "graphEvidence"
                    visible: !review.byTerm
                    Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 0
                    clip: true; spacing: 8; model: review.evidence
                    ScrollBar.vertical: ScrollBar {}
                    delegate: Rectangle {
                        id: pair
                        required property var modelData
                        width: evidenceList.width-10; height: details.implicitHeight+22
                        color: Theme.surfaceAlt; radius: 10
                        ColumnLayout {
                            id: details
                            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 11 }
                            LabelText {
                                Layout.fillWidth: true
                                text: (pair.modelData.kind === "cites" ? qsTranslate("MoRead", "%1 可能引用了 %2") :
                                       qsTranslate("MoRead", "%1 和 %2 引用了同一文献"))
                                       .arg(review.host.letter(pair.modelData.from.document)).arg(review.host.letter(pair.modelData.to.document))
                                font.weight: Font.DemiBold
                                color: pair.modelData.kind === "cites" ? Theme.accent : "#905321"
                            }
                            LabelText { Layout.fillWidth: true; wrapMode: Text.Wrap; text: "DOI   "+pair.modelData.doi }
                            LabelText {
                                Layout.fillWidth: true; wrapMode: Text.Wrap
                                color: Theme.inkSoft; font.pixelSize: 12
                                readonly property var refs: review.host.references.filter(r=>r.doi===pair.modelData.doi &&
                                    (r.document===pair.modelData.from.document || r.document===pair.modelData.to.document))
                                text: refs.map(r=>review.host.letter(r.document)+"   "+r.text).join("\n")
                                visible: !!text
                            }
                            RowLayout {
                                Jump { entry: pair.modelData.from }
                                Jump { entry: pair.modelData.to }
                            }
                        }
                    }
                    LabelText {
                        visible: !evidenceList.count; anchors.centerIn: parent
                        width: parent.width-30; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
                        text: qsTranslate("MoRead", "没有找到可匹配的 DOI。仍可搜索各份材料的正文。")
                    }
                }
                ListView {
                    id: sharedTerms
                    objectName: "sharedTerms"
                    visible: review.byTerm
                    Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 0
                    clip: true; spacing: 6; model: review.terms
                    ScrollBar.vertical: ScrollBar {}
                    delegate: Rectangle {
                        id: termRow
                        required property var modelData
                        required property int index
                        readonly property bool selected: !!review.term && review.term.name === modelData.name
                        width: sharedTerms.width-12; height: termBody.implicitHeight + 20
                        color: selected ? Theme.accentSoft : Theme.surfaceAlt
                        radius: 9
                        ColumnLayout {
                            id: termBody
                            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 10 }
                            RowLayout {
                                Layout.fillWidth: true
                                PillButton {
                                    objectName: "termChoice_" + termRow.index
                                    compact: true; primary: termRow.selected; outline: !termRow.selected
                                    text: termRow.modelData.name
                                    onClicked: review.chosenTerm = termRow.modelData.name
                                }
                                LabelText {
                                    Layout.fillWidth: true
                                    text: qsTranslate("MoRead", "%1 份材料 · %2 段").arg(termRow.modelData.documents).arg(termRow.modelData.count)
                                    color: Theme.inkSoft
                                }
                            }
                            Repeater {
                                model: termRow.selected ? termRow.modelData.sources : []
                                RowLayout {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    Jump { entry: modelData; objectName: "termLocation_" + modelData.document }
                                    LabelText {
                                        Layout.fillWidth: true; elide: Text.ElideMiddle
                                        text: review.host.documents[modelData.document] ? review.host.documents[modelData.document].name : ""
                                    }
                                    LabelText { text: qsTranslate("MoRead", "%1 段").arg(modelData.count) }
                                }
                            }
                        }
                    }
                    LabelText {
                        visible: !sharedTerms.count; anchors.centerIn: parent
                        width: parent.width-30; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
                        text: qsTranslate("MoRead", "当前材料没有共同的高频词语")
                    }
                }
                LabelText {
                    Layout.fillWidth: true; color: Theme.inkSoft; wrapMode: Text.Wrap; font.pixelSize: 12
                    text: review.byTerm ? qsTranslate("MoRead", "从高频词中筛出多份材料都有的词。点击位置查看各自首次出现的片段。")
                                        : qsTranslate("MoRead", "点节点筛选关联，再点一次显示全部。连线依据 DOI 匹配推断，请核对两处原文。")
                }
            }
        }
    }
}
