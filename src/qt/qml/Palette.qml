import QtQuick 2.15

QtObject {
    property int mode: 0
    readonly property bool christmas: mode === 0
    readonly property bool dark: mode === 1
    readonly property color window: dark ? "#1c1c1e" : christmas ? "#f6f3ec" : "#f5f5f7"
    readonly property color panel: dark ? "#242426" : christmas ? "#fffcf7" : "white"
    readonly property color field: dark ? "#141416" : "white"
    readonly property color raised: dark ? "#2c2c2e" : christmas ? "#eef0e9" : "#f2f2f7"
    readonly property color border: dark ? "#343438" : christmas ? "#ded9cc" : "#e5e5ea"
    readonly property color ink: dark ? "#f5f5f7" : christmas ? "#25352e" : "#1d1d1f"
    readonly property color muted: dark ? "#98989d" : christmas ? "#52635a" : "#6e6e73"
    readonly property color accent: christmas ? "#235a47" : "#1f4fd8"
    readonly property color danger: dark ? "#ff453a" : christmas ? "#a63844" : "#ff3b30"
}
