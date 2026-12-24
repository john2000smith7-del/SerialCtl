import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

RoundedBox {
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
    property int padX: height <= 28 ? theme.buttonPadXCompact : theme.buttonPadX
    readonly property bool hasText: !compact && label.length > 0
    readonly property alias hovered: area.containsMouse
    signal clicked()
    implicitHeight: 32
    implicitWidth: hasText ? Math.ceil(contentRow.implicitWidth) + padX * 2 : height
    width: implicitWidth
    height: implicitHeight
    radius: height / 2
    color: primary || area.pressed ? theme.accent : selected || area.containsMouse ? theme.raised : "transparent"
    Accessible.role: Accessible.Button
    Accessible.name: hint
    Accessible.onPressAction: if (enabled) clicked()
    activeFocusOnTab: enabled
    Keys.onSpacePressed: clicked()
    Keys.onReturnPressed: clicked()
    borderWidth: activeFocus && !primary ? theme.hairline : 0
    borderColor: theme.accent
    Row {
        id: contentRow
        x: theme.snap((parent.width - width) / 2)
        y: theme.snap((parent.height - height) / 2)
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
    AppToolTip {
        visible: area.containsMouse && tool.hint.length > 0 && (tool.compact || !tool.label || tool.hint !== tool.label)
        delay: 550
        text: tool.hint
    }
}
