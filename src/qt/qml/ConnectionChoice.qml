import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Column {
    id: field
    property string label
    property bool showLabel: true
    property int popupMinWidth: 0
    signal aboutToOpen()
    property alias input: box
    property alias model: box.model
    property alias index: box.currentIndex
    width: 177
    spacing: field.showLabel ? 4 : 0
    Text { visible: field.showLabel; text: field.label; height: 20; verticalAlignment: Text.AlignVCenter; color: theme.ink; font.family: uiFontFamily; font.pixelSize: 14 }
    ComboBox {
        id: box
        width: field.width
        height: 28
        font.family: uiFontFamily
        font.pixelSize: 15
        Accessible.name: field.label
        leftPadding: 10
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
        background: RoundedBox {
            radius: theme.fieldRadius
            color: !box.enabled || box.down ? theme.raised : theme.field
            borderWidth: theme.hairline
            borderColor: (box.activeFocus || box.down || box.popup.visible) ? theme.accent : (box.hovered && box.enabled ? theme.borderHover : theme.border)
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
                anchors.fill: parent; anchors.margins: 1; radius: theme.itemRadius
                color: parent.highlighted || (parent.selected && box.highlightedIndex<0) ? theme.accent :
                       parent.hovered ? theme.raised : "transparent"
            }
        }
        popup: Popup {
            onAboutToShow: field.aboutToOpen()
            y: box.height+4; width: Math.max(box.width, field.popupMinWidth); padding: 6
            implicitHeight: choices.implicitHeight+2*padding
            background: RoundedBox { radius: theme.cardRadius; color: theme.panel; borderWidth: theme.hairline; borderColor: theme.border }
            contentItem: ListView {
                id: choices
                implicitHeight: Math.min(box.count*28,224)
                clip: true; boundsBehavior: Flickable.StopAtBounds
                model: box.popup.visible ? box.delegateModel : null
                currentIndex: box.highlightedIndex
                ScrollBar.vertical: AppScrollBar {
                    id: scrollbar
                    policy: box.count>8 ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
                }
            }
        }
    }
}
