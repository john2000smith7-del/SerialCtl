import QtQuick 2.15

Item {
    id: iconRoot
    property int glyph
    property bool toolbar: false
    property bool white: false
    property color tint: theme.ink
    readonly property color effectiveColor: toolbar ? (white ? "#ffffff" : theme.ink) : tint
    clip: true
    Image {
        anchors.fill: parent
        fillMode: Image.PreserveAspectFit
        sourceSize: Qt.size(Math.max(1, Math.round(iconRoot.width)), Math.max(1, Math.round(iconRoot.height)))
        source: toolbar ? "image://toolbar/" + glyph + "/" + iconRoot.effectiveColor.toString().slice(1)
                        : "image://utility/" + glyph + "/" + tint.toString().slice(1)
        smooth: true
    }
}
