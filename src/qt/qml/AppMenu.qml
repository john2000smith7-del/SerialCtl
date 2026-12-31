import QtQuick 2.15
import QtQuick.Window 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Menu {
    id: menu
    padding: 6
    margins: 8
    overlap: 2
    delegate: AppMenuItem {}
    contentItem: ListView {
        implicitHeight: contentHeight
        model: menu.contentModel
        interactive: Window.window ? contentHeight + menu.topPadding + menu.bottomPadding > Window.window.height : false
        clip: true
        currentIndex: menu.currentIndex
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: AppScrollBar {}
    }
    background: RoundedBox {
        implicitWidth: 180
        implicitHeight: 40
        color: theme.panel
        radius: theme.cardRadius
        borderWidth: theme.hairline
        borderColor: theme.border
    }
}
