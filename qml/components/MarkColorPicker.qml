import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Popup {
    id: picker
    required property var engine
    required property var tones
    signal chosen(string key)
    property real hue: 0
    property real saturation: 0
    property real value: 0
    property string preset: ""
    property bool syncing: false
    readonly property color sample: Qt.hsva(hue % 1, saturation, value, 1)
    readonly property string rgb: String(sample).toLowerCase()
    readonly property var recent: library.preferences.recentColors || []
    readonly property var presets: ["yellow", "green", "blue", "pink", "#e34b35", "#8047d9", "#188b94", "#202635"]
    readonly property bool valid: hex.acceptableInput && red.acceptableInput && green.acceptableInput && blue.acceptableInput
    readonly property bool shortView: parent && parent.height < 550
    readonly property color fieldColor: tones.dark ? Qt.lighter(tones.paper, 1.32) : "#ffffff"
    parent: Overlay.overlay
    modal: true
    focus: true
    dim: false
    padding: 16
    width: Math.min(320, parent ? parent.width - 16 : 320)
    height: body.implicitHeight + 2 * padding
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    background: Rectangle {
        radius: 14
        color: picker.tones.paper
        border.color: picker.tones.paperEdge
    }

    function showFor(button, anchor = button) {
        setSample(button.sample, button.colorKey)
        const pt = anchor.mapToItem(parent, 0, 0)
        x = Math.max(8, Math.min(parent.width - width - 8, Math.round(pt.x + anchor.width / 2 - width / 2)))
        const above = pt.y - height - 9
        const below = pt.y + anchor.height + 9
        const placed = above >= 8 ? above : below
        y = Math.max(8, Math.min(parent.height - height - 8, Math.round(placed)))
        if (above < 8 && below + height + 8 > parent.height) {
            const side = pt.x + anchor.width + 10
            if (side + width + 8 <= parent.width) x = Math.round(side)
            else if (pt.x > width + 18) x = Math.round(pt.x - width - 10)
        }
        open()
    }
    function setSample(c, key, from) {
        if (c.hsvHue >= 0) hue = c.hsvHue
        saturation = c.hsvSaturation
        value = c.hsvValue
        preset = key && key[0] !== "#" ? key : ""
        syncFields(from)
    }
    function syncFields(from) {
        syncing = true
        if (from !== hex) hex.text = rgb.toUpperCase()
        if (from !== red) red.text = String(Math.round(sample.r * 255))
        if (from !== green) green.text = String(Math.round(sample.g * 255))
        if (from !== blue) blue.text = String(Math.round(sample.b * 255))
        syncing = false
    }
    function setChannels(from) {
        if (!syncing && red.acceptableInput && green.acceptableInput && blue.acceptableInput)
            setSample(Qt.rgba(Number(red.text)/255, Number(green.text)/255, Number(blue.text)/255, 1), "", from)
    }
    function apply() {
        if (!valid) return
        const key = preset || rgb
        if (!preset) {
            const list = [rgb].concat(Array.from(recent).filter(v => v !== rgb)).slice(0,8)
            library.setPreference("recentColors", list)
        }
        close()
        chosen(key)
    }

    component Swatch: AbstractButton {
        required property string code
        readonly property color tone: picker.engine.swatchColor(code, picker.tones.dark)
        readonly property bool current: code === (picker.preset || picker.rgb)
        implicitWidth: 29
        implicitHeight: 29
        padding: 0
        hoverEnabled: true
        Accessible.name: String(tone).toUpperCase()
        Accessible.checked: current
        Keys.onReturnPressed: click()
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        background: Rectangle {
            radius: width/2
            color: "transparent"
            border.width: parent.current || parent.visualFocus ? 2 : parent.hovered ? 1 : 0
            border.color: picker.tones.accent
        }
        contentItem: Item {
            Rectangle {
                anchors.centerIn: parent
                width: 21; height: 21; radius: 11
                color: parent.parent.tone
                border.color: picker.tones.dark ? "#42ffffff" : "#24000000"
            }
        }
        onClicked: picker.setSample(tone,code)
    }
    component Input: TextField {
        id: input
        Layout.fillWidth: true
        Layout.preferredWidth: 48
        Layout.preferredHeight: 32
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        font { family: Theme.uiFont; pixelSize: 13 }
        color: picker.tones.text
        selectByMouse: true
        padding: 3
        maximumLength: 3
        inputMethodHints: Qt.ImhDigitsOnly
        validator: IntValidator { bottom: 0; top: 255; locale: "C" }
        background: Rectangle {
            color: picker.fieldColor
            radius: 6
            border.color: !input.acceptableInput ? Theme.danger : input.activeFocus ? picker.tones.accent : picker.tones.paperEdge
        }
        onActiveFocusChanged: if (activeFocus) selectAll()
        onAccepted: picker.apply()
    }
    component Caption: Text {
        color: picker.tones.muted
        font { family: Theme.uiFont; pixelSize: 12 }
    }

    contentItem: ColumnLayout {
        id: body
        spacing: picker.shortView ? 6 : 10
        RowLayout {
            Layout.fillWidth: true
            Text {
                Layout.fillWidth: true
                text: qsTranslate("MoRead", "标注颜色")
                color: picker.tones.text
                font { family: Theme.uiFont; pixelSize: 16; weight: Font.DemiBold }
            }
            Rectangle {
                width: 45; height: 22; radius: 6
                color: picker.sample
                border.color: picker.tones.paperEdge
            }
            IconButton {
                icon: "x"; iconColor: picker.tones.text; buttonSize: 26; iconSize: 15
                tooltip: qsTranslate("MoRead", "取消")
                onClicked: picker.close()
            }
        }
        Row {
            Layout.alignment: Qt.AlignHCenter
            spacing: 8
            Repeater {
                model: picker.presets
                Swatch {
                    required property string modelData
                    code: modelData
                    objectName: "preset_" + code
                }
            }
        }
        Rectangle {
            id: field
            objectName: "saturationField"
            Layout.fillWidth: true
            Layout.preferredHeight: picker.shortView ? 100 : 134
            color: Qt.hsva(picker.hue % 1, 1, 1, 1)
            Accessible.role: Accessible.Slider
            Accessible.name: qsTranslate("MoRead", "饱和度和亮度")
            activeFocusOnTab: true
            function move(s,v) {
                picker.preset = ""
                picker.saturation = Math.max(0,Math.min(1,s))
                picker.value = Math.max(0,Math.min(1,v))
                picker.syncFields()
            }
            Keys.onLeftPressed: move(picker.saturation-0.01, picker.value)
            Keys.onRightPressed: move(picker.saturation+0.01, picker.value)
            Keys.onUpPressed: move(picker.saturation, picker.value+0.01)
            Keys.onDownPressed: move(picker.saturation, picker.value-0.01)
            Rectangle {
                anchors.fill: parent
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop { position: 0; color: "white" }
                    GradientStop { position: 1; color: "#00ffffff" }
                }
            }
            Rectangle {
                anchors.fill: parent
                gradient: Gradient {
                    GradientStop { position: 0; color: "#00000000" }
                    GradientStop { position: 1; color: "black" }
                }
                border.color: field.activeFocus ? picker.tones.accent : "#20000000"
            }
            Rectangle {
                x: picker.saturation * parent.width - width/2
                y: (1-picker.value) * parent.height - height/2
                width: 14; height: 14; radius: 7
                color: picker.sample
                border.color: "white"; border.width: 2
                Rectangle { anchors.fill: parent; anchors.margins: -1; radius: 8; color: "transparent"; border.color: "#88000000" }
            }
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.CrossCursor
                onPressed: m => field.move(m.x/width, 1-m.y/height)
                onPositionChanged: m => { if (pressed) field.move(m.x/width, 1-m.y/height) }
            }
        }
        Slider {
            id: hueSlider
            objectName: "hueSlider"
            Accessible.name: qsTranslate("MoRead", "色相")
            Layout.fillWidth: true
            Layout.preferredHeight: 22
            padding: 0
            stepSize: 1/360
            value: picker.hue
            onMoved: {
                picker.hue = value
                picker.preset = ""
                picker.syncFields()
            }
            background: Rectangle {
                y: 4; height: 14; width: hueSlider.width; radius: 7
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop { position: 0; color: "#ff0000" }
                    GradientStop { position: 1/6; color: "#ffff00" }
                    GradientStop { position: 2/6; color: "#00ff00" }
                    GradientStop { position: 0.5; color: "#00ffff" }
                    GradientStop { position: 4/6; color: "#0000ff" }
                    GradientStop { position: 5/6; color: "#ff00ff" }
                    GradientStop { position: 1; color: "#ff0000" }
                }
            }
            handle: Rectangle {
                x: hueSlider.visualPosition * (hueSlider.width - width)
                y: 1; width: 20; height: 20; radius: 10
                color: Qt.hsva(picker.hue % 1, 1, 1, 1)
                border.color: "white"; border.width: 3
                Rectangle { anchors.fill: parent; radius: 10; color: "transparent"; border.color: hueSlider.visualFocus ? picker.tones.accent : "#66000000" }
            }
        }
        GridLayout {
            Layout.fillWidth: true
            columns: 4
            columnSpacing: 7; rowSpacing: 3
            Caption { text: "HEX" }
            Caption { text: "R" }
            Caption { text: "G" }
            Caption { text: "B" }
            Input {
                id: hex
                objectName: "colorHexInput"
                Accessible.name: qsTranslate("MoRead", "十六进制色值")
                Layout.preferredWidth: 100
                maximumLength: 7
                inputMethodHints: Qt.ImhNoPredictiveText | Qt.ImhPreferLatin
                validator: RegularExpressionValidator { regularExpression: /#?[0-9A-Fa-f]{6}/ }
                onTextEdited: {
                    if (picker.syncing || !acceptableInput) return
                    const v = parseInt(text.replace("#",""),16)
                    picker.setSample(Qt.rgba((v>>16)/255,((v>>8)&255)/255,(v&255)/255,1), "", hex)
                }
            }
            Input { id: red; objectName: "colorRed"; Accessible.name: "R"; onTextEdited: picker.setChannels(red) }
            Input { id: green; objectName: "colorGreen"; Accessible.name: "G"; onTextEdited: picker.setChannels(green) }
            Input { id: blue; objectName: "colorBlue"; Accessible.name: "B"; onTextEdited: picker.setChannels(blue) }
        }
        Column {
            visible: picker.recent.length > 0
            spacing: 3
            Caption { text: qsTranslate("MoRead", "最近使用") }
            Row {
                spacing: 8
                Repeater {
                    model: picker.recent
                    Swatch { required property string modelData; code: modelData; objectName: "recent_" + code }
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            ReaderAction { tones: picker.tones; text: qsTranslate("MoRead", "取消"); onClicked: picker.close() }
            ReaderAction {
                objectName: "applyColor"
                tones: picker.tones; text: qsTranslate("MoRead", "应用颜色")
                prominent: true; enabled: picker.valid
                onClicked: picker.apply()
            }
        }
    }
}
