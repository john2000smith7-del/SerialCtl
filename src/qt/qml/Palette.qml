import QtQuick 2.15
import QtQuick.Window 2.15

QtObject {
    property int mode: 0
    readonly property bool christmas: mode === 0
    readonly property bool dark: mode === 1
    readonly property real dpr: Screen.devicePixelRatio > 0 ? Screen.devicePixelRatio : 1
    readonly property real hairline: Math.max(1, Math.round(dpr)) / dpr
    function snap(v) { return Math.round(v * dpr) / dpr }
    readonly property int outerGap: 12
    readonly property int panelPadding: 16
    readonly property int cardPadding: 12
    readonly property int dialogPadding: 20
    readonly property int menuPadding: 8
    readonly property int cardRadius: 12
    readonly property int fieldRadius: 8
    readonly property int itemRadius: 6
    readonly property int rowGap: 8
    readonly property int dialogGap: 12
    readonly property int buttonPadX: 16
    readonly property int buttonPadXCompact: 14
    readonly property int titleWeight: Font.Bold
    readonly property int bodyWeight: Font.Normal
    readonly property color window: dark ? "#1c1c1e" : christmas ? "#f6f3ec" : "#f5f5f7"
    readonly property color panel: dark ? "#242426" : christmas ? "#fffcf7" : "white"
    readonly property color field: dark ? "#141416" : "white"
    readonly property color terminal: dark ? "#141416" : christmas ? "#ece5d5" : "#ebedf0"
    readonly property color codeSurface: dark ? "#18191d" : christmas ? "#f2ece0" : "#f3f4f7"
    readonly property color raised: dark ? "#2c2c2e" : christmas ? "#eef0e9" : "#f2f2f7"
    readonly property color userBubble: dark ? "#233654" : christmas ? "#d6e4db" : "#d8e4fb"
    readonly property color userBubbleBorder: dark ? "#334d76" : christmas ? "#b9cfc1" : "#b8ccf5"
    readonly property color processBg: dark ? "#1f2024" : christmas ? "#f5f1e6" : "#f4f5f8"
    readonly property color border: dark ? "#343438" : christmas ? "#ded9cc" : "#e5e5ea"
    readonly property color borderHover: dark ? "#525258" : christmas ? "#b8b0a0" : "#b8b8c0"
    readonly property color ink: dark ? "#f5f5f7" : christmas ? "#25352e" : "#1d1d1f"
    readonly property color muted: dark ? "#98989d" : christmas ? "#52635a" : "#6e6e73"
    readonly property color accent: christmas ? "#235a47" : "#1f4fd8"
    readonly property color danger: dark ? "#ff453a" : christmas ? "#a63844" : "#ff3b30"
    readonly property color statusOnline: dark ? "#66e7a0" : "#197c48"
    readonly property color statusOnlineOnAccent: "#66e7a0"
    readonly property color statusPending: dark ? "#ffd66e" : "#a86900"
    readonly property color statusPendingOnAccent: "#ffd66e"
    readonly property color statusOffline: dark ? "#ff9191" : "#ce2c39"
    readonly property color statusOfflineOnAccent: "#ff9191"
    readonly property color scrollThumb: dark ? "#54545a" : christmas ? "#bfb7a8" : "#c5c5cc"
    readonly property color scrollThumbHover: dark ? "#72727a" : christmas ? "#968e7f" : "#9c9ca6"
    readonly property color scrollThumbPressed: dark ? "#8e8e96" : christmas ? "#6d6659" : "#74747e"
}
