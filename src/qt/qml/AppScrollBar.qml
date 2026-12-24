import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

ScrollBar {
    id: bar
    policy: ScrollBar.AsNeeded
    padding: 2
    hoverEnabled: true
    readonly property real trackSpan: orientation === Qt.Horizontal ? width : height
    readonly property var flick: parent && parent.contentHeight !== undefined ? parent
                               : (parent && parent.contentItem && parent.contentItem.contentHeight !== undefined ? parent.contentItem : null)
    readonly property bool hasRealOverflow: !flick ? true
        : (orientation === Qt.Horizontal
            ? (flick.width > 0 && flick.contentWidth > flick.width + 4)
            : (flick.height > 0 && flick.contentHeight > flick.height + 4))
    readonly property bool shown: policy !== ScrollBar.AlwaysOff && trackSpan >= 16 &&
        size > 0 && size < 0.995 && hasRealOverflow &&
        size < 1 - (4.0 / Math.max(trackSpan, 36))
    visible: policy !== ScrollBar.AlwaysOff &&
        (policy === ScrollBar.AlwaysOn ? (trackSpan >= 16 && size > 0 && size < 0.999 && hasRealOverflow) : shown)
    implicitWidth: orientation === Qt.Vertical ? 10 : Math.max(implicitBackgroundWidth + leftInset + rightInset, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: orientation === Qt.Horizontal ? 10 : Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitContentHeight + topPadding + bottomPadding)
    minimumSize: {
        const span = orientation === Qt.Horizontal ? width : height
        return span > 0 ? Math.min(0.55, Math.max(18, Math.min(28, span * 0.45)) / span) : 0.1
    }
    background: Item {}
    contentItem: RoundedBox {
        visible: bar.visible
        implicitWidth: 6
        implicitHeight: 6
        radius: Math.min(width, height) / 2
        borderWidth: 0
        color: bar.pressed ? theme.scrollThumbPressed
             : bar.hovered ? theme.scrollThumbHover
             : theme.scrollThumb
        opacity: bar.visible ? (bar.pressed ? 1.0 : bar.hovered ? 0.96 : 0.85) : 0.0
        Behavior on opacity { NumberAnimation { duration: 120 } }
    }
}
