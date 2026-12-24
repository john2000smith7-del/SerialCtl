import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

ToolTip {
    id: tip
    delay: 450
    padding: 8
    Text {
        id: probe
        visible: false
        text: tip.text
        textFormat: Text.PlainText
        font.family: uiFontFamily
        font.pixelSize: 13
    }
    contentItem: Text {
        text: tip.text
        textFormat: Text.PlainText
        font.family: uiFontFamily
        font.pixelSize: 13
        color: theme.ink
        wrapMode: Text.Wrap
        width: Math.min(340, probe.implicitWidth)
    }
    background: RoundedBox {
        color: theme.panel
        radius: theme.fieldRadius
        borderWidth: theme.hairline
        borderColor: theme.border
    }
}
