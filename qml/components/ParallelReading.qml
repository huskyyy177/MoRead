import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import QtCore

Popup {
    id: root
    required property var host
    readonly property var left: host.split ? host.leftTab.engine : null
    readonly property var right: host.split ? host.rightTab.engine : null
    readonly property bool reverse: !!left && !!right && left.bookId > right.bookId
    readonly property string storageKey: {
        if (!left || !right || left.bookId === right.bookId || !left.bookId || !right.bookId) return ""
        const a = encodeURIComponent(reverse ? right.bookId : left.bookId)
        const b = encodeURIComponent(reverse ? left.bookId : right.bookId)
        return a.length + "_" + a + "_" + b
    }
    property bool byContent: false
    property var markers: []
    property string issue: ""
    property bool moving: false
    objectName: "parallelReading"
    anchors.centerIn: Overlay.overlay
    width: Math.min(640, Overlay.overlay.width - 44)
    height: Math.min(580, Overlay.overlay.height - 44)
    padding: 20
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    background: Rectangle { radius: 16; color: Theme.surface; border.color: Theme.line }
    Overlay.modal: Rectangle { color: "#661A1208" }

    Settings { id: settings; category: "parallelReading" }
    onStorageKeyChanged: {
        issue = ""
        byContent = false
        markers = []
        if (!storageKey) return
        try {
            const saved = JSON.parse(settings.value(storageKey, "{}"))
            byContent = !!saved.byContent
            if (Array.isArray(saved.points)) markers = saved.points
        } catch (e) { issue = qsTranslate("MoRead", "无法读取之前的对照位置。") }
    }
    onOpened: {
        issue = ""
        way.currentIndex = byContent ? 1 : 0
    }

    function current() {
        const a = left.parallelPosition(true), b = right.parallelPosition(true)
        return reverse ? [b,a] : [a,b]
    }
    function persist() {
        if (!storageKey) return
        settings.setValue(storageKey, JSON.stringify({byContent:byContent, points:markers}))
    }
    function setWay(byText) {
        byContent = byText
        host.pageOffset = right.parallelPosition(false) - left.parallelPosition(false)
        persist()
    }
    function mark() {
        if (!storageKey) return
        const at = current()
        const points = markers.slice()
        const label = (engine) => engine.currentChapterTitle + " · " + qsTranslate("MoRead", "第 %1 页").arg(engine.currentPage + 1)
        const labels = reverse ? [label(right), label(left)] : [label(left), label(right)]
        let i = points.findIndex(p => p.x >= at[0] - 1e-8)
        if (i === -1) i = points.length
        if ((i > 0 && points[i-1].y >= at[1] - 1e-8) ||
                (i < points.length && (points[i].y <= at[1] + 1e-8 || Math.abs(points[i].x - at[0]) < 1e-8))) {
            issue = qsTranslate("MoRead", "两本书的位置都要按阅读顺序前进。要更改已有对照，请先移除该行。")
            return
        }
        points.splice(i, 0, {x:at[0], y:at[1], labels:labels})
        markers = points
        way.currentIndex = 1
        setWay(true)
        markList.positionViewAtIndex(i, ListView.Contain)
        issue = qsTranslate("MoRead", "已记住这组位置。继续独立翻页可添加下一组。")
        host.paired = false
    }
    function removeAt(index) {
        const points = markers.slice()
        points.splice(index, 1)
        markers = points
        issue = ""
        persist()
    }
    function jump(point) {
        moving = true
        left.followParallel(reverse ? point.y : point.x, true)
        right.followParallel(reverse ? point.x : point.y, true)
        moving = false
        close()
    }
    function translate(value, fromFirst) {
        let start = 0, targetStart = 0
        for (let i = 0; i <= markers.length; ++i) {
            const p = i < markers.length ? markers[i] : {x:1, y:1}
            const end = fromFirst ? p.x : p.y
            const targetEnd = fromFirst ? p.y : p.x
            if (value <= end) {
                if (end === start) return targetEnd
                return targetStart + (value-start)/(end-start)*(targetEnd-targetStart)
            }
            start = end
            targetStart = targetEnd
        }
        return 1
    }
    function follow(fromLeft) {
        if (moving || !left || !right) return
        const source = fromLeft ? left : right, target = fromLeft ? right : left
        moving = true
        const position = source.parallelPosition(byContent)
        target.followParallel(byContent ? translate(position, fromLeft !== reverse)
                                       : position + (fromLeft ? host.pageOffset : -host.pageOffset), byContent)
        moving = false
    }

    component LabelLine: Text {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        textFormat: Text.PlainText
        color: Theme.inkSoft
        font { family: Theme.uiFont; pixelSize: 13 }
        elide: Text.ElideRight
    }
    contentItem: ColumnLayout {
        spacing: 10
        RowLayout {
            LabelLine {
                text: qsTranslate("MoRead", "双语与分屏对照")
                font { family: Theme.displayFont; pixelSize: 19; weight: Font.DemiBold }
                color: Theme.ink
            }
            IconButton { icon: "x"; buttonSize: 30; tooltip: qsTranslate("MoRead", "关闭"); onClicked: root.close() }
        }
        RowLayout {
            Layout.fillWidth: true
            LabelLine { text: qsTranslate("MoRead", "联动方式"); Layout.fillWidth: false }
            ComboBox {
                id: way
                objectName: "parallelMode"
                model: [qsTranslate("MoRead", "保持当前页差"), qsTranslate("MoRead", "按正文位置与对照点")]
                Accessible.name: qsTranslate("MoRead", "联动方式")
                Layout.preferredWidth: 204
                onActivated: root.setWay(currentIndex === 1)
            }
            Item { Layout.fillWidth: true }
            PillButton {
                objectName: "pinParallel"
                compact: true
                outline: true
                primary: false
                icon: "bookmark"
                text: qsTranslate("MoRead", "记住当前对照")
                enabled: !!root.storageKey && !!root.left && !!root.right && root.left.totalPages > 0 && root.right.totalPages > 0
                onClicked: root.mark()
            }
        }
        LabelLine {
            wrapMode: Text.Wrap
            text: way.currentIndex === 0
                  ? qsTranslate("MoRead", "适合页数相近的版本。左右独立翻到对应页面，再启用联动。")
                  : qsTranslate("MoRead", "适合原文与译本。对照点之间按相对位置联动。重排书按章节和原文位置计算，固定版式按页计算。")
        }
        LabelLine {
            visible: !!root.issue
            text: root.issue
            color: Theme.accent
            wrapMode: Text.Wrap
        }
        RowLayout {
            LabelLine { color: Theme.ink; font.weight: Font.DemiBold; text: root.left ? qsTranslate("MoRead", "左 · ") + root.left.title : "" }
            LabelLine { color: Theme.ink; font.weight: Font.DemiBold; text: root.right ? qsTranslate("MoRead", "右 · ") + root.right.title : "" }
            Item { Layout.preferredWidth: 104 }
        }
        ListView {
            id: markList
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 5
            model: root.markers
            ScrollBar.vertical: ScrollBar {}
            boundsBehavior: Flickable.StopAtBounds
            delegate: Rectangle {
                required property var modelData
                required property int index
                width: markList.width - 12
                height: 50
                color: Theme.bg
                radius: 8
                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 7
                    LabelLine { text: modelData.labels[root.reverse ? 1 : 0]; Layout.preferredWidth: 1 }
                    LabelLine { text: modelData.labels[root.reverse ? 0 : 1]; Layout.preferredWidth: 1 }
                    PillButton { compact: true; text: qsTranslate("MoRead", "跳转"); onClicked: root.jump(modelData) }
                    IconButton { icon: "trash"; danger: true; tooltip: qsTranslate("MoRead", "移除此对照点"); buttonSize: 30; onClicked: root.removeAt(index) }
                }
            }
            LabelLine {
                anchors.centerIn: parent
                width: parent.width - 48
                visible: !markList.count
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                lineHeight: 1.5
                text: qsTranslate("MoRead", "可以用两本书相同的章节开头建立对照。\n暂停联动，在左右两侧分别找到对应段落，再点“记住当前对照”。")
            }
        }
        RowLayout {
            Layout.fillWidth: true
            LabelLine { text: root.markers.length + qsTranslate("MoRead", " 个对照点 · 仅在本机保存") }
            PillButton {
                compact: true
                outline: true
                primary: false
                text: qsTranslate("MoRead", "独立翻页")
                onClicked: { root.host.paired = false; root.close() }
            }
            PillButton {
                compact: true
                objectName: "beginParallel"
                text: qsTranslate("MoRead", "启用联动")
                enabled: !!root.storageKey
                onClicked: {
                    root.setWay(way.currentIndex === 1)
                    root.host.paired = true
                    if (root.byContent) root.follow(root.host.activeTab === root.host.leftTab)
                    root.close()
                }
            }
        }
    }
}
