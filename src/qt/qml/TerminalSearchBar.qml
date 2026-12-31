import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

RoundedBox {
    id: bar
    property var target: null
    property string placeholder: "查找终端"
    property bool userPositioned: false
    property real dragX: 0
    property real dragY: 0
    visible: !!target
    width: Math.min(parent ? parent.width - 24 : 412, 412)
    height: 46
    x: parent ? Math.max(8, Math.min(parent.width - width - 8, userPositioned ? dragX : (parent.width - width - 16))) : 0
    y: parent ? Math.max(8, Math.min(parent.height - height - 8, userPositioned ? dragY : 12)) : 12
    color: theme.panel
    borderWidth: theme.hairline
    borderColor: theme.border
    radius: theme.cardRadius

    function openFor(view) {
        const wasVisible = visible
        if (target !== view) dismiss()
        if (!wasVisible) userPositioned = false
        target = view
        query.forceActiveFocus()
        query.selectAll()
    }
    function dismiss() {
        if (target) target.findText("")
        target = null
        query.clear()
        userPositioned = false
    }
    function close() {
        const view = target
        dismiss()
        if (view && view.visible) view.forceActiveFocus()
    }
    MouseArea {
        anchors.fill: parent
        cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
        property point startPt: Qt.point(0, 0)
        property point startBar: Qt.point(0, 0)
        onPressed: {
            if (!bar.parent) return
            startPt = mapToItem(bar.parent, mouse.x, mouse.y)
            startBar = Qt.point(bar.x, bar.y)
        }
        onPositionChanged: {
            if (!pressed || !bar.parent) return
            const cur = mapToItem(bar.parent, mouse.x, mouse.y)
            bar.dragX = Math.max(8, Math.min(bar.parent.width - bar.width - 8, startBar.x + (cur.x - startPt.x)))
            bar.dragY = Math.max(8, Math.min(bar.parent.height - bar.height - 8, startBar.y + (cur.y - startPt.y)))
            bar.userPositioned = true
        }
    }
    TextField {
        id: query
        x: 7; y: 7; height: 32; width: parent.width - 194
        placeholderText: bar.placeholder
        placeholderTextColor: theme.muted
        color: theme.ink
        font.pixelSize: 15
        selectByMouse: true
        selectionColor: theme.accent
        selectedTextColor: "white"
        hoverEnabled: true
        background: RoundedBox { color: theme.field; radius: theme.fieldRadius; borderWidth: theme.hairline; borderColor: query.activeFocus ? theme.accent : (query.hovered ? theme.borderHover : theme.border) }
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
