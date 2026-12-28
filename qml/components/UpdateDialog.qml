import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Popup {
    id: root
    objectName: "updateDialog"
    required property var checker
    readonly property bool waiting: checker.state === "checking"
    readonly property bool failed: checker.state === "error"
    readonly property bool found: checker.state === "available"
    property string feedback: ""
    anchors.centerIn: Overlay.overlay
    width: Math.min(524, parent ? parent.width - 32 : 524)
    readonly property real availableHeightForNotes: Math.max(70, (parent ? parent.height : 480) - 340)
    padding: 22
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    background: Rectangle { radius: 16; color: Theme.surface; border.color: Theme.line }
    Overlay.modal: Rectangle { color: "#61201F18" }
    onAboutToShow: { feedback = ""; notesArea.contentY = 0 }
    onClosed: checker.cancel()

    function visit(download) {
        const ok = download ? checker.openDownload() : checker.openRelease()
        feedback = ok ? (download ? qsTranslate("MoRead", "浏览器已打开。下载后请退出墨阅，再解压新版本。") : "")
                      : qsTranslate("MoRead", "无法启动浏览器，请访问 github.com/huskyyy177/MoRead/releases")
    }

    component LabelLine: Text {
        Layout.fillWidth: true
        textFormat: Text.PlainText
        color: Theme.inkSoft
        font { family: Theme.uiFont; pixelSize: 13 }
        wrapMode: Text.Wrap
    }

    contentItem: ColumnLayout {
        spacing: 15
        RowLayout {
            Layout.fillWidth: true
            LabelLine {
                text: qsTranslate("MoRead", "检查更新")
                color: Theme.ink
                font.pixelSize: 20
                font.weight: Font.DemiBold
            }
            IconButton {
                objectName: "dismissUpdates"
                icon: "x"
                buttonSize: 32
                tooltip: qsTranslate("MoRead", "关闭")
                onClicked: root.close()
            }
        }
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: versionRow.implicitHeight + 28
            radius: 12
            color: root.failed ? Theme.dangerSoft : Theme.accentSoft
            RowLayout {
                id: versionRow
                anchors { left: parent.left; right: parent.right; margins: 16; verticalCenter: parent.verticalCenter }
                spacing: 12
                BusyIndicator { visible: root.waiting; running: visible; implicitWidth: 29; implicitHeight: 29 }
                Icon {
                    visible: !root.waiting
                    name: root.failed ? "circle_alert" : root.found ? "book_open"
                          : root.checker.state === "current" ? "circle_check" : "info"
                    size: 25
                    color: root.failed ? Theme.danger : Theme.accent
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 4
                    LabelLine {
                        objectName: "updateStatus"
                        text: root.checker.message
                        color: root.failed ? Theme.danger : Theme.accent
                        font.pixelSize: 16
                        font.weight: Font.DemiBold
                        Accessible.role: Accessible.StaticText
                        Accessible.name: text
                    }
                    LabelLine {
                        text: qsTranslate("MoRead", "墨阅 MoRead  ") + root.checker.currentVersion
                              + (root.checker.published ? qsTranslate("MoRead", "    ·    正式版发布于 ") + root.checker.published : "")
                        font.pixelSize: 12
                    }
                }
            }
        }
        Flickable {
            id: notesArea
            visible: root.checker.notes.length > 0
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(notes.implicitHeight, 230, root.availableHeightForNotes)
            contentWidth: width
            contentHeight: notes.implicitHeight
            flickableDirection: Flickable.VerticalFlick
            boundsBehavior: Flickable.StopAtBounds
            clip: true
            ScrollBar.vertical: ScrollBar {}
            TextEdit {
                id: notes
                width: notesArea.width - 16
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.Wrap
                textFormat: TextEdit.PlainText
                text: root.checker.notes
                font { family: Theme.uiFont; pixelSize: 14 }
                color: Theme.inkSoft
                Accessible.name: qsTranslate("MoRead", "更新说明")
            }
        }
        LabelLine {
            color: root.feedback ? Theme.accent : Theme.inkSoft
            font.pixelSize: 12
            text: root.feedback || (root.found
                  ? qsTranslate("MoRead", "下载后请先关闭墨阅，解压到独立目录并打开 MoRead.exe。原有本地书库会继续使用。")
                  : qsTranslate("MoRead", "只在手动检查时访问 GitHub。不会上传书籍或阅读记录，也不会自动安装。"))
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 9
            PillButton {
                visible: !root.waiting
                text: qsTranslate("MoRead", "查看发布页")
                icon: "external_link"
                compact: true
                primary: !root.checker.hasDownload && root.found
                outline: !primary
                onClicked: root.visit(false)
            }
            Item { Layout.fillWidth: true }
            PillButton {
                visible: root.failed || root.checker.state === "empty"
                compact: true
                primary: false
                outline: true
                text: qsTranslate("MoRead", "重试")
                onClicked: { root.feedback = ""; root.checker.check() }
            }
            PillButton {
                objectName: "closeUpdates"
                text: root.waiting ? qsTranslate("MoRead", "取消检查") : qsTranslate("MoRead", "关闭")
                compact: true
                primary: !root.found
                outline: !primary
                onClicked: root.close()
            }
            PillButton {
                objectName: "getWindowsUpdate"
                visible: root.checker.hasDownload
                text: qsTranslate("MoRead", "下载 Windows 版")
                compact: true
                onClicked: root.visit(true)
            }
        }
    }
}
