import QtQuick 2.15

Item {
    property int glyph
    property bool toolbar: false
    property bool white: false
    property color tint: theme.ink
    clip: true
    Image {
        width: parent.width * (toolbar ? 10 : 1)
        height: parent.height
        x: toolbar ? -glyph * parent.width : 0
        source: toolbar ? (white ? "qrc:/art/toolbar-dark.png" : "qrc:/art/toolbar.png")
                        : "image://utility/" + glyph + "/" + tint.toString().slice(1)
        mipmap: true
    }
}
