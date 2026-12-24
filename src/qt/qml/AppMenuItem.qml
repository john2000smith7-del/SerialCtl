import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

MenuItem {
    id: item
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: 32
    padding: 0
    leftPadding: item.checkable ? 30 : 10
    rightPadding: item.subMenu ? 28 : 10
    topPadding: 0
    bottomPadding: 0
    spacing: 6
    font.family: uiFontFamily
    font.pixelSize: 14
    opacity: enabled ? 1 : 0.45

    indicator: Item {
        x: 8
        y: theme.snap((item.height - height) / 2)
        width: 16
        height: 16
        visible: item.checkable
        Icon {
            x: theme.snap((parent.width - width) / 2)
            y: theme.snap((parent.height - height) / 2)
            width: 14
            height: 14
            glyph: 15
            visible: item.checked
            tint: item.down ? "white" : theme.accent
        }
    }

    arrow: Icon {
        x: item.width - width - 8
        y: theme.snap((item.height - height) / 2)
        width: 14
        height: 14
        glyph: 13
        rotation: 180
        visible: item.subMenu !== null
        tint: item.down ? "white" : theme.muted
    }

    contentItem: Text {
        text: item.text
        textFormat: Text.PlainText
        font: item.font
        color: item.down ? "white" : theme.ink
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    background: Rectangle {
        implicitWidth: 168
        implicitHeight: 32
        radius: theme.itemRadius
        color: item.down ? theme.accent : item.highlighted ? theme.raised : "transparent"
    }
}
