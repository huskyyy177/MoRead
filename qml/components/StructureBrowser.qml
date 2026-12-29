import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import MoRead 1.0

Popup {
    id: root
    signal locate(var entry)
    property var entries: []
    property var pinned: null
    property string message: ""
    property bool searching: false
    readonly property var current: entries[results.currentIndex] || null
    readonly property bool compareTables: !!pinned && !!current && current.kind === "table" && pinned.kind === "table"
    readonly property bool compareFormulas: !!pinned && !!current && current.kind === "formula" && pinned.kind === "formula"
    property bool plain: false
    readonly property bool narrow: width < 950
    modal: true; focus: true; padding: 18
    parent: Overlay.overlay
    anchors.centerIn: Overlay.overlay
    width: Math.min(1220,parent.width-34)
    height: Math.min(800,parent.height-36)
    closePolicy: Popup.CloseOnEscape
    background: Rectangle { radius: 16; color: Theme.surface; border.color: Theme.line }
    Overlay.modal: Rectangle { color: "#7C11241F" }

    function search() {
        delay.stop()
        if (!visible) return
        searching = true
        message = ""
        library.requestStructures(filter.text, ["","table","formula"][kind.currentIndex])
    }
    function jump(item) {
        if (!library.structureCurrent(item)) {
            message = qsTranslate("MoRead", "结果已失效，请重新搜索。")
            return
        }
        const target = Object.assign({},item,{type:"structure"})
        close()
        locate(target)
    }
    function describe(entry) {
        if (!entry) return ""
        return (entry.fromWord ? "DOCX" : entry.kind === "formula" ? "LaTeX" : qsTranslate("MoRead", "表格")) +
               "   ·   " + entry.location + "   ·   " + (entry.block+1)
    }
    onOpened: {
        filter.forceActiveFocus()
        search()
    }
    onClosed: {
        delay.stop()
        library.cancelStructures()
        entries = []
        pinned = null
        plain = false
        filter.clear()
        kind.currentIndex = 0
    }
    Timer { id: delay; interval: 210; onTriggered: root.search() }
    Connections {
        target: library
        function onStructuresReady(result) {
            if (!root.visible) return
            root.entries = result.entries || []
            results.currentIndex = root.entries.length ? 0 : -1
            results.positionViewAtBeginning()
            root.searching = false
            root.message = result.error || (result.limited ? qsTranslate("MoRead", "只展示部分结果，请缩小搜索范围。") : "")
        }
    }
    component LabelText: Text {
        color: Theme.ink; textFormat: Text.PlainText
        font { family: Theme.uiFont; pixelSize: 13 }
        elide: Text.ElideRight
        Layout.fillWidth: true; Layout.minimumWidth: 0
    }
    component Entry: Rectangle {
        id: card
        required property var entry
        readonly property bool table: !!entry && entry.kind === "table"
        readonly property var peer: fixed ? root.current : root.pinned
        readonly property int changes: cells.changedCells
        property bool fixed: false
        Layout.fillHeight: true; Layout.fillWidth: true
        Layout.minimumHeight: 0; Layout.minimumWidth: 0
        Layout.preferredWidth: 1; Layout.preferredHeight: 1
        visible: entry !== null
        color: fixed ? Theme.accentSoft : Theme.surfaceAlt; radius: 10
        ColumnLayout {
            anchors.fill: parent; anchors.margins: 12
            spacing: 8
            RowLayout {
                Layout.fillWidth: true
                ColumnLayout {
                    Layout.minimumWidth: 0; Layout.fillWidth: true
                    LabelText { text: card.entry ? card.entry.title : ""; font.weight: Font.DemiBold; elide: Text.ElideMiddle }
                    LabelText { text: root.describe(card.entry); color: Theme.inkSoft; font.pixelSize: 12 }
                }
                PillButton {
                    objectName: card.fixed ? "unpinStructure" : "pinStructure"
                    text: card.fixed ? qsTranslate("MoRead", "取消固定") : qsTranslate("MoRead", "固定对照")
                    compact: true; primary: false; outline: true
                    onClicked: {
                        root.pinned = card.fixed ? null : card.entry
                        if (!card.fixed && root.entries.length > 1)
                            results.currentIndex = (results.currentIndex + 1) % root.entries.length
                    }
                }
                IconButton {
                    objectName: card.fixed ? "openPinnedStructure" : "openStructure"
                    buttonSize: 30; icon: "external_link"; tooltip: qsTranslate("MoRead", "定位原文")
                    onClicked: root.jump(card.entry)
                }
            }
            TableView {
                id: grid
                objectName: card.fixed ? "pinnedGrid" : "resultGrid"
                visible: card.table && !root.plain
                Layout.fillWidth: true; Layout.fillHeight: true
                Layout.minimumWidth: 0; Layout.minimumHeight: 0
                clip: true
                rowSpacing: 1; columnSpacing: 1
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.horizontal: ScrollBar {}
                ScrollBar.vertical: ScrollBar {}
                columnWidthProvider: column => Math.max(105, Math.floor((width - 12)/Math.max(1,columns))-1)
                rowHeightProvider: row => 37
                onWidthChanged: if (visible && columns) Qt.callLater(grid.forceLayout)
                model: TablePreview {
                    id: cells
                    body: card.table ? card.entry.body : ""
                    compare: root.compareTables && card.peer ? card.peer.body : ""
                }
                delegate: Rectangle {
                    id: cell
                    required property int row
                    required property string display
                    required property bool differs
                    required property string opposite
                    implicitWidth: 116; implicitHeight: 37
                    color: differs ? (card.fixed ? "#ffe6cf" : "#ceebdf") : row % 2 ? "#f7f6f1" : Theme.surface
                    LabelText {
                        anchors.fill: parent
                        anchors.leftMargin: 10; anchors.rightMargin: 8
                        verticalAlignment: Text.AlignVCenter
                        text: cell.display
                        font.weight: cell.differs ? Font.DemiBold : Font.Normal
                        color: cell.differs ? "#242e2b" : Theme.ink
                    }
                    HoverHandler { id: over }
                    ToolTip.visible: over.hovered && (!!display || differs)
                    ToolTip.text: (display || "—") + (differs ? "\n↔  " + (opposite || "—") : "")
                    ToolTip.delay: 300
                }
            }
            ScrollView {
                visible: !card.table || root.plain
                Layout.fillWidth: true; Layout.fillHeight: true
                Layout.minimumWidth: 0; Layout.minimumHeight: 0
                clip: true
                TextArea {
                    text: card.entry ? card.entry.body : ""
                    textFormat: TextEdit.PlainText
                    padding: 10; readOnly: true; selectByMouse: true
                    font { family: "Consolas"; pixelSize: 15 }
                    wrapMode: card.entry && card.entry.kind === "formula" ? TextEdit.Wrap : TextEdit.NoWrap
                    color: Theme.ink
                    background: Rectangle { color: Theme.surface; radius: 8; border.color: Theme.line }
                }
            }
            LabelText {
                visible: card.entry && card.entry.corrected
                text: qsTranslate("MoRead", "本页文字有过校正，提取结果需单独核对。")
                font.pixelSize: 12; color: Theme.danger
            }
            ListView {
                Layout.fillWidth: true; Layout.preferredHeight: Math.min(82,contentHeight)
                Layout.minimumHeight: 0
                visible: count > 0
                model: card.entry ? card.entry.stats : []
                clip: true; boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}
                delegate: LabelText {
                    required property var modelData
                    width: parent.width-12; height: implicitHeight+6
                    wrapMode: Text.Wrap; color: Theme.inkSoft; font.pixelSize: 12
                    text: qsTranslate("MoRead", "第 %1 列 · %2 个数值 · 均值 %3 · 范围 %4 至 %5")
                        .arg(modelData.column).arg(modelData.count).arg(Number(modelData.mean.toPrecision(7)))
                        .arg(modelData.min).arg(modelData.max)
                }
            }
        }
    }
    contentItem: ColumnLayout {
        spacing: 12
        RowLayout {
            spacing: 12
            LabelText {
                text: library.lite ? qsTranslate("MoRead", "Word 表格") : qsTranslate("MoRead", "表格与公式")
                color: Theme.accent
                font.pixelSize: 18; font.weight: Font.DemiBold
            }
            ComboBox {
                id: kind
                visible: !library.lite
                Layout.preferredWidth: 130
                model: [qsTranslate("MoRead", "全部类型"),qsTranslate("MoRead", "表格"),"LaTeX"]
                onActivated: root.search()
            }
            TextField {
                id: filter
                objectName: "structureQuery"
                Layout.fillWidth: true; Layout.preferredWidth: 330; Layout.minimumWidth: 160
                maximumLength: 256; selectByMouse: true
                placeholderText: library.lite ? qsTranslate("MoRead", "搜索单元格") : qsTranslate("MoRead", "搜索单元格或 LaTeX")
                onAccepted: root.search()
                onTextEdited: { library.cancelStructures(); delay.restart() }
                Keys.onUpPressed: results.decrementCurrentIndex()
                Keys.onDownPressed: results.incrementCurrentIndex()
            }
            PillButton {
                objectName: "switchGrid"
                visible: (!!root.current && root.current.kind === "table") || (!!root.pinned && root.pinned.kind === "table")
                compact: true; primary: false; outline: true
                text: root.plain ? qsTranslate("MoRead", "表格") : qsTranslate("MoRead", "原文")
                onClicked: root.plain = !root.plain
            }
            IconButton {
                icon: "x"; buttonSize: 32; objectName: "closeStructures"
                tooltip: qsTranslate("MoRead", "关闭")
                onClicked: root.close()
            }
        }
        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.line }
        RowLayout {
            Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 0
            ListView {
                id: results
                Layout.fillHeight: true; Layout.preferredWidth: root.narrow ? 197 : 258
                clip: true; spacing: 6; model: root.entries
                ScrollBar.vertical: ScrollBar {}
                delegate: AbstractButton {
                    id: match
                    required property int index
                    required property var modelData
                    width: results.width-9; height: 83
                    padding: 10; hoverEnabled: true
                    Accessible.name: modelData.title+" "+root.describe(modelData)
                    background: Rectangle {
                        radius: 8
                        color: match.index === results.currentIndex ? Theme.accentSoft : match.hovered ? Theme.bgDeep : Theme.surfaceAlt
                    }
                    contentItem: ColumnLayout {
                        LabelText { text: match.modelData.title; font.weight: Font.DemiBold }
                        LabelText { text: root.describe(match.modelData); color: Theme.accent; font.pixelSize: 12 }
                        LabelText { text: match.modelData.body.slice(0,80).replace(/\s+/g," "); color: Theme.inkSoft; font.pixelSize: 12 }
                    }
                    onClicked: results.currentIndex=index
                }
            }
            GridLayout {
                Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumWidth: 0; Layout.minimumHeight: 0
                columns: root.narrow ? 1 : 2
                Entry { objectName: "pinnedStructure"; entry: root.pinned; fixed: true }
                Entry { id: currentEntry; entry: root.current }
                LabelText {
                    visible: !root.current
                    Layout.alignment: Qt.AlignVCenter
                    horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
                    text: root.searching ? qsTranslate("MoRead", "搜索中…") : library.lite
                          ? qsTranslate("MoRead", "未找到匹配的表格。请导入含普通表格的 DOCX。")
                          : qsTranslate("MoRead", "未找到匹配项。可导入带表格的 DOCX，或为扫描页启用版面分析和结构提取后重新识别。")
                }
            }
        }
        LabelText {
            wrapMode: Text.Wrap; color: Theme.inkSoft; font.pixelSize: 12
            text: root.message || (root.compareTables
                ? qsTranslate("MoRead", "按行列位置对照，有 %1 个单元格的文字不同。空白与缺失视为相同，插入行列会影响结果。").arg(currentEntry.changes)
                : root.compareFormulas
                    ? (root.pinned.body.replace(/\s/g,"") === root.current.body.replace(/\s/g,"")
                       ? qsTranslate("MoRead", "忽略空白后，两段 LaTeX 相同。")
                       : qsTranslate("MoRead", "两段 LaTeX 写法不同，数学含义需人工核对。"))
                    : qsTranslate("MoRead", "共 %1 项。按列统计纯数值，不换算单位或百分比。").arg(root.entries.length)
                      + (library.lite ? "" : qsTranslate("MoRead", "公式搜索区分大小写。")))
        }
    }
}
