import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as Dialogs

Popup {
    id: studio
    objectName: "pdfStudio"
    required property var engine
    readonly property var service: engine.pdfStudio
    readonly property var view: service.state
    readonly property var objects: view.objects || []
    readonly property bool ready: service.active && !service.busy && view.count > 0
    property bool forms: false
    property var chosen: ({})
    property int picked: -1
    property string fontFile: ""
    property string imageOperation: ""
    property real zoom: 1
    property bool exitAfterSave: false
    property bool stopAfterExit: false
    property bool closeWindow: false
    signal discardApproved(bool windowClose)
    readonly property var kind: [qsTranslate("MoRead", "其他对象"), qsTranslate("MoRead", "文字"), qsTranslate("MoRead", "路径"), qsTranslate("MoRead", "图片"), qsTranslate("MoRead", "渐变"), qsTranslate("MoRead", "组合对象")]

    function start(trusted) {
        forms = trusted
        zoom = 1
        fontFile = ""
        input.clear()
        choose(-1)
        stopAfterExit = false
        exitAfterSave = false
        if (engine.openPdfStudio(trusted)) open()
    }
    function leave(force = false, app = false, window = false) {
        if (!force && (service.busy || view.changed)) {
            stopAfterExit = app
            closeWindow = window
            discard.open()
            return false
        }
        discard.close()
        close()
        if (app) discardApproved(window)
        return true
    }
    function exportCopy(leaveOnSuccess = false) {
        exitAfterSave = leaveOnSuccess
        saveAs.selectedFile = engine.pdfInfo.suggestedEdit
        saveAs.open()
    }
    function choose(idx) {
        picked = objects.findIndex(item => item.index === idx)
        chosen = objects[picked] || {}
        if (picked >= 0) items.positionViewAtIndex(picked, ListView.Contain)
        phrase.text = chosen.text || ""
        pointSize.value = Math.round(chosen.size || 14)
        fillColor.text = chosen.color || "#1E4B3D"
        lineColor.text = chosen.stroke || "#1E4B3D"
        dx.value = dy.value = angle.value = 0
        percent.value = 100
    }
    function hit(x, y) {
        for (let i = objects.length - 1; i >= 0; --i) {
            let o = objects[i]
            if (x >= o.x - .003 && x <= o.x + o.w + .003 && y >= o.y - .003 && y <= o.y + o.h + .003) {
                choose(o.index)
                return
            }
        }
        choose(-1)
    }
    function apply(action, values = {}) {
        if (!ready) return
        service.send(Object.assign({cmd: "edit", action: action, index: chosen.index ?? -1}, values))
    }

    Connections {
        target: studio.service
        function onSnapshotChanged() {
            if (!studio.visible) return
            if (studio.forms) input.clear()
            else studio.choose(studio.view.selected ?? -1)
            pageNumber.value = (studio.view.page || 0) + 1
        }
        function onSaved(target) {
            if (studio.exitAfterSave) studio.leave(true, studio.stopAfterExit, studio.closeWindow)
        }
    }
    modal: true
    focus: true
    padding: 16
    anchors.centerIn: Overlay.overlay
    width: Math.min(1440, Overlay.overlay.width - 24)
    height: Math.min(960, Overlay.overlay.height - 24)
    background: Rectangle { color: Theme.surface; radius: 15; border.color: Theme.line }
    Overlay.modal: Rectangle { color: "#76212B25" }
    closePolicy: Popup.NoAutoClose
    onClosed: service.stop()
    Shortcut { sequence: "Escape"; enabled: studio.visible && !discard.visible && !paragraph.visible && !add.visible && !saveAs.visible && !imagePicker.visible && !fontPicker.visible; onActivated: studio.leave() }

    component Caption: Text {
        Layout.fillWidth: true
        textFormat: Text.PlainText
        color: Theme.inkSoft
        wrapMode: Text.Wrap
        font { family: Theme.uiFont; pixelSize: 13 }
    }
    component Title: Caption {
        font { family: Theme.uiFont; pixelSize: 15; weight: Font.DemiBold }
        color: Theme.ink
    }
    component SmallButton: PillButton {
        outline: true
        compact: true
        primary: false
    }
    component NumberInput: SpinBox {
        Layout.fillWidth: true
        editable: true
        from: -360
        to: 360
        implicitWidth: 115
        font { family: Theme.uiFont; pixelSize: 13 }
        focusPolicy: Qt.StrongFocus
    }
    component Field: TextField {
        Layout.fillWidth: true
        selectByMouse: true
        font { family: Theme.uiFont; pixelSize: 14 }
        color: Theme.ink
        background: Rectangle { radius: 8; color: "white"; border.color: parent.activeFocus ? Theme.accent : Theme.line }
    }
    component Divider: Rectangle {
        color: Theme.line
        implicitHeight: 1
        Layout.fillWidth: true
    }

    contentItem: ColumnLayout {
        spacing: 10
        RowLayout {
            Layout.fillWidth: true
            spacing: 9
            Icon { name: "pdf_edit"; color: Theme.accent; size: 23 }
            Title {
                text: (studio.forms ? (studio.view.xfa ? qsTranslate("MoRead", "动态 XFA 表单") : qsTranslate("MoRead", "交互表单")) : qsTranslate("MoRead", "编辑页面对象"))
                       + (studio.view.changed ? qsTranslate("MoRead", "  ·  未另存") : "")
                maximumLineCount: 1
                elide: Text.ElideRight
            }
            SmallButton {
                visible: !studio.forms && studio.width > 815
                text: qsTranslate("MoRead", "撤销")
                enabled: studio.ready && !!studio.view.canUndo
                onClicked: studio.service.send({cmd: "undo"})
            }
            SmallButton {
                visible: !studio.forms && studio.width > 815
                text: qsTranslate("MoRead", "重做")
                enabled: studio.ready && !!studio.view.canRedo
                onClicked: studio.service.send({cmd: "redo"})
            }
            IconButton {
                icon: "chevron_left"; tooltip: qsTranslate("MoRead", "上一页"); buttonSize: 30
                enabled: studio.ready && studio.view.page > 0
                onClicked: studio.service.send({cmd: "page", page: studio.view.page - 1})
            }
            NumberInput {
                id: pageNumber
                Layout.fillWidth: false
                from: 1
                to: Math.max(1, studio.view.count || 1)
                enabled: studio.ready && to > 1
                onValueModified: if (value !== studio.view.page + 1) studio.service.send({cmd: "page", page: value - 1})
            }
            Caption { Layout.fillWidth: false; text: "/ " + (studio.view.count || "—") }
            IconButton {
                icon: "chevron_right"; tooltip: qsTranslate("MoRead", "下一页"); buttonSize: 30
                enabled: studio.ready && studio.view.page < studio.view.count - 1
                onClicked: studio.service.send({cmd: "page", page: studio.view.page + 1})
            }
            PillButton { text: qsTranslate("MoRead", "保存副本"); compact: true; enabled: studio.ready; onClicked: studio.exportCopy() }
            IconButton { icon: "x"; tooltip: qsTranslate("MoRead", "关闭编辑器"); onClicked: studio.leave() }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 14
            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: "#E6E7E0"
                radius: 9
                clip: true
                Flickable {
                    id: canvas
                    anchors.fill: parent
                    anchors.margins: 6
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    contentWidth: Math.max(width, sheet.width + 16)
                    contentHeight: Math.max(height, sheet.height + 16)
                    ScrollBar.horizontal: ScrollBar {}
                    ScrollBar.vertical: ScrollBar {}
                    Image {
                        id: sheet
                        objectName: "studioPageImage"
                        readonly property real ratio: sourceSize.width > 0 ? sourceSize.height / sourceSize.width : 1.4
                        x: (canvas.contentWidth - width)/2
                        y: (canvas.contentHeight - height)/2
                        width: Math.max(1, Math.min(canvas.width - 16, (canvas.height - 16) / ratio) * studio.zoom)
                        height: width * ratio
                        source: studio.service.image
                        asynchronous: true
                        cache: false
                        smooth: true
                        mipmap: true
                        retainWhileLoading: true
                        clip: true
                        Rectangle {
                            readonly property var entry: studio.chosen
                            visible: studio.picked >= 0 && !studio.forms
                            x: (entry.x || 0) * sheet.width - 2 + touch.deltaX
                            y: (entry.y || 0) * sheet.height - 2 + touch.deltaY
                            width: (entry.w || 0) * sheet.width + 4
                            height: (entry.h || 0) * sheet.height + 4
                            color: "#224D9D83"
                            border.width: 2
                            border.color: "#087660"
                            radius: 2
                        }
                        MouseArea {
                            id: touch
                            anchors.fill: parent
                            enabled: studio.ready && sheet.status === Image.Ready
                            preventStealing: true
                            property real originX
                            property real originY
                            property real deltaX: 0
                            property real deltaY: 0
                            cursorShape: pressed && !studio.forms ? Qt.ClosedHandCursor : Qt.PointingHandCursor
                            onPressed: mouse => {
                                originX = mouse.x
                                originY = mouse.y
                                if (!studio.forms) studio.hit(mouse.x / width, mouse.y / height)
                            }
                            onPositionChanged: mouse => {
                                if (!pressed || studio.forms || studio.picked < 0) return
                                deltaX = mouse.x - originX
                                deltaY = mouse.y - originY
                            }
                            onCanceled: { deltaX = 0; deltaY = 0 }
                            onReleased: mouse => {
                                if (studio.forms) studio.service.send({cmd: "click", x: mouse.x / width, y: mouse.y / height})
                                else if (studio.picked >= 0 && Math.abs(deltaX) + Math.abs(deltaY) > 3)
                                    studio.apply("transform", {dx: deltaX / width * studio.view.width, dy: deltaY / height * studio.view.height})
                                deltaX = 0
                                deltaY = 0
                            }
                        }
                    }
                }
                BusyIndicator { anchors.centerIn: parent; visible: running; running: studio.service.busy || sheet.status === Image.Loading }
            }
            ScrollView {
                id: inspector
                Layout.preferredWidth: Math.max(286, Math.min(334, studio.width * .30))
                Layout.fillHeight: true
                enabled: studio.ready
                clip: true
                contentWidth: availableWidth
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                ColumnLayout {
                    width: inspector.availableWidth - 12
                    spacing: 11
                    ColumnLayout {
                        visible: studio.forms
                        Layout.fillWidth: true
                        spacing: 12
                        Title { text: qsTranslate("MoRead", "填写表单") }
                        Caption { text: qsTranslate("MoRead", "点击页面上的文本框后，在此输入新值。勾选框、按钮或选项可以直接点击。浅蓝色为字段提示。") }
                        Caption {
                            color: Theme.accent
                            text: studio.view.textField ? qsTranslate("MoRead", "已选中文本字段") : studio.view.field > 0 ? qsTranslate("MoRead", "已点击字段，请检查页面") : qsTranslate("MoRead", "等待选择字段")
                        }
                        TextArea {
                            id: input
                            objectName: "interactivePdfInput"
                            Layout.fillWidth: true
                            Layout.preferredHeight: 104
                            enabled: !!studio.view.textField
                            placeholderText: qsTranslate("MoRead", "输入替换内容")
                            wrapMode: Text.Wrap
                            textFormat: TextEdit.PlainText
                            selectByMouse: true
                            clip: true
                            background: Rectangle { radius: 8; color: "white"; border.color: Theme.line }
                        }
                        PillButton {
                            text: qsTranslate("MoRead", "提交到字段")
                            compact: true
                            enabled: !!studio.view.textField
                            onClicked: {
                                Qt.inputMethod.commit()
                                studio.service.send({cmd: "fill", text: input.text})
                            }
                        }
                        Divider {}
                        Caption { text: qsTranslate("MoRead", "脚本在 AppContainer 中运行。未授予网络能力，关闭后信任失效。") }
                    }
                    ColumnLayout {
                        visible: !studio.forms
                        Layout.fillWidth: true
                        spacing: 9
                        RowLayout {
                            Title { text: qsTranslate("MoRead", "页面对象  ·  ") + studio.objects.length }
                            SmallButton { text: qsTranslate("MoRead", "添加"); onClicked: add.open() }
                        }
                        RowLayout {
                            visible: studio.width <= 815
                            SmallButton { text: qsTranslate("MoRead", "撤销"); enabled: !!studio.view.canUndo; onClicked: studio.service.send({cmd: "undo"}) }
                            SmallButton { text: qsTranslate("MoRead", "重做"); enabled: !!studio.view.canRedo; onClicked: studio.service.send({cmd: "redo"}) }
                        }
                        ListView {
                            id: items
                            Layout.fillWidth: true
                            Layout.preferredHeight: studio.picked < 0 ? Math.max(130, inspector.height - 140) : Math.min(176, inspector.height * .28)
                            clip: true
                            model: studio.objects
                            ScrollBar.vertical: ScrollBar {}
                            delegate: Rectangle {
                                required property int index
                                required property var modelData
                                width: items.width - 12
                                height: 34
                                radius: 6
                                color: studio.picked === index ? Theme.accentSoft : hitArea.containsMouse ? Theme.surfaceAlt : "transparent"
                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 9
                                    anchors.rightMargin: 6
                                    Caption {
                                        Layout.fillWidth: false
                                        text: (modelData.index + 1) + "   " + (studio.kind[modelData.type] || qsTranslate("MoRead", "对象"))
                                        color: Theme.accent
                                    }
                                    Caption {
                                        text: modelData.text || (modelData.children ? modelData.children + qsTranslate("MoRead", " 个子项") : "")
                                        maximumLineCount: 1
                                        elide: Text.ElideRight
                                    }
                                }
                                MouseArea {
                                    id: hitArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: studio.choose(modelData.index)
                                }
                            }
                        }
                        Caption { visible: studio.picked < 0; text: qsTranslate("MoRead", "在页面或列表中选中一个对象，可直接拖动它。") }
                        ColumnLayout {
                            visible: studio.picked >= 0
                            Layout.fillWidth: true
                            spacing: 8
                            Divider {}
                            RowLayout {
                                Title { text: (studio.kind[studio.chosen.type] || qsTranslate("MoRead", "对象")) + "  " + (studio.chosen.font || ""); elide: Text.ElideRight; maximumLineCount: 1 }
                                SmallButton { text: qsTranslate("MoRead", "移除"); onClicked: studio.apply("delete") }
                            }
                            Caption {
                                visible: studio.chosen.type === 1 && studio.chosen.embedded !== undefined
                                text: (studio.chosen.embedded ? qsTranslate("MoRead", "已嵌入字体") : qsTranslate("MoRead", "未嵌入字体"))
                                      + (studio.chosen.subset ? qsTranslate("MoRead", " · 子集标记，新增字符可能缺字") : "")
                            }
                            RowLayout {
                                visible: studio.chosen.type === 1 && !!studio.view.copyText
                                Field { id: phrase; objectName: "studioText"; placeholderText: qsTranslate("MoRead", "替换文字"); Layout.minimumWidth: 40 }
                                SmallButton { text: qsTranslate("MoRead", "应用"); enabled: !!phrase.text; onClicked: studio.apply("text", {text: phrase.text, size: pointSize.value}) }
                            }
                            SmallButton {
                                objectName: "reflowParagraph"
                                visible: studio.chosen.type === 1 && !!studio.chosen.text && !!studio.view.copyText
                                text: qsTranslate("MoRead", "编辑并重排段落…")
                                onClicked: paragraph.begin()
                            }
                            RowLayout {
                                visible: studio.chosen.type === 1
                                Caption { text: qsTranslate("MoRead", "字号（磅）") }
                                NumberInput { id: pointSize; from: 1; to: 1000; value: 14; Accessible.name: qsTranslate("MoRead", "字号") }
                            }
                            RowLayout {
                                visible: studio.chosen.type === 1 || studio.chosen.type === 2
                                Field { id: fillColor; placeholderText: qsTranslate("MoRead", "填充色"); Layout.minimumWidth: 55; Accessible.name: qsTranslate("MoRead", "填充色") }
                                Field { id: lineColor; placeholderText: qsTranslate("MoRead", "描边色"); visible: studio.chosen.type === 2; Layout.minimumWidth: 55; Accessible.name: qsTranslate("MoRead", "描边色") }
                                SmallButton {
                                    text: qsTranslate("MoRead", "改色")
                                    onClicked: studio.apply("style", studio.chosen.type === 2 ? {color: fillColor.text, stroke: lineColor.text} : {color: fillColor.text})
                                }
                            }
                            SmallButton {
                                visible: studio.chosen.type === 3
                                text: qsTranslate("MoRead", "替换图片")
                                onClicked: { studio.imageOperation = "image"; imagePicker.open() }
                            }
                            Caption { visible: studio.chosen.type === 5; text: qsTranslate("MoRead", "组合对象按整体编辑。内部资源可能由多个页面共用。") }
                            Divider {}
                            Caption { text: qsTranslate("MoRead", "水平 / 垂直移动（磅）") }
                            RowLayout {
                                NumberInput { id: dx; from: -10000; to: 10000; Accessible.name: qsTranslate("MoRead", "水平移动") }
                                NumberInput { id: dy; from: -10000; to: 10000; Accessible.name: qsTranslate("MoRead", "垂直移动") }
                            }
                            Caption { text: qsTranslate("MoRead", "缩放（%） / 顺时针旋转（°）") }
                            RowLayout {
                                NumberInput { id: percent; from: 1; to: 10000; value: 100; Accessible.name: qsTranslate("MoRead", "缩放百分比") }
                                NumberInput { id: angle; Accessible.name: qsTranslate("MoRead", "顺时针旋转角度") }
                            }
                            PillButton {
                                compact: true
                                text: qsTranslate("MoRead", "应用变换")
                                onClicked: studio.apply("transform", {dx: dx.value, dy: dy.value, scale: percent.value / 100, rotate: angle.value})
                            }
                        }
                    }
                }
            }
        }
        RowLayout {
            spacing: 10
            SmallButton { text: Math.round(studio.zoom * 100) + "%"; onClicked: studio.zoom = studio.zoom >= 2.5 ? 1 : studio.zoom + .5 }
            Caption {
                text: studio.service.message || (studio.service.busy ? qsTranslate("MoRead", "正在处理文档…") : qsTranslate("MoRead", "编辑基于磁盘上的 PDF，仅另存副本。书库中尚未写入的本地标注不会随副本导出。"))
                color: studio.service.message ? Theme.accent : Theme.inkSoft
                maximumLineCount: 3
                elide: Text.ElideRight
            }
            SmallButton { visible: studio.service.busy; text: qsTranslate("MoRead", "停止"); onClicked: studio.leave(true) }
        }
    }

    component Sheet: Popup {
        modal: true
        focus: true
        padding: 20
        parent: studio.parent
        width: Math.min(448, Math.max(260, studio.width - 16))
        anchors.centerIn: Overlay.overlay
        background: Rectangle { color: Theme.surface; radius: 14; border.color: Theme.line }
        Overlay.modal: Rectangle { color: "#51212B25" }
    }

    Sheet {
        id: paragraph
        objectName: "paragraphEditor"
        width: Math.min(706, studio.width - 16)
        height: Math.min(650, studio.height - 12)
        readonly property bool shortWindow: height < 520
        padding: shortWindow ? 12 : 20
        property var candidates: []
        property bool mixed: false
        property bool differentColors: false
        property bool submitting: false
        property string feedback: ""
        closePolicy: submitting ? Popup.NoAutoClose : Popup.CloseOnEscape
        function begin() {
            const first = studio.chosen
            let items = [first]
            for (let i = studio.picked + 1; i < studio.objects.length && items.length < 128; i++) {
                const next = studio.objects[i], prev = items[items.length - 1]
                const em = Math.max(1,first.h*studio.view.height*1.25)
                const dy = (next.y+next.h-prev.y-prev.h)*studio.view.height
                const gap = (next.x-prev.x-prev.w)*studio.view.width
                const fragment = Math.abs(dy)<=em*.43 && gap>=-em*.4 && gap<=em*2.3
                const following = dy>=em*.52 && dy<=em*4 && Math.abs(next.x-first.x)*studio.view.width<=em*3.3
                if (next.index !== prev.index + 1 || next.type !== 1 || !next.text
                    || (!fragment && !following)) break
                items.push(next)
            }
            candidates = items
            submitting = false
            feedback = ""
            originalLines.value = 1
            leading.value = 135
            studio.fontFile = ""
            alignment.currentIndex = 0
            indent.value = 0
            replacementSize.value = 0
            allowNext.checked = false
            keepRuns.checked = false
            extraPages.value = 1
            continuationMargin.value = 36
            useLines()
            open()
            paragraphText.forceActiveFocus()
        }
        function useLines() {
            const rows = candidates.slice(0, originalLines.value)
            let text = "", width = 12, previous = null
            mixed = false
            differentColors = false
            for (const row of rows) {
                if (row.font !== rows[0].font || row.size !== rows[0].size) mixed = true
                if (row.color !== rows[0].color) differentColors = true
                if (previous && (row.y-previous.y > previous.h*.5 || row.x-previous.x-previous.w > previous.h*.12*studio.view.height/studio.view.width)
                    && /[a-zA-Z0-9.,!?)]$/.test(text) && /^[a-zA-Z0-9(]/.test(row.text)) text += " "
                text += row.text
                width = Math.max(width, Math.ceil((row.x+row.w-rows[0].x)*studio.view.width) + 1)
                previous = row
            }
            if (keepRuns.checked) text = rows.map(r => r.text.replace(/[\r\n]+/g," ").trim()).join("\n")
            paragraphText.original = text
            paragraphText.text = text
            lineWidth.value = Math.min(10000, width)
            feedback = ""
        }
        Connections {
            target: studio.service
            function onStatusChanged() {
                if (!paragraph.submitting || studio.service.busy) return
                paragraph.submitting = false
                if (!studio.service.active || !studio.service.message) paragraph.close()
                else paragraph.feedback = studio.service.message
            }
        }
        contentItem: ColumnLayout {
            spacing: paragraph.shortWindow ? 4 : 9
            Title { text: qsTranslate("MoRead", "段落重排") }
            Caption {
                text: keepRuns.checked
                    ? qsTranslate("MoRead", "编辑框每行对应一个原文字对象，保留各自的字体、字号比例和颜色。行数和次序需与原文对应，输出会自动换行。")
                    : qsTranslate("MoRead", "先选连续的横排文字对象，再编辑。回车强制换行。遇到字体子集缺字，可改用允许嵌入的 TTF 字体。")
            }
            RowLayout {
                Layout.fillWidth: true
                ColumnLayout {
                    Caption { text: qsTranslate("MoRead", "原文对象数") }
                    NumberInput {
                        id: originalLines
                        objectName: "paragraphSourceLines"
                        Accessible.name: qsTranslate("MoRead", "原文对象数")
                        from: 1; to: Math.max(1, paragraph.candidates.length)
                        enabled: !paragraph.submitting && !paragraphText.modifiedText && to > 1
                        onValueModified: paragraph.useLines()
                    }
                }
                ColumnLayout {
                    Caption { text: qsTranslate("MoRead", "行宽（磅）") }
                    NumberInput {
                        id: lineWidth
                        objectName: "paragraphWidth"
                        Accessible.name: qsTranslate("MoRead", "行宽（磅）")
                        enabled: !paragraph.submitting
                        from: 12; to: 10000
                    }
                }
                ColumnLayout {
                    Caption { text: qsTranslate("MoRead", "行距（%）") }
                    NumberInput {
                        id: leading
                        Accessible.name: qsTranslate("MoRead", "行距（%）")
                        enabled: !paragraph.submitting
                        from: 100; to: 300
                    }
                }
                ColumnLayout {
                    Caption { text: qsTranslate("MoRead", "首行缩进（磅）") }
                    NumberInput {
                        id: indent
                        objectName: "paragraphIndent"
                        Accessible.name: qsTranslate("MoRead", "首行缩进（磅）")
                        enabled: !paragraph.submitting
                        from: 0; to: Math.min(500,lineWidth.value-1)
                    }
                }
                ColumnLayout {
                    Caption { text: qsTranslate("MoRead", "字号 · 0 保持") }
                    NumberInput {
                        id: replacementSize
                        objectName: "paragraphSize"
                        Accessible.name: qsTranslate("MoRead", "字号 · 0 保持")
                        enabled: !paragraph.submitting
                        from: 0; to: 400
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                ComboBox {
                    id: alignment
                    objectName: "paragraphAlignment"
                    Layout.preferredWidth: 125
                    model: [qsTranslate("MoRead", "左对齐"), qsTranslate("MoRead", "居中对齐"), qsTranslate("MoRead", "右对齐")]
                    enabled: !paragraph.submitting
                }
                SmallButton {
                    text: qsTranslate("MoRead", "选择字体")
                    enabled: !paragraph.submitting && !keepRuns.checked && !paragraph.differentColors
                    onClicked: fontPicker.open()
                }
                Caption {
                    maximumLineCount: 1; elide: Text.ElideMiddle; Layout.minimumWidth: 30
                    color: (paragraph.mixed || paragraph.differentColors) && !studio.fontFile && !keepRuns.checked ? Theme.danger : Theme.inkSoft
                    text: keepRuns.checked ? qsTranslate("MoRead", "保留原字体与颜色")
                        : paragraph.differentColors ? qsTranslate("MoRead", "颜色不同，请勾选保留样式")
                        : studio.fontFile ? qsTranslate("MoRead", "整段嵌入 %1").arg(studio.fontFile.split("/").pop())
                        : paragraph.mixed ? qsTranslate("MoRead", "混合字体或字号，请选择统一字体")
                        : (studio.chosen.font || qsTranslate("MoRead", "原字体"))
                }
                SmallButton {
                    text: qsTranslate("MoRead", "重置字体"); visible: !!studio.fontFile
                    enabled: !paragraph.submitting; onClicked: studio.fontFile = ""
                }
            }
            RowLayout {
                Layout.fillWidth: true
                CheckBox {
                    id: keepRuns
                    objectName: "paragraphPreserve"
                    enabled: !paragraph.submitting && !studio.fontFile && !paragraphText.modifiedText
                    text: qsTranslate("MoRead", "保留样式")
                    font.pixelSize: 13
                    onToggled: paragraph.useLines()
                }
                CheckBox {
                    id: allowNext
                    objectName: "paragraphContinue"
                    enabled: !paragraph.submitting && studio.view.page+1 < studio.view.count
                    text: qsTranslate("MoRead", "跨页接排")
                    font.pixelSize: 13
                }
                Caption {
                    visible: !allowNext.checked
                    text: qsTranslate("MoRead", "仅接排至同尺寸页面的空白区域")
                }
                Caption { visible: allowNext.checked; text: qsTranslate("MoRead", "最多续页") }
                NumberInput {
                    id: extraPages
                    objectName: "paragraphExtraPages"
                    visible: allowNext.checked
                    enabled: !paragraph.submitting
                    Accessible.name: qsTranslate("MoRead", "最多续页")
                    from: 1; to: Math.max(1,Math.min(12,(studio.view.count || 1)-(studio.view.page || 0)-1))
                    value: 1
                }
                Caption { visible: allowNext.checked; text: qsTranslate("MoRead", "上下留白（磅）") }
                NumberInput {
                    id: continuationMargin
                    objectName: "paragraphMargin"
                    visible: allowNext.checked
                    enabled: !paragraph.submitting
                    from: 0; to: 180; value: 36
                    Accessible.name: qsTranslate("MoRead", "上下留白（磅）")
                }
            }
            ScrollView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 45
                clip: true
                TextArea {
                    id: paragraphText
                    objectName: "paragraphText"
                    property string original: ""
                    readonly property bool modifiedText: text !== original
                    Accessible.name: qsTranslate("MoRead", "段落正文")
                    font { family: Theme.uiFont; pixelSize: 15 }
                    readOnly: paragraph.submitting
                    textFormat: TextEdit.PlainText
                    wrapMode: Text.Wrap
                    selectByMouse: true
                    onTextChanged: paragraph.feedback = ""
                    background: Rectangle { radius: 8; color: "white"; border.color: paragraphText.activeFocus ? Theme.accent : Theme.line }
                }
            }
            Caption {
                visible: text.length > 0
                color: Theme.danger
                text: paragraph.feedback
                maximumLineCount: 2
                elide: Text.ElideRight
            }
            RowLayout {
                Caption { text: paragraphText.length + " / 8192"; color: paragraphText.length > 8192 ? Theme.danger : Theme.inkSoft }
                SmallButton { text: qsTranslate("MoRead", "取消"); enabled: !paragraph.submitting; onClicked: paragraph.close() }
                PillButton {
                    text: qsTranslate("MoRead", "应用重排")
                    objectName: "paragraphApply"
                    compact: true
                    enabled: studio.ready && !paragraph.submitting && paragraphText.text.trim().length > 0 && paragraphText.length <= 8192
                             && (keepRuns.checked ? paragraphText.text.trim().split("\n").length === originalLines.value
                                                  : !paragraph.differentColors && (!paragraph.mixed || !!studio.fontFile))
                    onClicked: {
                        Qt.inputMethod.commit()
                        paragraph.submitting = true
                        studio.apply("paragraph", {text: paragraphText.text, lines: originalLines.value,
                                                   width: lineWidth.value, leading: leading.value, fontFile: studio.fontFile,
                                                   align: alignment.currentIndex, indent: indent.value,
                                                   size: replacementSize.value, continueNext: allowNext.checked,
                                                   extraPages: extraPages.value, pageMargin: continuationMargin.value,
                                                   preserveRuns: keepRuns.checked})
                    }
                }
            }
        }
        onClosed: { paragraphText.clear(); candidates = []; paragraphText.original = ""; studio.fontFile = "" }
    }
    Sheet {
        id: add
        onOpened: { newText.clear(); studio.fontFile = ""; newText.forceActiveFocus() }
        contentItem: ColumnLayout {
            spacing: 12
            Title { text: qsTranslate("MoRead", "添加到页面中央") }
            Field { id: newText; placeholderText: qsTranslate("MoRead", "输入一行新文字") }
            RowLayout {
                NumberInput { id: newSize; from: 1; to: 400; value: 16; Accessible.name: qsTranslate("MoRead", "新文字字号") }
                SmallButton { text: qsTranslate("MoRead", "选择字体"); onClicked: fontPicker.open() }
                PillButton {
                    compact: true
                    text: qsTranslate("MoRead", "添加文字")
                    enabled: newText.text.length > 0
                    onClicked: {
                        studio.apply("addText", {text: newText.text, size: newSize.value, fontFile: studio.fontFile})
                        add.close()
                    }
                }
            }
            Caption {
                text: studio.fontFile ? qsTranslate("MoRead", "将嵌入所选字体，请确认拥有授权。\n") + studio.fontFile.split("/").pop()
                                     : qsTranslate("MoRead", "默认使用 Helvetica。中文等字符请先选择能显示所需字形、允许嵌入的 TTF 字体。")
            }
            Divider {}
            RowLayout {
                SmallButton { text: qsTranslate("MoRead", "插入图片"); onClicked: { studio.imageOperation = "addImage"; add.close(); imagePicker.open() } }
                SmallButton { text: qsTranslate("MoRead", "添加矩形"); onClicked: { studio.apply("addRect", {stroke: "#1E4B3D", weight: 2}); add.close() } }
                Item { Layout.fillWidth: true }
                SmallButton { text: qsTranslate("MoRead", "取消"); onClicked: add.close() }
            }
        }
    }
    Sheet {
        id: discard
        contentItem: ColumnLayout {
            spacing: 14
            Title { text: qsTranslate("MoRead", "关闭前保存副本？") }
            Caption { text: qsTranslate("MoRead", "关闭会放弃当前编辑会话。原 PDF 不会被修改。") }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                SmallButton { text: qsTranslate("MoRead", "返回"); onClicked: discard.close() }
                SmallButton { text: qsTranslate("MoRead", "放弃"); onClicked: studio.leave(true, studio.stopAfterExit, studio.closeWindow) }
                PillButton { text: qsTranslate("MoRead", "保存副本"); compact: true; enabled: studio.ready; onClicked: { discard.close(); studio.exportCopy(true) } }
            }
        }
    }
    Dialogs.FileDialog {
        id: imagePicker
        nameFilters: [qsTranslate("MoRead", "图片 (*.png *.jpg *.jpeg *.bmp *.webp *.tif *.tiff)")]
        onAccepted: studio.apply(studio.imageOperation, {file: selectedFile.toString()})
    }
    Dialogs.FileDialog {
        id: fontPicker
        nameFilters: [qsTranslate("MoRead", "TrueType 字体 (*.ttf)")]
        onAccepted: studio.fontFile = selectedFile.toString()
    }
    Dialogs.FileDialog {
        id: saveAs
        title: qsTranslate("MoRead", "保存编辑后的 PDF 副本")
        fileMode: Dialogs.FileDialog.SaveFile
        nameFilters: ["PDF (*.pdf)"]
        defaultSuffix: "pdf"
        onAccepted: studio.service.save(selectedFile.toString())
        onRejected: studio.exitAfterSave = false
    }
}
