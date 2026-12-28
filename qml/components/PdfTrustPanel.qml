import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as Dialogs

Popup {
    id: root
    required property var engine
    readonly property var service: engine.pdfTrust
    readonly property var report: service.report
    readonly property bool finished: !!report.outcome
    readonly property bool busy: service.busy
    readonly property bool encrypted: !!engine.pdfInfo.encrypted
    property bool renewal: false
    property string anchorsFile: ""
    property var certs: []
    property var crls: []
    property var ocsps: []
    objectName: "pdfTrustPanel"
    anchors.centerIn: Overlay.overlay
    width: Math.min(720, Overlay.overlay.width - 34)
    height: Math.min(648, Overlay.overlay.height - 30)
    modal: true
    focus: true
    padding: 21
    closePolicy: busy ? Popup.NoAutoClose : Popup.CloseOnEscape
    background: Rectangle { color: Theme.surface; border.color: Theme.line; radius: 17 }
    Overlay.modal: Rectangle { color: "#66212722" }

    function show() {
        if (!busy) { service.reset(); renewal = false }
        open()
    }
    function clearFiles() {
        certs = []
        crls = []
        ocsps = []
        anchorsFile = ""
        tsa.clear()
        inputPicker.active = false
    }
    function fileName(value) {
        const name = value.split("/").pop()
        try { return decodeURIComponent(name) } catch (e) { return name }
    }
    function describe(code) {
        switch (code) {
        case "LTA": return qsTranslate("MoRead", "PAdES-LTA 验证通过")
        case "SUPPLEMENTED": return qsTranslate("MoRead", "使用外部材料通过长期验证，未单独确认原件证据是否完整")
        case "UNSIGNED": return qsTranslate("MoRead", "未发现已签署字段或文档时间戳")
        case "TIMESTAMP_ONLY": return qsTranslate("MoRead", "文档时间戳可信，未发现签署人签名")
        case "CHAIN_FAILED": return qsTranslate("MoRead", "未能确认归档时间戳链")
        case "UNSEALED": return qsTranslate("MoRead", "最新修订未被归档时间戳覆盖")
        case "FAILED": return qsTranslate("MoRead", "验证失败")
        case "MODIFIED": return qsTranslate("MoRead", "签名覆盖不完整或有不允许的修改")
        case "CMS": return qsTranslate("MoRead", "含普通 CMS 或不满足 PAdES 基线的签名")
        case "NO_ARCHIVE": return qsTranslate("MoRead", "缺少覆盖此签名的归档时间戳")
        case "EVIDENCE_MISSING": return qsTranslate("MoRead", "缺少受时间戳保护的吊销材料")
        case "PASSED": return qsTranslate("MoRead", "通过")
        default: return qsTranslate("MoRead", "证据不足，无法确认")
        }
    }
    function counts(dss) {
        if (!dss) return ""
        return qsTranslate("MoRead", "证书 %1 份 · CRL %2 份 · OCSP %3 份 · VRI %4 项")
                .arg(dss.certs).arg(dss.crls).arg(dss.ocsps).arg(dss.vri)
    }
    function coverage(row) {
        if (!row.coverage) return ""
        if (row.coverage === "ENTIRE_FILE") return qsTranslate("MoRead", "覆盖整个文件")
        if (row.coverage === "ENTIRE_REVISION") return qsTranslate("MoRead", "覆盖当次修订")
        return qsTranslate("MoRead", "覆盖范围不完整")
    }
    function reason(code) {
        switch (code) {
        case "REVOKED": return qsTranslate("MoRead", "证书已吊销")
        case "EXPIRED": return qsTranslate("MoRead", "证书已过期")
        case "NOT_YET_VALID": return qsTranslate("MoRead", "证书尚未生效")
        case "NO_SIGNING_CERTIFICATE_FOUND":
            return qsTranslate("MoRead", "签名中缺少匹配的签署证书")
        case "CERTIFICATE_CHAIN_GENERAL_FAILURE":
        case "NO_CERTIFICATE_CHAIN_FOUND":
        case "CHAIN_CONSTRAINTS_FAILURE":
            return qsTranslate("MoRead", "请检查信任根、证书用途和中间证书是否齐备。")
        case "TRY_LATER":
        case "REVOCATION_OUT_OF_BOUNDS_NO_POE":
            return qsTranslate("MoRead", "请补充覆盖验证时段的 CRL 或 OCSP 响应。")
        case "REVOKED_NO_POE":
        case "REVOKED_CA_NO_POE":
        case "OUT_OF_BOUNDS_NO_POE":
        case "OUT_OF_BOUNDS_NOT_REVOKED":
        case "NO_POE":
            return qsTranslate("MoRead", "缺少能证明签名在证书有效且未吊销时已存在的可信证据。")
        case "TIMESTAMP_ORDER_FAILURE":
            return qsTranslate("MoRead", "时间戳顺序不一致")
        case "CRYPTO_CONSTRAINTS_FAILURE":
        case "CRYPTO_CONSTRAINTS_FAILURE_NO_POE":
            return qsTranslate("MoRead", "签名算法不满足相应时点的验证策略")
        case "FORMAT_FAILURE":
            return qsTranslate("MoRead", "签名格式不符合要求")
        case "HASH_FAILURE":
        case "SIG_CRYPTO_FAILURE":
            return qsTranslate("MoRead", "签名与受保护的数据不匹配")
        default: return ""
        }
    }
    function chooseEvidence(kind) {
        inputPicker.kind = kind
        inputPicker.active = true
        inputPicker.item.open()
    }
    onClosed: {
        clearFiles()
        if (!busy) service.reset()
    }
    Connections {
        target: root.engine
        function onBookChanged() {
            if (root.visible) root.close()
        }
    }
    Connections {
        target: root.service
        function onChanged() {
            if (root.finished) scroll.contentY = 0
        }
    }

    component Body: Text {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
        color: Theme.inkSoft
        font { family: Theme.uiFont; pixelSize: 13 }
    }
    component Heading: Body { font.pixelSize: 15; font.weight: Font.DemiBold; color: Theme.ink }
    component Mini: PillButton { compact: true; primary: false; outline: true }
    component Rule: Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.line }

    contentItem: ColumnLayout {
        spacing: 12
        RowLayout {
            spacing: 10
            Icon { name: "pdf_edit"; color: Theme.accent; size: 23 }
            Heading { text: qsTranslate("MoRead", "长期验证与时间戳"); font.pixelSize: 19 }
            IconButton { icon: "x"; buttonSize: 32; visible: !root.busy; tooltip: qsTranslate("MoRead", "关闭"); onClicked: root.close() }
        }
        Body {
            text: root.finished ? root.report.file : root.engine.title
            color: Theme.muted; maximumLineCount: 1; elide: Text.ElideMiddle
        }
        RowLayout {
            visible: !root.finished
            enabled: !root.busy
            PillButton {
                text: qsTranslate("MoRead", "离线验证")
                primary: !root.renewal; outline: root.renewal; compact: true
                onClicked: { root.renewal = false; tsa.clear(); root.service.reset() }
            }
            PillButton {
                objectName: "trustRenewal"
                text: qsTranslate("MoRead", "添加或续期时间戳")
                primary: root.renewal; outline: !root.renewal; compact: true
                onClicked: { root.renewal = true; root.service.reset() }
            }
        }
        Rule {}
        Flickable {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            contentWidth: width
            contentHeight: body.implicitHeight + 6
            ScrollBar.vertical: ScrollBar {}
            ColumnLayout {
                id: body
                width: parent.width - 14
                spacing: 12
                ColumnLayout {
                    visible: !root.finished
                    enabled: !root.busy
                    Layout.fillWidth: true
                    spacing: 12
                    Body {
                        visible: root.encrypted
                        color: Theme.danger
                        text: qsTranslate("MoRead", "长期验证与归档时间戳仅支持未加密的 PDF")
                    }
                    Body {
                        text: root.renewal
                            ? qsTranslate("MoRead", "向所填服务发送一次 RFC 3161 请求，仅含文档摘要、随机数和协议字段。原件不上传，地址不保存。")
                            : qsTranslate("MoRead", "检查磁盘原件的每次签署、文档时间戳、证书路径、吊销证据与后续修订。全程离线，不访问 PDF 或证书内的网址。")
                    }
                    TextField {
                        id: tsa
                        objectName: "trustEndpoint"
                        visible: root.renewal
                        Layout.fillWidth: true
                        maximumLength: 2048
                        selectByMouse: true
                        placeholderText: qsTranslate("MoRead", "时间戳服务地址（https://）")
                        Accessible.name: placeholderText
                    }
                    Heading { text: qsTranslate("MoRead", "信任根") }
                    RowLayout {
                        Layout.fillWidth: true
                        Body {
                            text: root.anchorsFile ? root.fileName(root.anchorsFile) : qsTranslate("MoRead", "Windows 受信任的根证书")
                            elide: Text.ElideMiddle; maximumLineCount: 1
                        }
                        Mini { text: qsTranslate("MoRead", "选择 CA 文件…"); onClicked: root.chooseEvidence("ca") }
                        Mini { visible: !!root.anchorsFile; text: qsTranslate("MoRead", "恢复默认"); onClicked: root.anchorsFile = "" }
                    }
                    Body {
                        visible: !!root.anchorsFile
                        color: Theme.danger
                        text: qsTranslate("MoRead", "本次仅信任所选 CA。请从可信渠道取得 PEM 或 DER 根证书，勿选用被验证文件提供的证书。不会安装到系统。")
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        Heading { text: root.renewal ? qsTranslate("MoRead", "补充 DSS 验证材料")
                                                    : qsTranslate("MoRead", "补充离线验证材料（可选）") }
                        Body {
                            text: root.renewal
                                ? qsTranslate("MoRead", "若原件材料不足，请补充签署人和时间戳机构的中间证书、有效 CRL 或 OCSP 响应。材料会写入副本，不会成为信任根。")
                                : qsTranslate("MoRead", "可补充中间证书、CRL 或 OCSP 响应。只用于本次检查，不改写 PDF，不作为信任根或历史存在证明。")
                        }
                        Flow {
                            Layout.fillWidth: true
                            spacing: 7
                            Mini {
                                text: qsTranslate("MoRead", "中间证书 · %1").arg(root.certs.length)
                                onClicked: root.chooseEvidence("cert")
                            }
                            Mini { text: "CRL · " + root.crls.length; onClicked: root.chooseEvidence("crl") }
                            Mini { text: "OCSP · " + root.ocsps.length; onClicked: root.chooseEvidence("ocsp") }
                            Mini {
                                visible: root.certs.length + root.crls.length + root.ocsps.length > 0
                                text: qsTranslate("MoRead", "清空材料")
                                onClicked: { root.certs = []; root.crls = []; root.ocsps = [] }
                            }
                        }
                        Body {
                            visible: !!text
                            text: root.certs.concat(root.crls, root.ocsps).map(v => root.fileName(v)).join(" · ")
                        }
                        Body {
                            visible: root.renewal
                            text: qsTranslate("MoRead", "验证通过后增量保存为新 PDF。仅添加时间戳不能证明签署人身份，也不能把普通 CMS 签名变成 PAdES 签名。")
                        }
                    }
                    Body {
                        visible: !root.renewal
                        text: qsTranslate("MoRead", "按 PAdES-LTA 策略评估长期有效性。若缺少吊销材料或可信的存在时间证明，结果会说明原因。")
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    visible: root.finished
                    spacing: 11
                    Heading {
                        objectName: "trustConclusion"
                        font.pixelSize: 18
                        color: root.report.lta || root.report.outcome === "TIMESTAMP_ONLY" ? Theme.accent
                            : ["UNSIGNED", "SUPPLEMENTED", "NO_ARCHIVE", "CMS"].includes(root.report.outcome)
                              ? Theme.inkSoft : Theme.danger
                        text: root.describe(root.report.outcome)
                    }
                    Body {
                        text: (root.report.roots === "custom" ? qsTranslate("MoRead", "所选 CA") : qsTranslate("MoRead", "Windows 信任根"))
                              + "  ·  " + (root.report.checked || "")
                    }
                    Body {
                        text: qsTranslate("MoRead", "%1 次修订 · %2 个签名 · %3 个文档时间戳")
                            .arg(root.report.revisions || 0).arg((root.report.signatures || []).length).arg((root.report.stamps || []).length)
                              + "\nDSS   " + root.counts(root.report.dss)
                    }
                    Body {
                        visible: !!root.report.supplemental
                        color: Theme.inkSoft
                        text: qsTranslate("MoRead", "本次另行提供了 %1 份证书、%2 份 CRL、%3 份 OCSP 响应。")
                            .arg(root.report.supplemental?.certs || 0).arg(root.report.supplemental?.crls || 0)
                            .arg(root.report.supplemental?.ocsps || 0)
                    }
                    Body {
                        visible: !!root.report.chainError
                        color: Theme.danger
                        text: [root.reason(root.report.chainDetail), root.report.chainDetail, root.report.chainError].filter(Boolean).join(" · ")
                    }
                    Repeater {
                        model: root.report.signatures || []
                        delegate: ColumnLayout {
                            required property var modelData
                            readonly property var entry: modelData
                            Layout.fillWidth: true
                            spacing: 6
                            Rule {}
                            Heading { text: qsTranslate("MoRead", "修订 %1 · 签名 · %2").arg(entry.revision).arg(entry.field) }
                            Body { text: entry.signer || ""; visible: !!text; font.weight: Font.DemiBold }
                            Body {
                                color: entry.profile === "LTA" ? Theme.accent : Theme.inkSoft
                                text: [root.describe(entry.profile), root.coverage(entry), entry.changes, entry.sub].filter(Boolean).join(" · ")
                            }
                            Body {
                                visible: !!text
                                text: root.reason(entry.sub)
                            }
                            Body {
                                visible: !!entry.stampResult
                                text: [qsTranslate("MoRead", "签名时间戳"), root.describe(entry.stampResult),
                                       root.reason(entry.stampDetail), entry.stampTime, entry.stampIssuer, entry.stampPolicy].filter(Boolean).join(" · ")
                            }
                            Body { visible: !!entry.oldest; text: qsTranslate("MoRead", "最早归档证明 · %1").arg(entry.oldest || "") }
                            Body { visible: !!entry.best && (!!entry.oldest || entry.stampResult === "PASSED")
                                   text: qsTranslate("MoRead", "最佳签名时间 · %1").arg(entry.best || "") }
                            Body { visible: !!entry.signerExpires; text: qsTranslate("MoRead", "签署证书到期 · %1").arg(entry.signerExpires || "") }
                            Body {
                                visible: !!entry.path && entry.path.length > 0
                                text: qsTranslate("MoRead", "证书路径") + "   " + (entry.path || []).join(" → ")
                            }
                            Body { visible: !!text; text: entry.detail || ""; color: Theme.danger }
                        }
                    }
                    Repeater {
                        model: root.report.stamps || []
                        delegate: ColumnLayout {
                            required property var modelData
                            readonly property var entry: modelData
                            Layout.fillWidth: true
                            spacing: 6
                            Rule {}
                            Heading { text: qsTranslate("MoRead", "修订 %1 · 文档时间戳 · %2").arg(entry.revision).arg(entry.field) }
                            Body { text: [root.describe(entry.decision), entry.time, root.coverage(entry)].filter(Boolean).join(" · ") }
                            Body { text: [entry.issuer, entry.policy].filter(Boolean).join(" · "); visible: !!text }
                            Body { text: root.counts(entry.dss); visible: !!text }
                            Body { text: qsTranslate("MoRead", "时间戳证书到期 · %1").arg(entry.tsaExpires || ""); visible: !!entry.tsaExpires }
                        }
                    }
                }
            }
        }
        ProgressBar {
            visible: root.busy
            Layout.fillWidth: true
            indeterminate: root.service.progress === 0
            value: root.service.progress / 100
        }
        Body {
            visible: !!text
            text: root.service.message
            color: root.busy || root.finished ? Theme.accent : Theme.danger
            maximumLineCount: 4; elide: Text.ElideRight
        }
        RowLayout {
            Layout.fillWidth: true
            Mini {
                visible: root.finished
                text: qsTranslate("MoRead", "返回设置")
                onClicked: root.service.reset()
            }
            Item { Layout.fillWidth: true }
            Mini { text: root.busy ? qsTranslate("MoRead", "取消任务") : qsTranslate("MoRead", "关闭")
                   onClicked: root.busy ? root.service.cancel() : root.close() }
            PillButton {
                objectName: "runPdfTrust"
                visible: !root.busy
                enabled: root.finished || (!root.encrypted && (!root.renewal || !!tsa.text.trim()))
                compact: true
                text: root.finished ? qsTranslate("MoRead", "导出 JSON 报告…")
                    : root.renewal ? qsTranslate("MoRead", "选择副本并请求时间戳…") : qsTranslate("MoRead", "验证整份 PDF")
                onClicked: {
                    if (root.finished) { reportFile.selectedFile = root.engine.pdfInfo.suggestedTrustReport; reportFile.open() }
                    else if (root.renewal) { save.selectedFile = root.engine.pdfInfo.suggestedArchiveStamp; save.open() }
                    else root.service.verify(root.anchorsFile, {cert: root.certs, crl: root.crls, ocsp: root.ocsps})
                }
            }
        }
    }
    Loader {
        id: inputPicker
        property string kind: "cert"
        active: false
        sourceComponent: Dialogs.FileDialog {
            readonly property string kind: inputPicker.kind
            title: kind === "ca" ? qsTranslate("MoRead", "选择可信根证书") : qsTranslate("MoRead", "选择验证材料")
            fileMode: kind === "ca" ? Dialogs.FileDialog.OpenFile : Dialogs.FileDialog.OpenFiles
            nameFilters: kind === "crl" ? ["CRL (*.crl *.der *.pem)"] :
                         kind === "ocsp" ? ["OCSP (*.ocsp *.ors *.der *.pem *.resp)"] : ["X.509 (*.cer *.crt *.der *.pem)"]
            onAccepted: {
                const values = Array.from(selectedFiles, f => f.toString())
                if (kind === "ca") root.anchorsFile = selectedFile.toString()
                if (kind === "cert") root.certs = values
                if (kind === "crl") root.crls = values
                if (kind === "ocsp") root.ocsps = values
                inputPicker.active = false
            }
            onRejected: inputPicker.active = false
        }
    }
    Dialogs.FileDialog {
        id: save
        title: qsTranslate("MoRead", "保存归档时间戳副本")
        fileMode: Dialogs.FileDialog.SaveFile
        defaultSuffix: "pdf"
        nameFilters: ["PDF (*.pdf)"]
        onAccepted: {
            if (root.visible && root.renewal && root.service.renew(selectedFile.toString(), tsa.text.trim(), root.anchorsFile,
                    {cert: root.certs, crl: root.crls, ocsp: root.ocsps})) tsa.clear()
        }
    }
    Dialogs.FileDialog {
        id: reportFile
        title: qsTranslate("MoRead", "导出签名验证报告")
        fileMode: Dialogs.FileDialog.SaveFile
        defaultSuffix: "json"
        nameFilters: ["JSON (*.json)"]
        onAccepted: if (root.visible) root.service.saveReport(selectedFile.toString())
    }
}
