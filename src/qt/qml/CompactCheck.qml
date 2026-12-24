import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

CheckBox {
    id: check
    leftPadding: 0; rightPadding: 6; topPadding: 4; bottomPadding: 4; spacing: 8
    font.family: uiFontFamily; font.pixelSize: 15
    indicator: RoundedBox {
        width: 16; height: 16
        y: theme.snap((parent.height - height) / 2)
        radius: 2
        borderWidth: theme.hairline
        color: check.checked ? theme.accent : check.enabled ? theme.field : theme.raised
        borderColor: check.checked || check.activeFocus || check.down ? theme.accent : theme.border
        Icon {
            x: theme.snap((parent.width - width) / 2)
            y: theme.snap((parent.height - height) / 2)
            width: 12; height: 12
            glyph: 15; tint: "white"; visible: check.checked
        }
    }
    contentItem: Text {
        leftPadding: check.indicator.width+check.spacing; verticalAlignment: Text.AlignVCenter
        text: check.text; textFormat: Text.PlainText; font: check.font
        elide: Text.ElideRight; color: check.enabled ? theme.ink : theme.muted
    }
}
