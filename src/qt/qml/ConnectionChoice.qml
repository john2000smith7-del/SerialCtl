import QtQuick 2.15
import QtQuick.Controls 2.15

Column {
    id: field
    property string label
    property bool showLabel: true
    signal aboutToOpen()
    property alias input: box
    property alias model: box.model
    property alias index: box.currentIndex
    width: 177
    Text { visible: field.showLabel; text: field.label; height: 24; color: theme.ink; font.family: uiFontFamily; font.pixelSize: 15 }
    ComboBox {
        id: box
        width: field.width
        height: 28
        font.family: uiFontFamily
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
        contentItem: TextField {
            text: box.editable ? box.editText : box.displayText
            enabled: box.editable; readOnly: box.down
            validator: box.validator; inputMethodHints: box.inputMethodHints
            selectByMouse: box.editable; autoScroll: box.editable
            padding: 0; background: null
            font: box.font; verticalAlignment: TextInput.AlignVCenter
            selectionColor: theme.accent; selectedTextColor: "white"
            color: box.editable ? (box.enabled ? theme.ink : theme.muted) : "transparent"
            Text {
                anchors.fill: parent; visible: !box.editable
                text: box.displayText; textFormat: Text.PlainText
                font: box.font; elide: Text.ElideRight; verticalAlignment: Text.AlignVCenter
                color: box.enabled ? theme.ink : theme.muted
            }
        }
        indicator: Icon {
            x: box.width-25; y: Math.round((box.height-height)/2)
            width: 15; height: width; glyph: 12; tint: box.enabled ? theme.ink : theme.muted
        }
        background: Rectangle {
            radius: 8
            color: !box.enabled || box.down ? theme.raised : theme.field
            border.color: box.activeFocus || box.hovered || box.down ? theme.accent : theme.border
        }
        delegate: ItemDelegate {
            width: choices.width-(scrollbar.visible ? 11 : 0); height: 28
            leftPadding: 8; rightPadding: 8; topPadding: 0; bottomPadding: 0
            highlighted: index===box.highlightedIndex
            readonly property bool selected: index===box.currentIndex
            text: box.textAt(index)
            contentItem: Text {
                text: parent.text; textFormat: Text.PlainText; font: box.font
                color: parent.highlighted || (parent.selected && box.highlightedIndex<0) ? "white" : theme.ink
                elide: Text.ElideRight; verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                anchors.fill: parent; anchors.margins: 1; radius: 6
                color: parent.highlighted || (parent.selected && box.highlightedIndex<0) ? theme.accent :
                       parent.hovered ? theme.raised : "transparent"
            }
        }
        popup: Popup {
            onAboutToShow: field.aboutToOpen()
            y: box.height+2; width: box.width; padding: 3
            implicitHeight: choices.implicitHeight+2*padding
            background: Rectangle { radius: 8; color: theme.field; border.color: theme.border }
            contentItem: ListView {
                id: choices
                implicitHeight: Math.min(box.count*28,224)
                clip: true; boundsBehavior: Flickable.StopAtBounds
                model: box.popup.visible ? box.delegateModel : null
                currentIndex: box.highlightedIndex
                ScrollBar.vertical: ScrollBar {
                    id: scrollbar
                    policy: box.count>8 ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
                    width: 10; padding: 2
                    contentItem: Rectangle { radius: 3; color: scrollbar.pressed ? theme.muted : theme.border }
                }
            }
        }
    }
}
