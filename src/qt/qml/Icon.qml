import QtQuick 2.15

Item {
    property int glyph
    property bool toolbar: false
    property bool white: false
    property color tint: theme.ink
    clip: true
    Image {
        anchors.fill: parent
        fillMode: Image.PreserveAspectFit
        source: toolbar ? "image://toolbar/" + glyph + (white ? "/white" : "/black")
                        : "image://utility/" + glyph + "/" + tint.toString().slice(1)
        smooth: true
        mipmap: true
    }
}
