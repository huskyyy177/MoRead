import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as Dialogs

Popup {
    id: root
    objectName: "documentInspection"
    property var engine: reader
    readonly property var service: engine.inspector
    readonly property var report: service.report
    readonly property var sec: report.security || ({})
    readonly property var counts: report.counts || ({})
    readonly property var page: service.page
    readonly property var comparison: service.comparison
    readonly property var visual: service.visualSummary
    readonly property var objects: page.objects || []
    readonly property bool ready: !!report.schema
    readonly property bool pdf: report.format === "PDF"
    readonly property bool comic: ["CBZ","CBR","CB7"].includes(report.format)
    readonly property bool imagePage: pdf || comic
    readonly property bool busy: service.busy
    readonly property bool narrow: width < 970
    readonly property bool compact: height < 585
    readonly property bool needsIdentity: ["certificateRequired", "badCertificate"].includes(sec.access)
    readonly property bool locked: needsIdentity || ["passwordRequired", "badPassword"].includes(sec.access)
    readonly property int number: page.page === undefined ? -1 : page.page
    readonly property string plate: page.plate || ""
    readonly property var spotNames: page.spotNames || []
    readonly property bool spotUnavailable: page.spotCount < 0 || page.spotCount > 16
    readonly property int spotIndex: plate.startsWith("S") ? Number(plate.slice(1)) : -1
    readonly property var proof: page.proof || ({})
    readonly property var survey: service.inkSummary
    readonly property var overPages: survey.overPages || []
    readonly property bool canCompare: pdf && sec.copy === true && sec.encryption === "none"
                                      && service.ocrAvailable && !plate && !changedLayers && (report.visualPages || []).includes(number)
    readonly property var toggled: page.toggled || []
    readonly property bool changedLayers: toggled.length > 0
    readonly property var facts: report.facts || ({})
    readonly property var press: report.printReview || ({})
    readonly property string targetPress: ["","1a","3","4"][pressTarget.currentIndex] || ""
    readonly property var pressCounts: (press.counts || ({}))[targetPress] || ({})
    readonly property string metaKey: selection.page === -1 && selection.facts ? (selection.facts.field || "") : ""
    readonly property string excerpt: metaKey ? ((report.metadata || {})[metaKey] || "") : (selected.text || "")
    readonly property bool quarantined: !!selected.suspect || !!selected.sensitive || (!!metaKey && (report.flaggedMetadata || []).includes(metaKey))
    property bool fromReader: false
    property bool showEmbedded: false
    property bool showRevisions: false
    property int section: 0
    property int filterIndex: 0
    property bool forceColor: false
    property bool expose: false
    property real zoom: 1
    property string identity: ""
    property var selection: ({})
    readonly property var selected: selection.page === number && selection.index >= 0 ? (objects[selection.index] || {}) : ({})
    readonly property var fragments: selection.facts && selection.facts.locations || []
    readonly property int fragment: selection.fragment || 0
    readonly property var underlying: selection.underlying || selection
    readonly property var covering: underlying.page === number && underlying.index >= 0
                                     ? (objects[underlying.index]?.coverIndices || []) : []
    readonly property bool canMagnify: pdf && sec.copy === true && !plate && !changedLayers
                                       && selected.index >= 0 && !!selected.box
                                       && (!quarantined || expose)
    readonly property var groups: [
        [], ["all", "hidden", "cover", "layers", "ocr", "object"],
        ["all", "text", "image", "vector", "rectangle", "cover", "transparent", "overprint", "shade", "stencil", "alternative", "annotation", "field", "layers"],
        ["all", "prompt", "sensitive"], targetPress ? ["all","printConflicts","printManual"] : ["all", "fontMissing", "imageDpi"],
        ["all", "unconfirmed", "nearMatch", "scanMatch", "match", "visualRisks", "visualMissing"]
    ]
    readonly property var filters: groups[section] || []
    readonly property string currentFilter: filters[filterIndex] || "all"
    readonly property var entries: filtered()
    readonly property color muted: "#70695D"
    readonly property color amber: "#86521B"
    readonly property color warningBg: "#FBEDD5"
    anchors.centerIn: Overlay.overlay
    width: Math.min(1240, Overlay.overlay.width - (Overlay.overlay.width < 960 ? 18 : 48))
    height: Math.min(828, Overlay.overlay.height - (Overlay.overlay.height < 620 ? 16 : 44))
    modal: true
    focus: true
    padding: 0
    closePolicy: Popup.CloseOnEscape
    background: Rectangle { radius: 18; color: Theme.surface; border.color: Theme.line }
    Overlay.modal: Rectangle { color: "#80202A26" }

    InspectionLabels { id: labels }
    ReadingCopyEditor { id: copyEditor; service: root.service }
    PdfDifference { id: difference; service: root.service }
    ResearchDesk {
        id: desk
        service: root.service
        onChooseAnother: filePicker.open()
        onLocate: (unit, index) => {
            root.switchSection(2)
            root.pick({page:unit,index:index,code:"text"})
        }
    }
    function label(code) { return labels.label(code) }
    function location(n) {
        if (n === undefined || n < 0) return qsTranslate("MoRead", "文档级")
        return pdf ? qsTranslate("MoRead", "第 %1 页").arg(n+1) : qsTranslate("MoRead", "第 %1 节").arg(n+1)
    }
    function begin(owner, attached, path) {
        engine = owner
        fromReader = attached
        resetView()
        open()
        if (attached) service.inspectCurrent()
        else if (path) service.inspectFile(path)
    }
    function resetView() {
        switchSection(0)
        pressTarget.currentIndex = 0
        forceColor = false
        zoom = 1
        secret.clear()
        identity = ""
        includeMetadata.checked = false
        showEmbedded = showRevisions = false
    }
    function openSource(path) {
        if (busy) return
        resetView()
        fromReader = false
        service.inspectFile(path)
    }
    function switchSection(index, filter = "all") {
        selection = ({})
        expose = false
        filterIndex = 0
        section = index
        filterIndex = Math.max(0, filters.indexOf(filter))
        results.positionViewAtBeginning()
        summary.contentY = 0
    }
    function filtered() {
        const f = currentFilter
        if (!section) return []
        if (section === 2) {
            if (f === "layers") return (report.layers || []).map(d => ({ group:"layers", code:"layer", layer:d, page:-1 }))
            return objects.filter(d => f === "all" || d.kind === f || (f === "cover" && d.cover)
                                  || (f === "overprint" && d.overprint)
                                  || (f === "transparent" && (d.opacity < 1 || d.softMask || d.blend || d.mask)))
                          .map(d => ({ page:number, index:d.index, code:d.kind, box:d.box, obj:d }))
        }
        if (section === 4 && targetPress)
            return (press.issues || []).filter(d => d.profiles.includes(targetPress)
                && (f === "all" || (f === "printConflicts" ? d.severity === "conflict" : d.severity === "review")))
        if (section === 5) {
            if (f === "visualRisks") return visual.alerts || []
            if (f === "visualMissing") return visual.missing || []
            const rows = (comparison.rows || []).filter(d => f === "all" || f === d.code)
                    .map(d => ({ page:number, index:d.index, code:d.code, box:d.box }))
            return f === "all" ? (comparison.alerts || []).concat(rows) : rows
        }
        const items = section === 3 ? (visual.alerts || []).concat(report.findings || []) : (report.findings || [])
        return items.filter(d =>
            (section === 1 ? groups[1].includes(d.group) : section === 3 ? groups[3].includes(d.group) : d.group === "preflight")
            && (f === "all" || d.group === f || d.code === f))
    }
    function pick(entry) {
        if (busy) return
        expose = false
        selection = entry
        detailScroll.contentY = 0
        if (entry.page >= 0 && entry.page !== number) service.showPage(entry.page, plate)
        else revealPosition()
    }
    function pickFragment(index) {
        if (busy || index < 0 || index >= fragments.length) return
        const part = fragments[index]
        if (!part || part.length !== 2 || !Number.isInteger(part[0]) || !Number.isInteger(part[1]) ||
            part[0] < 0 || part[0] >= report.pages || part[1] < 0 || part[1] >= 3000) return
        pick({ page: part[0], index: part[1], fragment: index, group: selection.group,
               code: selection.code, facts: selection.facts, original: selection.original || selection })
    }
    function inspectCover(position) {
        if (busy || position < 0 || position >= covering.length) return
        const index = covering[position]
        if (!Number.isInteger(index) || index < 0 || !objects[index]?.cover) return
        pick({page: number, index: index, code: objects[index].kind, underlying: underlying,
              coverPosition: position, original: underlying.original || underlying})
    }
    function turn(n, ink = "") {
        if (!busy && n >= 0 && n < report.pages) {
            selection = ({})
            expose = false
            if (ink) forceColor = false
            service.showPage(n, ink)
        }
    }
    function revealPosition() {
        if (selection.page !== number) return
        if (!pdf && selection.index >= 0) flow.positionViewAtIndex(selection.index, ListView.Center)
        else if (pdf && (selected.box || selection.box)) {
            const b = selected.box || selection.box
            viewport.contentX = Math.max(0, Math.min(viewport.contentWidth - viewport.width,
                sheet.x + (b[0]+b[2]/2) * sheet.width - viewport.width/2))
            viewport.contentY = Math.max(0, Math.min(viewport.contentHeight - viewport.height,
                sheet.y + (b[1]+b[3]/2) * sheet.height - viewport.height/2))
        }
    }
    function detail(d) {
        const parts = []
        for (const key of ["font","size","color","background","contrast","opacity","mode","order","coverColor",
                           "coverage","affectedGlyphs","coverCount","visibleFraction","layer","paragraph","line","style","subtype","space","width","height","bits","dpi","paths","xref","count","field","origin","readOnly","required","passwordField","mask",
                           "blend","softMask","maskSource","overprint","overprintMode","strokeColor","lineWidth","scheme","bytes"]) {
            if (d[key] === undefined || d[key] === "") continue
            let value = d[key]
            if (key === "opacity" || key === "coverage" || key === "visibleFraction") value = Math.round(100*value)+"%"
            if (key === "origin") value = label(value)
            if (typeof value === "boolean") {
                if (!value) continue
                parts.push(label(key))
                continue
            }
            if (key === "size" || key === "lineWidth") value += " pt"
            if (key === "contrast") value += "∶1"
            parts.push(label(key)+" "+value)
        }
        if (d.box) parts.push("XYWH " + d.box.map(a => (100*a).toFixed(1)+"%").join("  "))
        return parts.join("   ·   ")
    }
    function layerVisible(layer) {
        return !!layer && (toggled.includes(layer.index) ? !layer.enabled : layer.enabled)
    }
    function rowInfo(entry) {
        if (entry.layer) return (layerVisible(entry.layer) ? qsTranslate("MoRead", "当前显示") : qsTranslate("MoRead", "当前隐藏"))
            + "  ·  " + (entry.layer.enabled ? qsTranslate("MoRead", "默认显示") : qsTranslate("MoRead", "默认隐藏")) + "  ·  " + entry.layer.name
        const obj = entry.obj || (entry.page === number && entry.index >= 0 ? objects[entry.index] : null)
        let value = location(entry.page)
        if (entry.group === "ocr" && entry.facts?.count)
            return value + "  ·  " + qsTranslate("MoRead", "%1 段检索文字").arg(entry.facts.count)
        if (entry.severity) value += "  ·  " + label(entry.severity === "conflict" ? "printConflicts" : "printManual")
        if (entry.index >= 0) value += "  ·  #" + (entry.index+1)
        if (entry.facts && entry.facts.fragments > 1)
            value += "  ·  " + qsTranslate("MoRead", "%1 个片段").arg(entry.facts.fragments)
        if (entry.facts && detail(entry.facts)) value += "  ·  " + detail(entry.facts)
        if (obj && obj.font) value += "  ·  " + obj.font
        if (obj && obj.size !== undefined) value += "  " + obj.size + " pt"
        if (obj && obj.color) value += "  ·  " + obj.color
        if (obj && obj.space) value += "  ·  " + obj.space
        if (obj && obj.width && obj.height) value += "  " + obj.width + "×" + obj.height
        return value
    }
    function spotLabel(i) {
        return qsTranslate("MoRead", "专色 %1").arg(i + 1) + (spotNames[i] ? "  ·  " + spotNames[i] : "")
    }
    function permissions() {
        const rows = []
        for (const k of ["print", "copy", "edit", "annotate", "fill", "assemble", "accessibility"]) {
            if (!pdf && sec[k] === undefined) continue
            let value = sec[k] === undefined ? label("unknown") : sec[k] ? qsTranslate("MoRead", "允许") : qsTranslate("MoRead", "受限")
            if (k === "print" && sec.print) value = sec.highPrint ? qsTranslate("MoRead", "允许高质量打印") : qsTranslate("MoRead", "仅低分辨率")
            rows.push({name:label(k), value:value, warn:sec[k] === false})
        }
        return rows
    }
    function signatureText() {
        if (sec.signatures === undefined) return qsTranslate("MoRead", "未检查")
        if (sec.signatures > 0) return qsTranslate("MoRead", "发现 %1 个签名值，未验证信任").arg(sec.signatures)
        if (sec.incompleteSignatures) return qsTranslate("MoRead", "签名值不完整")
        if (sec.signatureFields) return qsTranslate("MoRead", "%1 个空签名栏").arg(sec.signatureFields)
        return qsTranslate("MoRead", "未发现已签署字段")
    }
    function chooseCertificate() { pfxPicker.open() }
    function unlock() {
        if (busy) return
        service.unlock(secret.text, needsIdentity ? identity : "")
        secret.clear()
    }
    onClosed: {
        if (difference.visible) difference.close()
        if (desk.visible) desk.close()
        if (magnifier.visible) magnifier.close()
        if (engine) service.reset()
        secret.clear()
        identity = ""
        selection = ({})
    }
    Connections {
        target: root.service
        function onInkChanged() {
            if (root.visible && root.section === 4) Qt.callLater(() => results.positionViewAtBeginning())
        }
        function onPageChanged() {
            if (magnifier.visible) magnifier.close()
            root.expose = false
            viewport.contentX = viewport.contentY = 0
            flow.positionViewAtBeginning()
            Qt.callLater(() => { if (root.visible) root.revealPosition() })
        }
        function onReportChanged() {
            if (root.locked) Qt.callLater(() => secret.forceActiveFocus())
        }
        function onDetailReady(page, index, part, pixels) {
            if (!magnifier.visible || !root.visible || !root.canMagnify ||
                page !== root.number || index !== root.selected.index || part !== magnifier.part) return
            magnified.source = pixels
        }
    }
    Connections {
        target: root.engine
        function onBookChanged() { if (root.visible && root.fromReader) root.close() }
    }

    Popup {
        id: magnifier
        objectName: "inspectionMagnifier"
        anchors.centerIn: Overlay.overlay
        width: Math.min(840, root.width-24)
        height: Math.min(552, root.height-24)
        padding: 20
        modal: true
        focus: true
        property int part: -1
        readonly property int areas: (root.selected.riskAreas || []).length
        function showPart(which) {
            if (root.busy || !root.canMagnify || which < -1 || which >= areas) return
            if (!root.service.magnifyObject(root.selected.index, which)) return
            part = which
            magnified.source = ""
            if (!visible) open()
        }
        onClosed: { magnified.source = ""; part = -1 }
        background: Rectangle { color: Theme.surface; radius: 16; border.color: Theme.line }
        Overlay.modal: Rectangle { color: "#92202A26" }
        contentItem: ColumnLayout {
            spacing: 12
            RowLayout {
                Layout.fillWidth: true
                Heading {
                    text: qsTranslate("MoRead", "原页局部") + "   ·   " + root.location(root.number) + "   #" +
                          (root.selected.index >= 0 ? root.selected.index + 1 : "")
                }
                Small {
                    objectName: "inspectionDetailWhole"
                    visible: magnifier.areas > 0
                    enabled: !root.busy
                    text: magnifier.part < 0 ? qsTranslate("MoRead", "只看异常区域") : qsTranslate("MoRead", "查看整个对象")
                    onClicked: magnifier.showPart(magnifier.part < 0 ? 0 : -1)
                }
                IconButton {
                    objectName: "inspectionDetailClose"
                    buttonSize: 28; iconSize: 17; icon: "x"
                    tooltip: qsTranslate("MoRead", "关闭")
                    onClicked: magnifier.close()
                }
            }
            Rectangle {
                Layout.fillHeight: true
                Layout.minimumHeight: 54
                Layout.fillWidth: true
                color: Theme.surfaceAlt
                border.color: Theme.line
                radius: 10
                Image {
                    id: magnified
                    objectName: "inspectionDetailPixels"
                    anchors.fill: parent
                    anchors.margins: 12
                    fillMode: Image.PreserveAspectFit
                    smooth: true
                    cache: false
                }
                Copy {
                    anchors.centerIn: parent
                    width: parent.width-24
                    horizontalAlignment: Text.AlignHCenter
                    visible: magnified.status !== Image.Ready
                    text: root.service.message
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Hint {
                    text: root.busy ? root.service.message : magnifier.part < 0
                            ? qsTranslate("MoRead", "按默认图层绘制，保留原有批注和遮挡。")
                            : qsTranslate("MoRead", "异常区域 %1 / %2").arg(magnifier.part+1).arg(magnifier.areas)
                }
                IconButton {
                    visible: magnifier.part >= 0 && magnifier.areas > 1
                    buttonSize: 28; iconSize: 15; icon: "chevron_left"
                    tooltip: qsTranslate("MoRead", "上一处异常")
                    enabled: !root.busy && magnifier.part > 0
                    onClicked: magnifier.showPart(magnifier.part-1)
                }
                IconButton {
                    objectName: "inspectionDetailNext"
                    visible: magnifier.part >= 0 && magnifier.areas > 1
                    buttonSize: 28; iconSize: 15; icon: "chevron_right"
                    tooltip: qsTranslate("MoRead", "下一处异常")
                    enabled: !root.busy && magnifier.part+1 < magnifier.areas
                    onClicked: magnifier.showPart(magnifier.part+1)
                }
            }
            Heading { visible: !!root.excerpt; text: qsTranslate("MoRead", "文字对象内容") }
            ScrollView {
                id: detailText
                visible: !!root.excerpt
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(104, root.height*.21, plainText.implicitHeight+8)
                clip: true
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                Text {
                    id: plainText
                    objectName: "inspectionMagnifiedText"
                    width: detailText.availableWidth-12
                    textFormat: Text.PlainText
                    text: magnifier.visible && root.canMagnify ? root.excerpt : ""
                    wrapMode: Text.Wrap
                    font { family: Theme.uiFont; pixelSize: 25; weight: Font.DemiBold }
                    color: "#101817"
                }
            }
        }
    }
    Dialogs.FileDialog {
        id: filePicker
        title: qsTranslate("MoRead", "在隔离进程中检查文件")
        nameFilters: [qsTranslate("MoRead", "支持检查的文件 (*.pdf *.docx *.docm *.epub *.html *.htm *.xhtml *.txt *.md *.cbz *.cbr *.cb7)"),
                      qsTranslate("MoRead", "所有文件 (*)")]
        onAccepted: root.openSource(String(selectedFile))
    }
    Dialogs.FileDialog {
        id: proofPicker
        title: qsTranslate("MoRead", "选择 CMYK 输出设备配置")
        nameFilters: ["ICC (*.icc *.icm)"]
        onAccepted: {
            root.forceColor = false
            root.service.setProof(String(selectedFile),root.proof.intent ?? 1,root.proof.limit || 300,"Proof",false)
        }
    }
    Dialogs.FileDialog {
        id: pfxPicker
        title: qsTranslate("MoRead", "请选择收件人的 PFX 或 P12 证书")
        nameFilters: ["PKCS #12 (*.pfx *.p12)"]
        onAccepted: root.identity = String(selectedFile)
    }
    Dialogs.FileDialog {
        id: readingPicker
        property string kind: "docx"
        title: qsTranslate("MoRead", "导出筛选阅读副本")
        fileMode: Dialogs.FileDialog.SaveFile
        defaultSuffix: kind
        nameFilters: [kind.toUpperCase()+" (*."+kind+")"]
        onAccepted: root.service.exportReadingCopy(String(selectedFile),kind)
    }
    Dialogs.FileDialog {
        id: savePicker
        property bool filtered: false
        title: filtered ? qsTranslate("MoRead", "导出筛选后的文字") : qsTranslate("MoRead", "导出检查报告")
        fileMode: Dialogs.FileDialog.SaveFile
        defaultSuffix: filtered ? "txt" : "json"
        nameFilters: filtered ? ["TXT (*.txt)"] : ["JSON (*.json)"]
        onAccepted: {
            if (filtered) root.service.exportFiltered(String(selectedFile))
            else root.service.saveReport(String(selectedFile), includeMetadata.checked)
        }
    }

    component Copy: Text {
        textFormat: Text.PlainText
        font { family: Theme.uiFont; pixelSize: 13 }
        color: Theme.ink
        wrapMode: Text.Wrap
        Layout.fillWidth: true
    }
    component Hint: Copy { font.pixelSize: 12; color: root.muted; lineHeight: 1.22 }
    component Heading: Copy { font.pixelSize: 15; font.weight: Font.DemiBold; color: Theme.accent }
    component Divider: Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.line }
    component Small: PillButton { compact: true; primary: false; outline: true }
    component Pair: RowLayout {
        property string name
        property string value
        property bool warn: false
        Layout.fillWidth: true
        spacing: 12
        Hint {
            text: parent.name
            Layout.fillWidth: false
            Layout.preferredWidth: root.narrow ? 105 : 136
            Layout.alignment: Qt.AlignTop
        }
        Copy {
            text: parent.value || "—"
            color: parent.warn ? Theme.danger : Theme.ink
            font.pixelSize: 13
            wrapMode: Text.Wrap
        }
    }
    component Nav: Button {
        id: nav
        property bool selected: false
        implicitHeight: 34
        implicitWidth: caption.implicitWidth + 24
        contentItem: Text {
            id: caption
            text: nav.text
            textFormat: Text.PlainText
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            font { family: Theme.uiFont; pixelSize: 13; weight: nav.selected ? Font.DemiBold : Font.Normal }
            color: nav.selected ? "white" : Theme.inkSoft
        }
        background: Rectangle {
            color: nav.selected ? Theme.accent : nav.hovered ? Theme.bgDeep : "transparent"
            border.width: nav.visualFocus ? 2 : 0
            border.color: Theme.gold
            radius: 8
        }
    }

    contentItem: ColumnLayout {
        spacing: 0
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 22
            Layout.rightMargin: 15
            Layout.preferredHeight: root.compact ? 54 : 68
            spacing: 12
            Rectangle {
                implicitWidth: 36; implicitHeight: 36; radius: 11; color: Theme.accentSoft
                Icon { anchors.centerIn: parent; name: "scan_text"; color: Theme.accent; size: 22 }
            }
            Copy {
                text: qsTranslate("MoRead", "文档检查")
                font.pixelSize: 19
                font.weight: Font.DemiBold
                Layout.fillWidth: false
            }
            Copy {
                text: root.service.fileName
                elide: Text.ElideMiddle
                wrapMode: Text.NoWrap
                color: root.muted
                Layout.minimumWidth: 0
            }
            Small {
                objectName: "inspectionResearch"
                visible: root.service.canUseBody
                enabled: !root.busy
                text: qsTranslate("MoRead", "本地研读")
                onClicked: { if (root.service.prepareResearch()) desk.open() }
            }
            Small {
                objectName: "inspectionDifference"
                visible: root.pdf && root.sec.copy === true && root.sec.encryption === "none"
                enabled: !root.busy
                text: qsTranslate("MoRead", "比较 PDF")
                icon: root.narrow ? "" : "columns_2"
                onClicked: difference.open()
            }
            Small {
                objectName: "inspectionOpen"
                enabled: !root.busy && root.service.available
                text: qsTranslate("MoRead", "选择文件")
                icon: root.narrow ? "" : "folder_open"
                onClicked: filePicker.open()
            }
            PillButton {
                objectName: "inspectionExport"
                visible: root.ready
                compact: true
                enabled: !root.busy
                text: qsTranslate("MoRead", "导出…")
                icon: root.narrow ? "" : "upload"
                onClicked: exportOptions.open()
            }
            IconButton {
                objectName: "inspectionClose"
                icon: "x"; buttonSize: 32
                tooltip: qsTranslate("MoRead", "关闭")
                onClicked: root.close()
            }
        }
        Divider {}
        Rectangle {
            visible: root.busy
            Layout.fillWidth: true
            implicitHeight: 3
            color: Theme.accentSoft
            Rectangle {
                height: parent.height
                width: parent.width * Math.max(.025, root.service.progress/100)
                color: Theme.accent
            }
        }
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: !root.ready
            ColumnLayout {
                anchors.centerIn: parent
                width: Math.min(540, parent.width-64)
                spacing: 15
                Rectangle {
                    Layout.alignment: Qt.AlignHCenter
                    implicitWidth: 76; implicitHeight: 76; radius: 25; color: Theme.accentSoft
                    Icon { anchors.centerIn: parent; name: "scan_text"; color: Theme.accent; size: 38; visible: !root.busy }
                    BusyIndicator { anchors.centerIn: parent; running: root.busy; width: 44; height: 44 }
                }
                Heading {
                    horizontalAlignment: Text.AlignHCenter
                    font.pixelSize: 21
                    text: root.busy ? root.service.message : qsTranslate("MoRead", "打开前，先检查这份文件")
                }
                Copy {
                    horizontalAlignment: Text.AlignHCenter
                    lineHeight: 1.5
                    color: Theme.inkSoft
                    text: !root.service.available ? qsTranslate("MoRead", "缺少文档检查组件，未在主进程中打开文件")
                          : root.busy ? qsTranslate("MoRead", "检查在本机进行，不会写入书库或修改原件。")
                          : qsTranslate("MoRead", "拖入 PDF、DOCX、EPUB、HTML 或纯文本，检查安全权限、元数据、隐藏文字和可疑指令。也可查看漫画压缩包属性。")
                }
                PillButton {
                    Layout.alignment: Qt.AlignHCenter
                    enabled: root.service.available
                    text: root.busy ? qsTranslate("MoRead", "取消检查") : qsTranslate("MoRead", "选择本地文档")
                    onClicked: root.busy ? root.service.cancel() : filePicker.open()
                }
            }
            DropArea {
                anchors.fill: parent
                enabled: !root.busy && root.service.available
                onDropped: drop => {
                    if (drop.hasUrls && drop.urls.length === 1) {
                        root.openSource(String(drop.urls[0]))
                        drop.accept(Qt.CopyAction)
                    }
                }
            }
        }
        RowLayout {
            id: navigation
            Layout.fillWidth: true
            Layout.leftMargin: 15
            Layout.rightMargin: 15
            Layout.preferredHeight: root.compact ? 43 : 54
            visible: root.ready
            spacing: 4
            Repeater {
                model: [qsTranslate("MoRead", "安全与属性"), root.pdf ? qsTranslate("MoRead", "文字与遮挡") : qsTranslate("MoRead", "隐藏内容"),
                        qsTranslate("MoRead", "对象与图层"), (library.lite ? qsTranslate("MoRead", "指令与隐私") : qsTranslate("MoRead", "AI 与隐私")),
                        qsTranslate("MoRead", "印前分析"), qsTranslate("MoRead", "OCR 对照")]
                Nav {
                    required property string modelData
                    required property int index
                    objectName: "inspectionSection_" + index
                    text: modelData
                    selected: root.section === index
                    visible: index === 0 || ((!library.lite || index !== 5) && root.report.preview === true && root.sec.copy === true && (root.pdf || index < 4))
                    Layout.minimumWidth: 0
                    Layout.fillWidth: root.narrow
                    onClicked: root.switchSection(index)
                }
            }
            Item { Layout.fillWidth: true; visible: !root.narrow }
            Hint {
                visible: !root.narrow && root.report.checked > 0
                Layout.fillWidth: false
                text: qsTranslate("MoRead", "已检查 %1 / %2").arg(root.report.checked || 0).arg(root.report.pages || 0)
            }
        }
        Divider { visible: root.ready }
        RowLayout {
            visible: root.ready
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            spacing: 0
            Item {
                Layout.fillHeight: true
                Layout.preferredWidth: Math.round(root.width*(root.narrow ? .48 : .43))
                Layout.minimumHeight: 0
                clip: true
                Flickable {
                    id: summary
                    objectName: "inspectionSummary"
                    visible: root.section === 0
                    anchors.fill: parent
                    contentWidth: width
                    contentHeight: summaryCol.implicitHeight + 36
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {}
                    ColumnLayout {
                        id: summaryCol
                        x: 22; y: 18; width: parent.width-44
                        spacing: 10
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10
                            Heading { text: qsTranslate("MoRead", "文档安全属性") }
                            Copy {
                                Layout.fillWidth: false
                                text: root.report.format || ""
                                font.weight: Font.DemiBold
                                color: Theme.accent
                            }
                        }
                        Hint {
                            text: ((root.report.bytes || 0) < 1048576 ? ((root.report.bytes || 0)/1024).toFixed(1) + " KiB" : (root.report.bytes/1048576).toFixed(2) + " MiB") +
                                  (root.report.pages ? "   ·   " + (root.imagePage ? qsTranslate("MoRead", "共 %1 页") : qsTranslate("MoRead", "共 %1 节")).arg(root.report.pages) : "") +
                                  "   ·   " + qsTranslate("MoRead", "本地只读")
                        }
                        GridLayout {
                            visible: root.report.checked > 0
                            Layout.fillWidth: true
                            Layout.topMargin: 3
                            Layout.bottomMargin: 5
                            columns: 2
                            rowSpacing: 7
                            columnSpacing: 7
                            Repeater {
                                model: ["hidden","cover","prompt","sensitive"]
                                Button {
                                    id: stat
                                    required property string modelData
                                    readonly property int count: root.counts[modelData] || 0
                                    readonly property bool alert: modelData === "prompt" && count > 0
                                    objectName: "inspectionCount_" + modelData
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    implicitHeight: root.narrow ? 54 : 50
                                    padding: 10
                                    text: root.label(modelData) + " " + count
                                    contentItem: RowLayout {
                                        spacing: 5
                                        Hint { text: root.label(stat.modelData); color: stat.alert ? Theme.danger : Theme.inkSoft }
                                        Copy {
                                            Layout.fillWidth: false
                                            text: String(stat.count)
                                            font.pixelSize: 20; font.weight: Font.DemiBold
                                            color: stat.alert ? Theme.danger : stat.count ? root.amber : Theme.accent
                                        }
                                    }
                                    background: Rectangle {
                                        radius: 10
                                        color: stat.hovered ? Theme.accentSoft : stat.alert ? Theme.dangerSoft : stat.count ? root.warningBg : Theme.surfaceAlt
                                        border.color: stat.visualFocus ? Theme.accent : Theme.line
                                    }
                                    onClicked: root.switchSection(["prompt","sensitive"].includes(modelData) ? 3 : 1, modelData)
                                }
                            }
                        }
                        Small {
                            objectName: "inspectionCount_ocr"
                            visible: !!root.counts.ocr && root.sec.copy === true
                            Layout.fillWidth: true
                            text: qsTranslate("MoRead", "扫描检索层 · %1 段").arg(root.counts.ocr || 0)
                            onClicked: root.switchSection(1, "ocr")
                        }
                        Hint {
                            visible: !!root.counts.ocr && root.sec.copy === true
                            text: qsTranslate("MoRead", "页面上的字来自扫描图。另存的文字层用于搜索和选字，内容可能有识别误差。")
                        }
                        Repeater {
                            model: root.report.warnings || []
                            Hint { required property string modelData; text: root.label(modelData); color: root.amber }
                        }
                        Pair {
                            name: qsTranslate("MoRead", "访问状态")
                            value: root.sec.access === "password" ? qsTranslate("MoRead", "已用密码打开")
                                 : root.sec.access === "certificate" ? qsTranslate("MoRead", "已用证书打开") : root.label(root.sec.access)
                            warn: root.locked || root.sec.access === "unsupported"
                        }
                        Pair { name: qsTranslate("MoRead", "加密类型"); value: root.label(root.sec.encryption) }
                        Pair { name: qsTranslate("MoRead", "加密算法"); value: root.sec.algorithm || (root.sec.encryption === "none" ? "—" : root.label("unknown")) }
                        Pair { name: qsTranslate("MoRead", "数字签名"); value: root.signatureText() }
                        Pair { visible: !!root.sec.endRanges; name: qsTranslate("MoRead", "声明至文件尾"); value: String(root.sec.endRanges || 0) }
                        Pair { visible: !!root.sec.earlierRanges; name: qsTranslate("MoRead", "签名区间后有数据"); value: String(root.sec.earlierRanges || 0); warn: true }
                        Pair { visible: !!root.sec.invalidRanges; name: qsTranslate("MoRead", "异常签名区间"); value: String(root.sec.invalidRanges || 0); warn: true }
                        Pair { visible: !!root.sec.incompleteSignatures; name: qsTranslate("MoRead", "签名值不完整"); value: String(root.sec.incompleteSignatures || 0); warn: true }
                        Pair { visible: !!root.sec.timestamps; name: qsTranslate("MoRead", "文档时间戳"); value: String(root.sec.timestamps || 0) }
                        Pair { visible: !!root.sec.editPolicy; name: root.label("editPolicy"); value: root.sec.editPolicy || "" }
                        Repeater {
                            model: root.permissions()
                            Pair { required property var modelData; name: modelData.name; value: modelData.value; warn: modelData.warn }
                        }
                        Hint {
                            visible: !!root.sec.signatures
                            text: qsTranslate("MoRead", "这里只读取签名结构。区间声明不能证明签名有效。PDF 信任结果请查看「PDF 工具 → 签名」。")
                        }
                        Nav {
                            objectName: "inspectionAttachments"
                            visible: (root.report.embedded || []).length > 0
                            Layout.fillWidth: true
                            selected: root.showEmbedded
                            text: qsTranslate("MoRead", "内嵌文件与资源 · %1").arg((root.report.embedded || []).length)
                            Icon {
                                anchors { left: parent.left; leftMargin: 10; verticalCenter: parent.verticalCenter }
                                name: "chevron_right"; size: 14; rotation: root.showEmbedded ? 90 : 0
                                color: root.showEmbedded ? "white" : Theme.accent
                            }
                            onClicked: root.showEmbedded = !root.showEmbedded
                        }
                        Hint {
                            visible: root.showEmbedded
                            text: qsTranslate("MoRead", "只读取文件声明，未打开附件。扩展名和大小可能不准确。报告默认省略名称。")
                        }
                        Repeater {
                            model: root.showEmbedded ? root.report.embedded || [] : []
                            Pair {
                                required property var modelData
                                readonly property var flags: modelData.flags || []
                                name: root.label(modelData.origin) + " " + modelData.number
                                warn: flags.length > 0
                                value: [(root.report.attachmentNames || {})[String(modelData.number)] || "",
                                        modelData.bytes ? String(modelData.bytes) + " B" : "",
                                        modelData.xref ? "xref " + modelData.xref : ""].filter(Boolean).join("  ·  ")
                                       + (flags.length ? "\n" + flags.map(v => root.label(v)).join("  ·  ") : "")
                            }
                        }
                        Nav {
                            objectName: "inspectionRevisions"
                            visible: (root.report.revisionHistory || []).length > 0
                            Layout.fillWidth: true
                            selected: root.showRevisions
                            text: qsTranslate("MoRead", "增量修订记录 · %1").arg((root.report.revisionHistory || []).length)
                            Icon {
                                anchors { left: parent.left; leftMargin: 10; verticalCenter: parent.verticalCenter }
                                name: "chevron_right"; size: 14; rotation: root.showRevisions ? 90 : 0
                                color: root.showRevisions ? "white" : Theme.accent
                            }
                            onClicked: root.showRevisions = !root.showRevisions
                        }
                        Hint {
                            visible: root.showRevisions
                            text: qsTranslate("MoRead", "按交叉引用段统计对象编号。再次列出不一定代表内容变化。未读取历史正文。")
                        }
                        Repeater {
                            model: root.showRevisions ? root.report.revisionHistory || [] : []
                            Pair {
                                required property var modelData
                                name: "#" + modelData.number + "  " + root.label(modelData.layout)
                                value: qsTranslate("MoRead", "首次 %1 · 再次列出 %2 · 释放 %3\n起始偏移 %4 B")
                                      .arg(modelData.first).arg(modelData.repeated).arg(modelData.freed).arg(modelData.offset)
                            }
                        }
                        Divider { Layout.topMargin: 5 }
                        Heading { text: qsTranslate("MoRead", "文件与元数据") }
                        Pair { name: qsTranslate("MoRead", "文件修改时间"); value: root.report.modifiedUtc || "" }
                        Repeater {
                            model: Object.keys(root.report.metadata || ({}))
                            Pair {
                                required property string modelData
                                name: root.label(modelData)
                                warn: (root.report.flaggedMetadata || []).includes(modelData)
                                value: warn ? (library.lite ? qsTranslate("MoRead", "已隔离，可到「指令与隐私」查看") : qsTranslate("MoRead", "已隔离，可到「AI 与隐私」查看")) : (root.report.metadata || ({}))[modelData] || ""
                            }
                        }
                        Repeater {
                            model: Object.keys(root.report.facts || ({}))
                            Pair {
                                required property string modelData
                                readonly property var fact: (root.report.facts || ({}))[modelData]
                                name: root.label(modelData === "transparent" ? "transparentCount" : modelData)
                                value: typeof fact === "boolean" ? (fact ? qsTranslate("MoRead", "有") : qsTranslate("MoRead", "无")) : String(fact ?? "")
                            }
                        }
                    }
                }

                ColumnLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 18; anchors.rightMargin: 16
                    anchors.topMargin: 14; anchors.bottomMargin: 10
                    visible: root.section > 0
                    spacing: 9
                    Hint {
                        visible: !!text
                        text: root.section === 1 && root.currentFilter === "ocr" ?
                                qsTranslate("MoRead", "按页列出扫描检索层。选择一页可查看首段，逐段查看请用「对象与图层」。")
                            : root.section === 1 ? qsTranslate("MoRead", "遮挡按对象位置和绘制顺序推断。已删除的文字和被替换的图像像素无法恢复。")
                            : root.section === 2 ? qsTranslate("MoRead", "选择图层可切换预览。对象清单和检测结果始终基于文件的默认状态。")
                            : root.section === 3 ? qsTranslate("MoRead", "默认筛选已排除 %1 段文字，含未核对的检索层。指令和敏感信息请人工核对。").arg(root.report.quarantined || 0)
                            : root.section === 4 ? (root.targetPress
                                ? qsTranslate("MoRead", "按选定标准筛查常见冲突。结果不等于 ISO 合规认证，专色、陷印与印刷条件需人工核对。")
                                : qsTranslate("MoRead", "墨量按预览分辨率估算。PDF/X 声明不能证明合规。"))
                            : root.section === 5 ? qsTranslate("MoRead", "在本机按位置和文字对照，同时检查画面中的疑似指令和敏感信息。未匹配可能源于识别误差。")
                            : ""
                    }
                    RowLayout {
                        visible: root.section === 5
                        Layout.fillWidth: true
                        PillButton {
                            objectName: "inspectionCompare"
                            text: qsTranslate("MoRead", "对照本页")
                            compact: true
                            enabled: root.canCompare && !root.busy && root.comparison.checked === undefined
                            onClicked: root.service.compareVisible()
                        }
                        Small {
                            objectName: "inspectionCompareAll"
                            text: !root.visual.done ? qsTranslate("MoRead", "对照整份") :
                                  root.visual.done >= root.visual.total ? qsTranslate("MoRead", "已全部对照") : qsTranslate("MoRead", "对照剩余页")
                            enabled: !root.busy && root.service.ocrAvailable && !root.plate && !root.changedLayers
                                     && (root.visual.done || 0) < (root.visual.total || 0)
                            onClicked: root.service.compareAll()
                        }
                        Hint {
                            text: qsTranslate("MoRead", "已对照 %1 / %2 页").arg(root.visual.done || 0).arg(root.visual.total || 0)
                        }
                    }
                    RowLayout {
                        visible: root.section === 5
                        Layout.fillWidth: true
                        Hint {
                            text: !root.service.ocrAvailable ? qsTranslate("MoRead", "未安装本地文字识别组件")
                                : root.sec.encryption !== "none" ? qsTranslate("MoRead", "加密文档不参与 OCR")
                                : root.changedLayers ? qsTranslate("MoRead", "请恢复默认图层")
                                : root.plate ? qsTranslate("MoRead", "请切回原色")
                                : !root.canCompare ? qsTranslate("MoRead", "本页没有可对照的文字或图像")
                                : root.comparison.checked === undefined ? qsTranslate("MoRead", "尚未对照此页。")
                                : qsTranslate("MoRead", "吻合 %1 · 近似 %2 · 未印证 %3")
                                  .arg(root.comparison.exact).arg(root.comparison.approximate).arg(root.comparison.misses)
                        }
                    }
                    Hint {
                        visible: root.section === 5 && root.visual.done > 0
                        text: qsTranslate("MoRead", "整份累计 · 未印证 %1 项 · 画面风险 %2 项").arg(root.visual.misses || 0).arg(root.visual.riskCount || 0)
                              + (root.visual.withheld ? "\n" + qsTranslate("MoRead", "研读与导出已额外排除 %1 个重叠文字对象。").arg(root.visual.withheld) : "")
                        color: root.visual.riskCount ? Theme.danger : root.muted
                    }
                    CheckBox {
                        objectName: "inspectionConfirmedOnly"
                        visible: root.section === 5 && root.report.canConfirmText === true && root.visual.done > 0
                        enabled: !root.busy && root.visual.eligible > 0
                        checked: root.service.confirmedOnly
                        text: qsTranslate("MoRead", "研读和导出仅用 OCR 印证的正文")
                        font { family: Theme.uiFont; pixelSize: 13 }
                        onToggled: root.service.confirmedOnly = checked
                    }
                    Hint {
                        visible: root.section === 5 && root.service.confirmedOnly
                        text: qsTranslate("MoRead", "只用已对照页中的匹配文字，含吻合的扫描文字层。仍排除可疑和敏感片段。")
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        visible: root.section === 4
                        spacing: 3
                        Repeater {
                            model: ["", "C", "M", "Y", "K", "TAC"]
                            Nav {
                                required property string modelData
                                objectName: "inspectionPlate_" + modelData
                                text: modelData === "TAC" ? root.label("TAC") : modelData || qsTranslate("MoRead", "原色")
                                selected: root.plate === modelData
                                enabled: !root.busy && ((root.sec.copy === true && !root.spotUnavailable) || !modelData)
                                onClicked: root.turn(root.number, modelData)
                            }
                        }
                    }
                    RowLayout {
                        visible: root.section === 4 && root.spotNames.length > 0
                        Layout.fillWidth: true
                        ComboBox {
                            id: spotPicker
                            objectName: "inspectionSpot"
                            Layout.fillWidth: true; Layout.minimumWidth: 40
                            implicitHeight: 34
                            font { family: Theme.uiFont; pixelSize: 13 }
                            model: root.spotNames.map((value, i) => root.spotLabel(i))
                            currentIndex: root.spotIndex
                            enabled: !root.busy && root.sec.copy === true
                            displayText: root.spotIndex < 0 ? qsTranslate("MoRead", "查看本页专色版（%1）").arg(root.spotNames.length)
                                                           : root.spotLabel(root.spotIndex)
                            Accessible.name: qsTranslate("MoRead", "本页专色版")
                            onActivated: index => root.turn(root.number, "S" + index)
                        }
                    }
                    Hint {
                        visible: root.section === 4 && (root.spotUnavailable || root.spotNames.length > 0)
                        color: root.spotUnavailable ? root.amber : root.muted
                        text: root.spotUnavailable ? qsTranslate("MoRead", "专色资源不可读或超过 16 个，本页停用独立分色。")
                            : qsTranslate("MoRead", "专色浓度以灰度表示。四色总墨量不含独立专色，软打样使用替代色。")
                    }
                    RowLayout {
                        visible: root.section === 4 && !root.targetPress && root.pdf && root.sec.copy === true &&
                                 root.sec.encryption === "none" && root.report.pages <= 5000
                        Layout.fillWidth: true
                        Small {
                            objectName: "inspectionMeasureInks"
                            text: !root.survey.done ? qsTranslate("MoRead", "整份墨量筛查")
                                : root.survey.done < root.survey.total ? qsTranslate("MoRead", "继续测量")
                                : qsTranslate("MoRead", "已完成筛查")
                            enabled: !root.busy && !root.changedLayers && (root.survey.done || 0) < root.report.pages
                            onClicked: root.service.measureInks()
                        }
                        Hint {
                            color: root.overPages.length ? root.amber : root.muted
                            text: root.changedLayers ? qsTranslate("MoRead", "请先恢复默认图层")
                                : root.survey.done ? qsTranslate("MoRead", "峰值 %1% · 超过 %2% 的有 %3 页")
                                    .arg(root.survey.peakInk || 0).arg(root.survey.limit || 300).arg(root.overPages.length)
                                : qsTranslate("MoRead", "按默认图层统计，读数随报告导出")
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        visible: root.section === 4
                        ComboBox {
                            id: pressTarget
                            objectName: "inspectionPressTarget"
                            model: [root.label("preflightAll"), "PDF/X-1a", "PDF/X-3", "PDF/X-4"]
                            Layout.preferredWidth: root.targetPress ? 132 : 174
                            implicitHeight: 34
                            font { family: Theme.uiFont; pixelSize: 13 }
                            Accessible.name: qsTranslate("MoRead", "印前预检目标")
                            onActivated: root.switchSection(4)
                        }
                        Hint {
                            objectName: "inspectionPressSummary"
                            text: root.targetPress
                                ? qsTranslate("MoRead", "冲突 %1 项 · 待核对 %2 项").arg(root.pressCounts.conflict || 0).arg(root.pressCounts.review || 0)
                                : qsTranslate("MoRead", "可选择 PDF/X 预检目标")
                            color: root.pressCounts.conflict ? Theme.danger : root.muted
                        }
                    }
                    Hint {
                        visible: root.section === 4 && !!root.targetPress && root.press.incomplete === true
                        text: root.press.truncated ? qsTranslate("MoRead", "预检明细已截断，计数包含未列出的项目。")
                             : qsTranslate("MoRead", "仅完成部分检查，请查看安全与属性中的提示。")
                        color: root.amber
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        ComboBox {
                            id: groupPicker
                            objectName: "inspectionFilter"
                            Layout.fillWidth: true
                            Layout.preferredWidth: 1
                            implicitHeight: 34
                            model: root.filters.map(code => code === "all" ? qsTranslate("MoRead", "全部类别")
                                : code === "layers" && root.section === 2 ? qsTranslate("MoRead", "全部图层")
                                : code === "transparent" ? qsTranslate("MoRead", "透明对象") : root.label(code))
                            currentIndex: root.filterIndex
                            font { family: Theme.uiFont; pixelSize: 13 }
                            Accessible.name: qsTranslate("MoRead", "检查类别")
                            background: Rectangle {
                                radius: 8
                                color: Theme.surfaceAlt
                                border.color: groupPicker.activeFocus ? Theme.accent : Theme.line
                            }
                            onActivated: index => {
                                root.filterIndex = index
                                root.selection = ({})
                                root.expose = false
                                results.positionViewAtBeginning()
                            }
                        }
                        Hint {
                            Layout.fillWidth: false
                            text: qsTranslate("MoRead", "%1 项").arg(root.entries.length)
                        }
                    }
                    ListView {
                        id: results
                        objectName: "inspectionResults"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.minimumHeight: 0
                        clip: true
                        spacing: 5
                        model: root.entries
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar {}
                        header: ColumnLayout {
                            width: results.width - 13
                            spacing: 6
                            visible: root.section === 4 && !root.targetPress
                            height: visible ? implicitHeight : 0
                            Hint {
                                objectName: "inspectionInkSummary"
                                visible: !!root.survey.done
                                text: qsTranslate("MoRead", "已测量 %1 / %2 页 · 含专色 %3 页 · 无法分色 %4 页")
                                    .arg(root.survey.measured || 0).arg(root.survey.total || 0)
                                    .arg(root.survey.spotPages || 0).arg((root.survey.unavailable || []).length)
                                color: (root.survey.unavailable || []).length ? root.amber : root.muted
                            }
                            ComboBox {
                                objectName: "inspectionInkJump"
                                visible: root.overPages.length > 0
                                enabled: !root.busy && !root.changedLayers
                                Layout.fillWidth: true; Layout.minimumWidth: 60
                                implicitHeight: 34
                                font { family: Theme.uiFont; pixelSize: 13 }
                                model: root.overPages.map(n => root.location(n))
                                displayText: qsTranslate("MoRead", "定位超限页并查看四色总墨量")
                                Accessible.name: displayText
                                onActivated: index => root.turn(root.overPages[index],"TAC")
                            }
                            Pair {
                                name: qsTranslate("MoRead", "分色依据")
                                value: root.proof.custom ? qsTranslate("MoRead", "自选 CMYK 配置，仅用于预览")
                                     : root.facts.managedCMYK ? qsTranslate("MoRead", "文档内嵌 CMYK ICC") : qsTranslate("MoRead", "设备 CMYK 模拟")
                            }
                            Pair { name: root.label("outputProfile"); value: root.facts.outputProfile || "—" }
                            Pair {
                                visible: !!root.facts.iccSpace
                                name: qsTranslate("MoRead", "配置属性")
                                value: [root.facts.iccSpace, root.facts.iccClass, root.facts.iccVersion, root.facts.iccPCS].filter(Boolean).join(" · ")
                            }
                            Pair {
                                name: qsTranslate("MoRead", "PDF/X 声明")
                                value: root.press.declaration || qsTranslate("MoRead", "未发现")
                            }
                            Repeater {
                                model: root.section === 4 && !root.targetPress ? ["mediabox","cropbox","trimbox","bleedbox","artbox"] : []
                                Pair {
                                    required property string modelData
                                    name: root.label(modelData)
                                    value: root.page[modelData] && (root.page.explicitBoxes || []).includes(modelData)
                                           ? root.page[modelData].join(" × ") + " mm" : qsTranslate("MoRead", "未单独设置")
                                }
                            }
                            Pair { name: root.label("icc"); value: (root.report.facts || {}).icc ? qsTranslate("MoRead", "有") : qsTranslate("MoRead", "未发现") }
                            Pair { name: root.label("transparentCount"); value: String((root.report.facts || {}).transparent || 0) }
                            Heading { text: qsTranslate("MoRead", "字体资源 · %1").arg((root.report.fonts || []).length) }
                            Repeater {
                                model: root.section === 4 && !root.targetPress ? (root.report.fonts || []).slice(0, 80) : []
                                Pair {
                                    required property var modelData
                                    name: modelData.name
                                    value: modelData.format + " · " + (modelData.embedded ? qsTranslate("MoRead", "已嵌入") : qsTranslate("MoRead", "未嵌入"))
                                         + (modelData.subset ? " · " + qsTranslate("MoRead", "子集") : "")
                                         + (modelData.encoding && modelData.encoding !== "n/a" ? " · " + modelData.encoding : "")
                                         + (modelData.toUnicode === true ? " · ToUnicode" :
                                            modelData.toUnicode === false ? qsTranslate("MoRead", " · 未声明 ToUnicode") : "")
                                         + (modelData.canEmbedBase ? qsTranslate("MoRead", " · 归档时可补嵌") : "")
                                    warn: !modelData.embedded
                                }
                            }
                            Hint { visible: (root.report.fonts || []).length > 80; text: qsTranslate("MoRead", "此处列出前 80 项，其余请查看 JSON 报告。") }
                            Heading { text: root.label("preflight"); Layout.topMargin: 6; Layout.bottomMargin: 6 }
                        }
                        delegate: Button {
                            id: resultRow
                            required property var modelData
                            required property int index
                            objectName: "inspectionRow_" + index
                            readonly property bool chosen: (root.selection.original || root.selection) === modelData
                            readonly property bool alert: modelData.group === "prompt" || modelData.severity === "conflict"
                            width: results.width - 10
                            height: 63
                            padding: 10
                            enabled: !root.busy
                            text: root.label(modelData.code) + " · " + root.rowInfo(modelData)
                            contentItem: RowLayout {
                                spacing: 10
                                Rectangle {
                                    Layout.preferredWidth: 4
                                    Layout.preferredHeight: 32
                                    radius: 2
                                    color: resultRow.alert ? Theme.danger
                                         : resultRow.chosen || resultRow.modelData.group === "ocr"
                                           || ["scanMatch","match"].includes(resultRow.modelData.code) ? Theme.accent : Theme.gold
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 3
                                    Copy {
                                        text: root.label(resultRow.modelData.code)
                                        font.weight: Font.DemiBold
                                        color: resultRow.alert ? Theme.danger : Theme.ink
                                        elide: Text.ElideRight; wrapMode: Text.NoWrap
                                    }
                                    Hint {
                                        text: root.rowInfo(resultRow.modelData)
                                        elide: Text.ElideRight; wrapMode: Text.NoWrap
                                    }
                                }
                                Icon { name: "chevron_right"; size: 15; color: Theme.muted }
                            }
                            background: Rectangle {
                                radius: 9
                                color: resultRow.chosen ? Theme.accentSoft : resultRow.hovered ? Theme.bgDeep : Theme.surfaceAlt
                                border.color: resultRow.chosen || resultRow.visualFocus ? Theme.accent : Theme.line
                            }
                            onClicked: root.pick(modelData)
                        }
                        footer: Hint {
                            width: results.width - 12
                            visible: !results.count
                            topPadding: 15
                            text: root.section === 5 && root.comparison.checked === undefined
                                  ? qsTranslate("MoRead", "尚未对照此页。")
                                  : qsTranslate("MoRead", "当前范围内没有匹配项。")
                        }
                    }
                }
            }
            Rectangle { Layout.fillHeight: true; implicitWidth: 1; color: Theme.line }
            Rectangle {
                Layout.fillHeight: true
                Layout.fillWidth: true
                Layout.minimumHeight: 0
                Layout.minimumWidth: 0
                color: "#ECE9E0"
                clip: true
                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: root.narrow ? 10 : 16
                    spacing: 10
                    visible: root.report.preview === true
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 4
                        IconButton {
                            objectName: "inspectionPrevious"
                            icon: "chevron_left"; buttonSize: 30; iconSize: 16
                            tooltip: qsTranslate("MoRead", "上一页或上一节")
                            enabled: root.number > 0 && !root.busy
                            onClicked: root.turn(root.number-1, root.plate)
                        }
                        TextField {
                            id: pageEdit
                            objectName: "inspectionPageNumber"
                            implicitWidth: 48; implicitHeight: 30
                            font { family: Theme.uiFont; pixelSize: 13 }
                            horizontalAlignment: TextInput.AlignHCenter
                            text: String(Math.max(1, root.number+1))
                            enabled: !root.busy
                            validator: IntValidator { bottom: 1; top: Math.max(1, root.report.pages || 0) }
                            selectByMouse: true
                            Accessible.name: qsTranslate("MoRead", "页码或章节序号")
                            onAccepted: {
                                root.turn(Number(text)-1, root.plate)
                                focus = false
                            }
                            onActiveFocusChanged: if (!activeFocus) text = Qt.binding(() => String(Math.max(1, root.number+1)))
                            background: Rectangle { color: Theme.surface; radius: 7; border.color: pageEdit.activeFocus ? Theme.accent : Theme.line }
                        }
                        Hint { Layout.fillWidth: false; text: "/ " + String(root.report.pages || 0) }
                        IconButton {
                            objectName: "inspectionNext"
                            icon: "chevron_right"; buttonSize: 30; iconSize: 16
                            tooltip: qsTranslate("MoRead", "下一页或下一节")
                            enabled: root.number < (root.report.pages || 0)-1 && !root.busy
                            onClicked: root.turn(root.number+1, root.plate)
                        }
                        Item { Layout.fillWidth: true }
                        IconButton {
                            icon: "minus"; buttonSize: 28; iconSize: 16
                            tooltip: qsTranslate("MoRead", "缩小")
                            enabled: root.zoom > 1
                            onClicked: { root.zoom = Math.max(1, root.zoom-.5); Qt.callLater(root.revealPosition) }
                        }
                        IconButton {
                            icon: "plus"; buttonSize: 28; iconSize: 16
                            tooltip: qsTranslate("MoRead", "放大")
                            enabled: root.zoom < (root.imagePage ? 4 : 2)
                            onClicked: { root.zoom += .5; Qt.callLater(root.revealPosition) }
                        }
                        Nav {
                            objectName: "inspectionForce"
                            selected: root.forceColor
                            visible: root.sec.copy === true
                            enabled: !root.busy && (!root.pdf || !!root.service.revealedImage)
                            text: qsTranslate("MoRead", "强制显色")
                            onClicked: root.forceColor = !root.forceColor
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        visible: root.changedLayers
                        Hint { text: qsTranslate("MoRead", "预览中已切换 %1 个图层，原件不变。").arg(root.toggled.length) }
                        Small {
                            objectName: "inspectionRestoreLayers"
                            text: qsTranslate("MoRead", "恢复默认图层")
                            enabled: !root.busy
                            onClicked: root.service.toggleLayer(-1)
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        visible: root.section === 4 && root.pdf && root.sec.copy === true
                        enabled: !root.busy
                        spacing: 5
                        Nav {
                            objectName: "inspectionProofFile"
                            text: qsTranslate("MoRead", "选择 ICC")
                            onClicked: proofPicker.open()
                        }
                        Nav {
                            objectName: "inspectionProof"
                            text: qsTranslate("MoRead", "软打样")
                            selected: root.plate === "Proof"
                            enabled: root.proof.available === true
                            onClicked: root.turn(root.number, "Proof")
                        }
                        ComboBox {
                            id: renderingIntent
                            objectName: "inspectionProofIntent"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 68
                            Layout.preferredWidth: 98
                            implicitHeight: 34
                            visible: root.plate !== "TAC"
                            enabled: root.proof.available === true
                            model: [qsTranslate("MoRead", "感知"),qsTranslate("MoRead", "相对色度"),
                                    qsTranslate("MoRead", "饱和度"),qsTranslate("MoRead", "绝对色度")]
                            currentIndex: root.proof.intent ?? 1
                            font { family: Theme.uiFont; pixelSize: 12 }
                            Accessible.name: qsTranslate("MoRead", "打样显示意图")
                            onActivated: index => {
                                root.forceColor = false
                                root.service.setProof("",index,root.proof.limit || 300,"Proof",false)
                            }
                        }
                        SpinBox {
                            objectName: "inspectionInkLimit"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 85
                            Layout.preferredWidth: 120
                            implicitHeight: 34
                            visible: root.plate === "TAC"
                            from: 100; to: 400; stepSize: 10
                            value: root.proof.limit || 300
                            font { family: Theme.uiFont; pixelSize: 13 }
                            Accessible.name: qsTranslate("MoRead", "总墨量警戒值（百分比）")
                            textFromValue: value => String(value) + "%"
                            onValueModified: root.service.setProof("",root.proof.intent ?? 1,value,"TAC",false)
                        }
                        Nav {
                            objectName: "inspectionProofReset"
                            visible: !!root.proof.custom || (root.proof.limit || 300) !== 300 || (root.proof.intent ?? 1) !== 1
                            text: qsTranslate("MoRead", "复位")
                            onClicked: root.service.setProof("",1,300,"",true)
                        }
                    }
                    Hint {
                        visible: root.section === 4 && !!root.proof.available
                        maximumLineCount: 2; elide: Text.ElideRight
                        text: [root.proof.custom ? qsTranslate("MoRead", "预览配置") : qsTranslate("MoRead", "文档内嵌 CMYK ICC"),
                               root.proof.name || "", "ICC " + (root.proof.version || "")].filter(Boolean).join("  ·  ")
                    }
                    Hint {
                        objectName: "inspectionInkValues"
                        visible: !!root.plate
                        color: root.plate === "TAC" && root.page.overLimit > 0 ? Theme.danger : root.muted
                        text: root.plate === "TAC"
                            ? qsTranslate("MoRead", "总墨量峰值 %1%   ·   超过 %2% 的面积占 %3%（红色）")
                              .arg(root.page.peakInk || 0).arg(root.page.inkLimit || 300).arg(root.page.overLimit || 0)
                            : root.plate === "Proof"
                            ? qsTranslate("MoRead", "以所选意图将模拟四色转换到 sRGB 显示，实际印刷效果需核对打样。")
                            : qsTranslate("MoRead", "%1 版平均覆盖率 %2% · 峰值 %3% · 着墨面积 %4%")
                              .arg(root.spotIndex < 0 ? root.plate : qsTranslate("MoRead", "专色 %1").arg(root.spotIndex + 1))
                              .arg(root.page.averageInk || 0).arg(root.page.peakCoverage || 0).arg(root.page.inkArea || 0)
                    }
                    Hint {
                        visible: !root.pdf && !!root.page.name
                        text: root.page.name || ""
                        maximumLineCount: 1; elide: Text.ElideMiddle
                    }
                    Flickable {
                        id: viewport
                        objectName: "inspectionViewport"
                        Layout.fillHeight: true
                        Layout.fillWidth: true
                        Layout.minimumHeight: 0
                        visible: root.imagePage
                        contentWidth: Math.max(width, sheet.width)
                        contentHeight: Math.max(height, sheet.height)
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.horizontal: ScrollBar {}
                        ScrollBar.vertical: ScrollBar {}
                        Image {
                            id: sheet
                            objectName: "inspectionPreview"
                            readonly property real ratio: (root.page.width || 1)/(root.page.height || 1)
                            width: Math.max(1, Math.min(viewport.width, viewport.height*ratio))*root.zoom
                            height: width / ratio
                            x: Math.max(0, (viewport.contentWidth - width)/2)
                            y: Math.max(0, (viewport.contentHeight - height)/2)
                            source: root.forceColor && root.service.revealedImage ? root.service.revealedImage : root.service.image
                            cache: false
                            smooth: true
                            Rectangle {
                                readonly property var area: root.selected.box || root.selection.box || [0,0,0,0]
                                visible: root.selection.page === root.number && !!(root.selected.box || root.selection.box)
                                x: area[0]*sheet.width-2
                                y: area[1]*sheet.height-2
                                width: Math.max(7, area[2]*sheet.width+4)
                                height: Math.max(7, area[3]*sheet.height+4)
                                color: "#20FCBB3B"
                                border.width: 2; border.color: "#B34621"; radius: 3
                            }
                            Repeater {
                                model: root.selected.riskAreas || []
                                delegate: Rectangle {
                                    required property var modelData
                                    x: modelData[0]*sheet.width
                                    y: modelData[1]*sheet.height
                                    width: Math.max(2,modelData[2]*sheet.width)
                                    height: Math.max(2,modelData[3]*sheet.height)
                                    color: "#36ED542F"
                                    border.width: 1
                                    border.color: "#DA4823"
                                }
                            }
                            TapHandler {
                                enabled: !root.busy && root.sec.copy === true
                                onTapped: eventPoint => {
                                    const x = eventPoint.position.x/sheet.width, y = eventPoint.position.y/sheet.height
                                    let best = null, area = 1e6
                                    for (const obj of root.objects) {
                                        const b = obj.box
                                        if (!b || x < b[0] || x > b[0]+b[2] || y < b[1] || y > b[1]+b[3]) continue
                                        if (area > b[2]*b[3]) { best = obj; area = b[2]*b[3] }
                                    }
                                    if (best) root.pick({page:root.number, index:best.index, code:best.kind})
                                }
                            }
                        }
                    }
                    ListView {
                        id: flow
                        objectName: "inspectionFlow"
                        Layout.fillHeight: true
                        Layout.fillWidth: true
                        Layout.minimumHeight: 0
                        visible: !root.imagePage
                        clip: true
                        spacing: 5
                        model: root.pdf ? [] : root.objects
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar {}
                        delegate: Rectangle {
                            id: run
                            required property var modelData
                            required property int index
                            readonly property bool hidden: !!modelData.reasons || modelData.kind === "alternative"
                            readonly property bool masked: modelData.suspect === true || modelData.sensitive === true
                            width: flow.width - 10
                            implicitHeight: content.implicitHeight + 20
                            color: hidden && root.forceColor ? root.warningBg : Theme.surface
                            border.color: index === root.selected.index ? Theme.accent : Theme.line
                            border.width: index === root.selected.index ? 2 : 1
                            radius: 8
                            Copy {
                                id: content
                                x: 12; y: 10; width: parent.width-24
                                text: run.masked ? qsTranslate("MoRead", "已隔离，点击后可单独查看")
                                    : run.hidden && !root.forceColor ? qsTranslate("MoRead", "隐藏内容 · 开启强制显色查看")
                                    : run.modelData.text || ""
                                color: run.masked ? Theme.danger : run.hidden && !root.forceColor ? root.muted : "#131B16"
                                font.pixelSize: Math.round((root.forceColor ? 16 : 14)*root.zoom)
                                maximumLineCount: 32; elide: Text.ElideRight
                            }
                            TapHandler {
                                onTapped: root.pick({page:root.number, index:run.index, code:run.modelData.kind})
                            }
                        }
                    }
                    Rectangle {
                        visible: !!root.selection.code
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.min(Math.max(88, details.implicitHeight + 20), root.compact ? 110 : 182)
                        color: Theme.surface
                        border.color: Theme.line
                        radius: 10
                        Flickable {
                            id: detailScroll
                            anchors.fill: parent
                            anchors.margins: 10
                            clip: true
                            boundsBehavior: Flickable.StopAtBounds
                            contentWidth: width
                            contentHeight: details.implicitHeight
                            ScrollBar.vertical: ScrollBar {}
                            ColumnLayout {
                                id: details
                                width: parent.width - 8
                                spacing: 5
                                RowLayout {
                                    Layout.fillWidth: true
                                    Copy {
                                        font.weight: Font.DemiBold
                                        text: root.label(root.selection.code) + (root.selected.index >= 0 ? "  #" + (root.selected.index+1) : "")
                                    }
                                    Small {
                                        objectName: "inspectionMagnify"
                                        visible: root.canMagnify
                                        enabled: !root.busy
                                        text: qsTranslate("MoRead", "局部放大")
                                        onClicked: magnifier.showPart(-1)
                                    }
                                    Small {
                                        objectName: "inspectionToggleLayer"
                                        visible: !!root.selection.layer
                                        enabled: !root.busy
                                        text: root.layerVisible(root.selection.layer) ? qsTranslate("MoRead", "隐藏此层") : qsTranslate("MoRead", "显示此层")
                                        onClicked: {
                                            root.forceColor = false
                                            root.service.toggleLayer(root.selection.layer.index)
                                        }
                                    }
                                    Small {
                                        objectName: "inspectionReveal"
                                        visible: !!root.excerpt && root.quarantined
                                        text: root.expose ? qsTranslate("MoRead", "收起原文") : qsTranslate("MoRead", "查看原文")
                                        onClicked: root.expose = !root.expose
                                    }
                                    IconButton {
                                        buttonSize: 26; iconSize: 15; icon: "x"
                                        tooltip: qsTranslate("MoRead", "收起详情")
                                        onClicked: { root.selection = ({}); root.expose = false }
                                    }
                                }
                                RowLayout {
                                    visible: root.covering.length > 0
                                    Layout.fillWidth: true
                                    spacing: 5
                                    Small {
                                        objectName: "inspectionCoverObject"
                                        text: root.selection.underlying ? qsTranslate("MoRead", "返回被遮挡文字")
                                                                        : qsTranslate("MoRead", "查看遮挡对象")
                                        enabled: !root.busy
                                        onClicked: root.selection.underlying ? root.pick(root.underlying) : root.inspectCover(0)
                                    }
                                    Hint {
                                        text: root.selection.underlying
                                            ? qsTranslate("MoRead", "对象 %1 / %2").arg(root.selection.coverPosition + 1).arg(root.covering.length)
                                            : qsTranslate("MoRead", "红色框标出疑似遮挡区域")
                                    }
                                    IconButton {
                                        visible: !!root.selection.underlying && root.covering.length > 1
                                        icon: "chevron_left"; buttonSize: 26; iconSize: 15
                                        tooltip: qsTranslate("MoRead", "上一处遮挡")
                                        enabled: !root.busy && root.selection.coverPosition > 0
                                        onClicked: root.inspectCover(root.selection.coverPosition - 1)
                                    }
                                    IconButton {
                                        objectName: "inspectionNextCover"
                                        visible: !!root.selection.underlying && root.covering.length > 1
                                        icon: "chevron_right"; buttonSize: 26; iconSize: 15
                                        tooltip: qsTranslate("MoRead", "下一处遮挡")
                                        enabled: !root.busy && root.selection.coverPosition + 1 < root.covering.length
                                        onClicked: root.inspectCover(root.selection.coverPosition + 1)
                                    }
                                }
                                RowLayout {
                                    visible: root.fragments.length > 1
                                    Layout.fillWidth: true
                                    spacing: 4
                                    Hint {
                                        objectName: "inspectionFragmentPosition"
                                        text: root.fragments.length < 2 ? "" :
                                            qsTranslate("MoRead", "片段 %1 / %2").arg(root.fragment + 1).arg(root.selection.facts.fragments)
                                            + (root.fragments.length < root.selection.facts.fragments
                                               ? qsTranslate("MoRead", " · 仅可定位前 64 个") : "")
                                    }
                                    IconButton {
                                        objectName: "inspectionPreviousFragment"
                                        icon: "chevron_left"; buttonSize: 26; iconSize: 15
                                        tooltip: qsTranslate("MoRead", "查看上一个命中片段")
                                        enabled: !root.busy && root.fragment > 0
                                        onClicked: root.pickFragment(root.fragment - 1)
                                    }
                                    IconButton {
                                        objectName: "inspectionNextFragment"
                                        icon: "chevron_right"; buttonSize: 26; iconSize: 15
                                        tooltip: qsTranslate("MoRead", "查看下一个命中片段")
                                        enabled: !root.busy && root.fragment + 1 < root.fragments.length
                                        onClicked: root.pickFragment(root.fragment + 1)
                                    }
                                }
                                Copy {
                                    objectName: "inspectionExcerpt"
                                    visible: !!text
                                    font.pixelSize: 15
                                    font.weight: Font.DemiBold
                                    text: root.excerpt && root.quarantined && !root.expose
                                          ? qsTranslate("MoRead", "此段已隔离，不进入筛选文本。") : root.excerpt
                                }
                                Hint { visible: !!text; text: root.detail(root.selected) || root.detail(root.selection.facts || ({})) || root.rowInfo(root.selection) }
                                Hint {
                                    visible: !!root.selected.reasons
                                    color: root.selected.reasons?.length === 1 && root.selected.reasons[0] === "scanText" ? Theme.accent : root.amber
                                    text: (root.selected.reasons || []).map(k => root.label(k)).join(" · ")
                                }
                            }
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        visible: !root.compact || root.fromReader
                        Hint {
                            maximumLineCount: 2; elide: Text.ElideRight
                            text: root.plate === "Proof" ? qsTranslate("MoRead", "屏幕软打样")
                                : root.spotIndex >= 0 ? root.spotLabel(root.spotIndex)
                                : root.plate ? qsTranslate("MoRead", "模拟分色 · %1").arg(root.plate)
                                : root.forceColor ? qsTranslate("MoRead", "高对比度预览，原件未变")
                                : root.comic ? qsTranslate("MoRead", "图像预览 · %1 × %2 px").arg(root.page.width || 0).arg(root.page.height || 0)
                                : root.pdf ? qsTranslate("MoRead", "原色预览 · %1 × %2 pt").arg(root.page.widthPt || 0).arg(root.page.heightPt || 0)
                                : qsTranslate("MoRead", "按文档结构显示文字片段")
                        }
                        Small {
                            objectName: "inspectionLocate"
                            visible: root.service.attached && root.pdf && !root.engine.pdfPasswordRequired && root.number >= 0
                            text: qsTranslate("MoRead", "在书中定位")
                            onClicked: { root.engine.jumpToPage(root.number); root.close() }
                        }
                    }
                }

                Flickable {
                    anchors.fill: parent
                    visible: !root.report.preview
                    contentHeight: Math.max(height, gate.implicitHeight+36)
                    contentWidth: width
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {}
                    ColumnLayout {
                        id: gate
                        anchors.centerIn: parent
                        width: Math.min(386, parent.width - 42)
                        spacing: 13
                        Icon {
                            Layout.alignment: Qt.AlignHCenter
                            name: root.locked ? "file_text" : "info"
                            color: Theme.accent
                            size: 32
                        }
                        Heading {
                            horizontalAlignment: Text.AlignHCenter
                            text: root.report.format === "CBZ" && !root.locked ? qsTranslate("MoRead", "压缩包清单") : root.label(root.sec.access)
                        }
                        Copy {
                            horizontalAlignment: Text.AlignHCenter
                            text: root.needsIdentity ? qsTranslate("MoRead", "请选择为此文件授权的收件人证书。证书须包含私钥，仅用于本次本地打开。")
                                : root.locked ? qsTranslate("MoRead", "输入正确密码后才能读取页面和隐藏内容。密码不会写入报告。")
                                : qsTranslate("MoRead", "未检查正文。请查看文件属性和可用范围。")
                        }
                        Small {
                            visible: root.needsIdentity
                            Layout.alignment: Qt.AlignHCenter
                            text: qsTranslate("MoRead", "选择 PFX / P12")
                            onClicked: root.chooseCertificate()
                        }
                        Hint {
                            visible: !!root.identity && root.needsIdentity
                            text: root.identity.split("/").pop()
                            horizontalAlignment: Text.AlignHCenter
                            elide: Text.ElideMiddle; maximumLineCount: 1
                        }
                        TextField {
                            id: secret
                            objectName: "inspectionPassword"
                            visible: root.locked
                            echoMode: TextInput.Password
                            maximumLength: 1024
                            selectByMouse: true
                            inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
                            placeholderText: root.needsIdentity ? qsTranslate("MoRead", "证书口令") : qsTranslate("MoRead", "文档密码")
                            leftPadding: 12
                            color: Theme.ink
                            background: Rectangle {
                                implicitHeight: 40
                                color: Theme.surface
                                radius: 8
                                border.color: secret.activeFocus ? Theme.accent : Theme.line
                            }
                            Accessible.name: placeholderText
                            font { family: Theme.uiFont; pixelSize: 14 }
                            Layout.fillWidth: true
                            onAccepted: root.unlock()
                        }
                        PillButton {
                            objectName: "inspectionUnlock"
                            visible: root.locked
                            Layout.alignment: Qt.AlignHCenter
                            enabled: !root.busy && (root.needsIdentity ? !!root.identity : !!secret.text)
                            text: qsTranslate("MoRead", "打开并检查")
                            onClicked: root.unlock()
                        }
                    }
                }
            }
        }
        Divider {}
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 20
            Layout.rightMargin: 18
            Layout.preferredHeight: root.compact ? 34 : 43
            spacing: 9
            Icon { name: "info"; color: root.muted; size: 14 }
            Hint {
                objectName: "inspectionStatus"
                text: root.service.message || (root.report.warnings || []).map(c => root.label(c)).join("  ·  ")
                      || qsTranslate("MoRead", "仅检查仍存在的数据。未发现异常不代表文件安全，疑似项需人工复核。")
                maximumLineCount: 1
                elide: Text.ElideRight
                ToolTip.visible: statusHover.hovered && truncated
                ToolTip.text: text
                HoverHandler { id: statusHover }
            }
            Small {
                visible: root.ready && root.busy
                text: qsTranslate("MoRead", "取消")
                onClicked: root.service.cancel()
            }
        }
    }

    Popup {
        id: exportOptions
        objectName: "inspectionExportOptions"
        anchors.centerIn: Overlay.overlay
        width: Math.min(464, root.width-32)
        padding: 22
        modal: true
        focus: true
        background: Rectangle { radius: 14; color: Theme.surface; border.color: Theme.line }
        Overlay.modal: Rectangle { color: "#66212622" }
        contentItem: ColumnLayout {
            spacing: 12
            RowLayout {
                Layout.fillWidth: true
                Heading { text: qsTranslate("MoRead", "导出检查结果") }
                IconButton { icon: "x"; buttonSize: 28; tooltip: qsTranslate("MoRead", "关闭"); onClicked: exportOptions.close() }
            }
            Copy { text: qsTranslate("MoRead", "JSON 包含权限、对象统计、问题类别和位置，不包含正文摘录。图层名和自定义字段仍可能涉及隐私。") }
            CheckBox {
                id: includeMetadata
                font { family: Theme.uiFont; pixelSize: 13 }
                text: qsTranslate("MoRead", "同时导出元数据（可能包含个人信息）")
            }
            PillButton {
                text: qsTranslate("MoRead", "保存 JSON 报告")
                compact: true
                onClicked: { exportOptions.close(); savePicker.filtered = false; savePicker.open() }
            }
            Divider {}
            Hint {
                text: root.service.confirmedOnly ? qsTranslate("MoRead", "只用已对照页中的匹配文字，含吻合的扫描文字层。仍排除可疑和敏感片段。")
                      : root.service.canUseBody ? qsTranslate("MoRead", "TXT 排除疑似隐藏文字、敏感片段及指令。规则可能漏检，交给 AI 前请核对输出。")
                      : qsTranslate("MoRead", "加密、权限受限、检查不完整或没有可用正文时，不导出筛选文本。")
            }
            Hint {
                visible: root.service.canUseBody
                text: qsTranslate("MoRead", "按页节顺序生成纯文字阅读副本，省略图片、交互对象和空白页节，不复刻原排版。")
            }
            Small {
                objectName: "inspectionEditCopy"
                visible: root.service.canUseBody
                text: qsTranslate("MoRead", "编辑章节和正文…")
                onClicked: { exportOptions.close(); copyEditor.begin() }
            }
            RowLayout {
                Layout.fillWidth: true
                Repeater {
                    model: ["txt","md","docx","epub"]
                    Small {
                        required property string modelData
                        Layout.fillWidth: true
                        text: modelData === "md" ? "Markdown" : modelData.toUpperCase()
                        enabled: root.service.canUseBody
                        onClicked: {
                            exportOptions.close()
                            if (modelData === "txt") { savePicker.filtered = true; savePicker.open() }
                            else { readingPicker.kind = modelData; readingPicker.open() }
                        }
                    }
                }
            }
        }
    }
}
