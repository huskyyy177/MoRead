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
    readonly property var kind: ["其他对象", "文字", "路径", "图片", "渐变", "组合对象"]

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
    Shortcut { sequence: "Escape"; enabled: studio.visible && !discard.visible && !saveAs.visible && !imagePicker.visible && !fontPicker.visible; onActivated: studio.leave() }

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
                text: (studio.forms ? (studio.view.xfa ? "动态 XFA 表单" : "交互表单") : "编辑页面对象")
                       + (studio.view.changed ? "  ·  未另存" : "")
                maximumLineCount: 1
                elide: Text.ElideRight
            }
            SmallButton {
                visible: !studio.forms && studio.width > 815
                text: "撤销"
                enabled: studio.ready && !!studio.view.canUndo
                onClicked: studio.service.send({cmd: "undo"})
            }
            SmallButton {
                visible: !studio.forms && studio.width > 815
                text: "重做"
                enabled: studio.ready && !!studio.view.canRedo
                onClicked: studio.service.send({cmd: "redo"})
            }
            IconButton {
                icon: "chevron_left"; tooltip: "上一页"; buttonSize: 30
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
                icon: "chevron_right"; tooltip: "下一页"; buttonSize: 30
                enabled: studio.ready && studio.view.page < studio.view.count - 1
                onClicked: studio.service.send({cmd: "page", page: studio.view.page + 1})
            }
            PillButton { text: "保存副本"; compact: true; enabled: studio.ready; onClicked: studio.exportCopy() }
            IconButton { icon: "x"; tooltip: "关闭编辑器"; onClicked: studio.leave() }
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
                        Title { text: "填写表单" }
                        Caption { text: "点击页面上的文本框后，在此输入新值。勾选框、按钮或选项可以直接点击。浅蓝色为字段提示。" }
                        Caption {
                            color: Theme.accent
                            text: studio.view.textField ? "已选中文本字段" : studio.view.field > 0 ? "已点击字段，请检查页面" : "等待选择字段"
                        }
                        TextArea {
                            id: input
                            objectName: "interactivePdfInput"
                            Layout.fillWidth: true
                            Layout.preferredHeight: 104
                            enabled: !!studio.view.textField
                            placeholderText: "输入替换内容"
                            wrapMode: Text.Wrap
                            textFormat: TextEdit.PlainText
                            selectByMouse: true
                            clip: true
                            background: Rectangle { radius: 8; color: "white"; border.color: Theme.line }
                        }
                        PillButton {
                            text: "提交到字段"
                            compact: true
                            enabled: !!studio.view.textField
                            onClicked: {
                                Qt.inputMethod.commit()
                                studio.service.send({cmd: "fill", text: input.text})
                            }
                        }
                        Divider {}
                        Caption { text: "此窗口运行文档脚本。网络提交、邮件、打开网页和外部文件均停用。关闭后不会记住信任选择。" }
                    }
                    ColumnLayout {
                        visible: !studio.forms
                        Layout.fillWidth: true
                        spacing: 9
                        RowLayout {
                            Title { text: "页面对象  ·  " + studio.objects.length }
                            SmallButton { text: "添加"; onClicked: add.open() }
                        }
                        RowLayout {
                            visible: studio.width <= 815
                            SmallButton { text: "撤销"; enabled: !!studio.view.canUndo; onClicked: studio.service.send({cmd: "undo"}) }
                            SmallButton { text: "重做"; enabled: !!studio.view.canRedo; onClicked: studio.service.send({cmd: "redo"}) }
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
                                        text: (modelData.index + 1) + "   " + (studio.kind[modelData.type] || "对象")
                                        color: Theme.accent
                                    }
                                    Caption {
                                        text: modelData.text || (modelData.children ? modelData.children + " 个子项" : "")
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
                        Caption { visible: studio.picked < 0; text: "在页面或列表中选中一个对象，可直接拖动它。" }
                        ColumnLayout {
                            visible: studio.picked >= 0
                            Layout.fillWidth: true
                            spacing: 8
                            Divider {}
                            RowLayout {
                                Title { text: (studio.kind[studio.chosen.type] || "对象") + "  " + (studio.chosen.font || ""); elide: Text.ElideRight; maximumLineCount: 1 }
                                SmallButton { text: "移除"; onClicked: studio.apply("delete") }
                            }
                            RowLayout {
                                visible: studio.chosen.type === 1 && !!studio.view.copyText
                                Field { id: phrase; objectName: "studioText"; placeholderText: "替换文字"; Layout.minimumWidth: 40 }
                                SmallButton { text: "应用"; enabled: !!phrase.text; onClicked: studio.apply("text", {text: phrase.text, size: pointSize.value}) }
                            }
                            RowLayout {
                                visible: studio.chosen.type === 1
                                Caption { text: "字号（磅）" }
                                NumberInput { id: pointSize; from: 1; to: 1000; value: 14; Accessible.name: "字号" }
                            }
                            RowLayout {
                                visible: studio.chosen.type === 1 || studio.chosen.type === 2
                                Field { id: fillColor; placeholderText: "填充色"; Layout.minimumWidth: 55; Accessible.name: "填充色" }
                                Field { id: lineColor; placeholderText: "描边色"; visible: studio.chosen.type === 2; Layout.minimumWidth: 55; Accessible.name: "描边色" }
                                SmallButton {
                                    text: "改色"
                                    onClicked: studio.apply("style", studio.chosen.type === 2 ? {color: fillColor.text, stroke: lineColor.text} : {color: fillColor.text})
                                }
                            }
                            SmallButton {
                                visible: studio.chosen.type === 3
                                text: "替换图片"
                                onClicked: { studio.imageOperation = "image"; imagePicker.open() }
                            }
                            Caption { visible: studio.chosen.type === 5; text: "组合对象按整体编辑。内部资源可能由多个页面共用。" }
                            Divider {}
                            Caption { text: "水平 / 垂直移动（磅）" }
                            RowLayout {
                                NumberInput { id: dx; from: -10000; to: 10000; Accessible.name: "水平移动" }
                                NumberInput { id: dy; from: -10000; to: 10000; Accessible.name: "垂直移动" }
                            }
                            Caption { text: "缩放（%） / 顺时针旋转（°）" }
                            RowLayout {
                                NumberInput { id: percent; from: 1; to: 10000; value: 100; Accessible.name: "缩放百分比" }
                                NumberInput { id: angle; Accessible.name: "顺时针旋转角度" }
                            }
                            PillButton {
                                compact: true
                                text: "应用变换"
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
                text: studio.service.message || (studio.service.busy ? "正在处理文档…" : "编辑基于磁盘上的 PDF，仅另存副本。书库中尚未写入的本地标注不会随副本导出。")
                color: studio.service.message ? Theme.accent : Theme.inkSoft
                maximumLineCount: 3
                elide: Text.ElideRight
            }
            SmallButton { visible: studio.service.busy; text: "停止"; onClicked: studio.leave(true) }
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
        id: add
        onOpened: { newText.clear(); studio.fontFile = ""; newText.forceActiveFocus() }
        contentItem: ColumnLayout {
            spacing: 12
            Title { text: "添加到页面中央" }
            Field { id: newText; placeholderText: "输入一行新文字" }
            RowLayout {
                NumberInput { id: newSize; from: 1; to: 400; value: 16; Accessible.name: "新文字字号" }
                SmallButton { text: "选择字体"; onClicked: fontPicker.open() }
                PillButton {
                    compact: true
                    text: "添加文字"
                    enabled: newText.text.length > 0
                    onClicked: {
                        studio.apply("addText", {text: newText.text, size: newSize.value, fontFile: studio.fontFile})
                        add.close()
                    }
                }
            }
            Caption {
                text: studio.fontFile ? "将嵌入所选字体，请确认拥有授权。\n" + studio.fontFile.split("/").pop()
                                     : "默认使用 Helvetica。中文等字符请先选择能显示所需字形、允许嵌入的 TTF 字体。"
            }
            Divider {}
            RowLayout {
                SmallButton { text: "插入图片"; onClicked: { studio.imageOperation = "addImage"; add.close(); imagePicker.open() } }
                SmallButton { text: "添加矩形"; onClicked: { studio.apply("addRect", {stroke: "#1E4B3D", weight: 2}); add.close() } }
                Item { Layout.fillWidth: true }
                SmallButton { text: "取消"; onClicked: add.close() }
            }
        }
    }
    Sheet {
        id: discard
        contentItem: ColumnLayout {
            spacing: 14
            Title { text: "关闭前保存副本？" }
            Caption { text: "关闭会放弃当前编辑会话。原 PDF 不会被修改。" }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                SmallButton { text: "返回"; onClicked: discard.close() }
                SmallButton { text: "放弃"; onClicked: studio.leave(true, studio.stopAfterExit, studio.closeWindow) }
                PillButton { text: "保存副本"; compact: true; enabled: studio.ready; onClicked: { discard.close(); studio.exportCopy(true) } }
            }
        }
    }
    Dialogs.FileDialog {
        id: imagePicker
        nameFilters: ["图片 (*.png *.jpg *.jpeg *.bmp *.webp *.tif *.tiff)"]
        onAccepted: studio.apply(studio.imageOperation, {file: selectedFile.toString()})
    }
    Dialogs.FileDialog {
        id: fontPicker
        nameFilters: ["TrueType 字体 (*.ttf)"]
        onAccepted: studio.fontFile = selectedFile.toString()
    }
    Dialogs.FileDialog {
        id: saveAs
        title: "保存编辑后的 PDF 副本"
        fileMode: Dialogs.FileDialog.SaveFile
        nameFilters: ["PDF (*.pdf)"]
        defaultSuffix: "pdf"
        onAccepted: studio.service.save(selectedFile.toString())
        onRejected: studio.exitAfterSave = false
    }
}
