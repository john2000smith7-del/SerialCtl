import QtQuick 2.15
import QtQuick.Controls 2.15

Column {
    property string label
    property alias text: input.text
    property alias input: input
    width: 177
    Text { text: parent.label; height: 24; color: theme.ink; font.family: uiFontFamily; font.pixelSize: 15 }
    TextField {
        id: input
        width: parent.width
        height: 28
        leftPadding: 15
        topPadding: 0
        bottomPadding: 0
        color: theme.ink
        font.family: uiFontFamily
        font.pixelSize: 15
        selectedTextColor: "white"
        selectionColor: theme.accent
        selectByMouse: true
        Accessible.name: parent.label
        background: Rectangle {
            color: theme.field
            radius: 8
            border.color: input.activeFocus ? theme.accent : theme.border
        }
    }
}
