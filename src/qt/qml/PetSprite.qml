import QtQuick 2.15
import SerialCtl 1.0

Item {
    id: sprite
    property var frame
    property int side: 180
    property bool floating: false
    readonly property bool interacting: pointer.containsMouse || pointer.pressed
    RoundedBox {
        width: parent.width
        height: 28; radius: theme.cardRadius
        visible: !!label.text
        color: theme.panel; borderWidth: theme.hairline; borderColor: theme.border
        Text {
            id: label
            anchors.centerIn: parent
            width: parent.width - 12; horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideRight; font.pixelSize: 13; color: theme.ink
            text: sprite.frame.label || ""
        }
    }
    Item {
        width: sprite.side
        height: sprite.side * (sprite.frame.breath || 1)
        x: (parent.width-width)/2 + Math.max(-20,Math.min(20,(sprite.frame.shift || 0)*width))
        y: parent.height-5-height-(sprite.frame.lift || 0)*width
        clip: true
        Image {
            source: sprite.frame.atlas || ""
            width: parent.width * (sprite.frame.external ? 1 : 8)
            height: sprite.frame.external ? parent.height : sourceSize.width ? parent.height * 8 * sourceSize.height/sourceSize.width : 0
            x: -((sprite.frame.cell || 0)%8)*parent.width
            y: -Math.floor((sprite.frame.cell || 0)/8)*parent.height
            mipmap: true
            id: atlas
            transform: Scale { origin.x: ((sprite.frame.cell || 0) % 8 + 0.5)*atlas.parent.width; xScale: sprite.frame.left ? -1 : 1 }
        }
    }
    MouseArea {
        id: pointer
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        hoverEnabled: true
        cursorShape: pressed && sprite.floating ? Qt.ClosedHandCursor : Qt.PointingHandCursor
        property point origin
        property bool moved
        onPressed: { origin = Qt.point(mouse.x,mouse.y); moved = false }
        onPositionChanged: {
            if (!sprite.floating || !(pressedButtons & Qt.LeftButton)) return
            var dx = mouse.x-origin.x, dy = mouse.y-origin.y
            if (!moved && Math.abs(dx)+Math.abs(dy)<4) return
            moved = true
            petWindow.place(petWindow.x+dx,petWindow.y+dy)
        }
        onClicked: {
            if (moved) return
            if (mouse.button === Qt.RightButton) petOptions.present()
            else companion.tap()
        }
        onDoubleClicked: if (sprite.floating) { root.showNormal(); root.raise(); root.requestActivate() }
    }
}
