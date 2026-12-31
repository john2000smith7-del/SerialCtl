import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Column {
    id: field
    property string label
    property bool elideMiddle: false
    property alias text: input.text
    property alias input: input
    width: 177
    spacing: 4
    Text { text: field.label; height: 20; verticalAlignment: Text.AlignVCenter; color: theme.ink; font.family: uiFontFamily; font.pixelSize: 14 }
    TextField {
        id: input
        width: parent.width
        height: 28
        leftPadding: 10
        rightPadding: 10
        topPadding: 0
        bottomPadding: 0
        hoverEnabled: true
        color: (field.elideMiddle && !input.activeFocus && input.text.length > 0) ? "transparent"
             : (input.enabled ? theme.ink : theme.muted)
        placeholderTextColor: theme.muted
        font.family: uiFontFamily
        font.pixelSize: 15
        selectedTextColor: "white"
        selectionColor: theme.accent
        selectByMouse: true
        Accessible.name: field.label
        Text {
            anchors.fill: parent
            anchors.leftMargin: input.leftPadding
            anchors.rightMargin: input.rightPadding
            visible: field.elideMiddle && !input.activeFocus && input.text.length > 0
            text: input.text
            textFormat: Text.PlainText
            font: input.font
            color: input.enabled ? theme.ink : theme.muted
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideMiddle
        }
        background: RoundedBox {
            color: input.enabled ? theme.field : theme.raised
            radius: theme.fieldRadius
            borderWidth: theme.hairline
            borderColor: input.activeFocus ? theme.accent : (input.hovered && input.enabled ? theme.borderHover : theme.border)
        }
    }
}
