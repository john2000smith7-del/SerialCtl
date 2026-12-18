import QtQuick 2.15
import QtQuick.Controls 2.15

Rectangle {
    id: bar
    property var target: null
    visible: !!target
    width: Math.min(parent.width - 24, 412)
    height: 46
    x: parent.width - width - 16
    y: target && target.matchAtTop ? parent.height - height - 12 : 12
    color: theme.panel
    border.color: theme.border
    radius: 10

    function openFor(view) {
        if (target !== view) dismiss()
        target = view
        query.forceActiveFocus()
        query.selectAll()
    }
    function dismiss() {
        if (target) target.findText("")
        target = null
        query.clear()
    }
    function close() {
        const view = target
        dismiss()
        if (view && view.visible) view.forceActiveFocus()
    }
    MouseArea { anchors.fill: parent }
    TextField {
        id: query
        x: 7; y: 7; height: 32; width: parent.width - 194
        placeholderText: "查找终端"
        placeholderTextColor: theme.muted
        color: theme.ink
        font.pixelSize: 15
        selectByMouse: true
        selectionColor: theme.accent
        selectedTextColor: "white"
        background: Rectangle { color: theme.field; radius: 7; border.color: theme.accent }
        onTextChanged: if (bar.target) bar.target.findText(text)
        Keys.onPressed: {
            if (event.key === Qt.Key_Escape) bar.close()
            else if (terminalKeys.isFind(event.key, event.modifiers)) selectAll()
            else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter ||
                     event.key === Qt.Key_Down || event.key === Qt.Key_Up)
                bar.target.stepSearch(event.key === Qt.Key_Up || (event.modifiers & Qt.ShiftModifier) ? -1 : 1)
            else return
            event.accepted = true
        }
    }
    Text {
        x: query.x + query.width; width: 84; height: parent.height
        verticalAlignment: Text.AlignVCenter; horizontalAlignment: Text.AlignHCenter
        font.pixelSize: 13; color: theme.muted
        text: bar.target ? bar.target.searchCount : ""
    }
    Row {
        x: parent.width - 102; y: 7
        Tool { glyph: 18; hint: "上一个匹配结果"; onClicked: bar.target.stepSearch(-1) }
        Tool { glyph: 12; hint: "下一个匹配结果"; onClicked: bar.target.stepSearch(1) }
        Tool { glyph: 29; hint: "关闭查找"; onClicked: bar.close() }
    }
}
