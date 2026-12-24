import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

MenuSeparator {
    id: sep
    padding: 0
    topPadding: 5
    bottomPadding: 5
    leftPadding: 8
    rightPadding: 8
    contentItem: Rectangle {
        implicitWidth: 168
        implicitHeight: theme.hairline
        color: theme.border
    }
}
