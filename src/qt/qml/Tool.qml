import QtQuick 2.15
import QtQuick.Controls 2.15

Rectangle {
    id: tool
    property string label: ""
    property string hint: label
    property int glyph: -1
    property int iconSize: toolbar ? 24 : 16
    property bool toolbar: false
    property bool primary: false
    property bool selected: false
    property bool compact: false
    property color ink: theme.ink
    property real turn: 0
    signal clicked()
    width: 32
    height: 32
    radius: height / 2
    color: primary || area.pressed ? theme.accent : selected || area.containsMouse ? theme.raised : "transparent"
    Accessible.role: Accessible.Button
    Accessible.name: hint
    Accessible.onPressAction: if (enabled) clicked()
    activeFocusOnTab: enabled
    Keys.onSpacePressed: clicked()
    Keys.onReturnPressed: clicked()
    border.width: activeFocus ? 1 : 0
    border.color: theme.accent
    Row {
        anchors.centerIn: parent
        spacing: 6
        Icon {
            visible: tool.glyph >= 0
            anchors.verticalCenter: parent.verticalCenter
            glyph: Math.max(0, tool.glyph)
            toolbar: tool.toolbar
            white: theme.dark || area.pressed || tool.primary
            tint: !tool.enabled ? theme.muted : area.pressed || tool.primary ? "white" : tool.ink
            opacity: !tool.enabled && tool.toolbar ? 0.55 : 1
            width: tool.iconSize
            height: width
            rotation: tool.turn
        }
        Text {
            visible: !tool.compact && text.length > 0
            anchors.verticalCenter: parent.verticalCenter
            text: tool.label
            color: !tool.enabled ? theme.muted : area.pressed || tool.primary ? "white" : tool.ink
            font.family: uiFontFamily
            font.pixelSize: 15
        }
    }
    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        onClicked: tool.clicked()
    }
    ToolTip.visible: area.containsMouse && hint.length > 0 && (compact || !label)
    ToolTip.delay: 550
    ToolTip.text: hint
}
