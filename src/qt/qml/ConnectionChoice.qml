import QtQuick 2.15
import QtQuick.Controls 2.15

Column {
    id: field
    property string label
    property bool showLabel: true
    property alias input: box
    property alias model: box.model
    property alias index: box.currentIndex
    width: 177
    Text { visible: field.showLabel; text: field.label; height: 24; color: theme.ink; font.pixelSize: 15 }
    ComboBox {
        id: box
        width: field.width
        height: 28
        font.pixelSize: 15
        Accessible.name: field.label
        leftPadding: 8
        rightPadding: 30
        topPadding: 0
        bottomPadding: 0
        palette.base: theme.field
        palette.text: theme.ink
        palette.buttonText: theme.ink
        palette.button: theme.panel
        palette.window: theme.panel
        palette.windowText: theme.ink
        palette.highlight: theme.accent
        indicator: Item {
            x: box.width - 21
            y: 11
            width: 10
            height: 6
            Repeater {
                model: 2
                Rectangle {
                    x: index * 5
                    y: 2
                    width: 7
                    height: 1
                    rotation: index ? -45 : 45
                    color: theme.ink
                }
            }
        }
        background: Rectangle {
            radius: 8
            color: theme.field
            border.color: box.activeFocus ? theme.accent : theme.border
        }
    }
}
