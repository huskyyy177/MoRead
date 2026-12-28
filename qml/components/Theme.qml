pragma Singleton
import QtQuick

QtObject {
    readonly property bool english: library.preferences.uiLanguage === "en"
    // Core palette — warm editorial paper & forest ink.
    readonly property color bg: "#F4F0E7"
    readonly property color bgDeep: "#ECE6DA"
    readonly property color surface: "#FCF9F3"
    readonly property color surfaceAlt: "#F6F1E8"
    readonly property color ink: "#1F2B25"
    readonly property color inkSoft: "#41504A"
    readonly property color muted: "#8A8275"
    readonly property color faint: "#B8AF9F"
    readonly property color line: "#E3DBCB"
    readonly property color accent: "#1E4B3D"
    readonly property color accentHover: "#173C31"
    readonly property color accentSoft: "#DEEAE4"
    readonly property color gold: "#B88A4D"
    readonly property color goldSoft: "#F2E5CE"
    readonly property color danger: "#B0493A"
    readonly property color dangerSoft: "#F7E4DF"
    readonly property color heroTop: "#264F41"
    readonly property color heroBottom: "#163329"

    // Some Windows installations and Qt's offscreen backend only expose
    // single-font files. Avoid the alphabetically first condensed Latin face.
    readonly property string uiFont: {
        const available = Qt.fontFamilies()
        for (const name of ["Microsoft YaHei UI", "Microsoft YaHei", "PingFang SC", "Noto Sans CJK SC", "Segoe UI", "Arial", "Noto Sans"])
            if (available.indexOf(name) >= 0) return name
        return Qt.application.font.family
    }
    readonly property string displayFont: english ? "Georgia" : "STSong"
    readonly property string serifFont: "Georgia"

    function formatTime(ms) {
        var d = new Date(ms)
        return d.getFullYear() + "." + String(d.getMonth() + 1).padStart(2, "0") + "." + String(d.getDate()).padStart(2, "0")
    }

    function formatBookmarkTime(ms) {
        if (!ms) return ""
        var d = new Date(ms)
        var now = new Date()
        var hh = String(d.getHours()).padStart(2, "0") + ":" + String(d.getMinutes()).padStart(2, "0")
        if (d.toDateString() === now.toDateString()) return qsTranslate("MoRead", "今天 ") + hh
        var y = new Date(now.getTime() - 86400000)
        if (d.toDateString() === y.toDateString()) return qsTranslate("MoRead", "昨天 ") + hh
        if (english) return d.toLocaleDateString(Qt.locale("en_US"), "MMM d") + " " + hh
        return (d.getMonth() + 1) + " 月 " + d.getDate() + " 日 " + hh
    }

    function wordCountText(n) {
        if (!n || n <= 0) return ""
        if (english) return n.toLocaleString(Qt.locale("en_US"), "f", 0) + " characters"
        if (n >= 10000) return (n / 10000).toFixed(1) + " 万字"
        if (n >= 1000) return (n / 1000).toFixed(1) + " 千字"
        return n + " 字"
    }
}