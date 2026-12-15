import QtQuick 2.15
import QtQuick.Controls 2.15

Popup {
    id: box
    property var target: null
    property string selection
    readonly property bool exporting: !!target && target.session.exporting
    property int page: 0
    readonly property Item currentPage: page === 1 ? keys : page === 2 ? mcp : general
    anchors.centerIn: parent
    width: page === 1 ? 782 : 490
    height: Math.min(root.height-16, currentPage.implicitHeight+88)
    padding: 16
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    background: Rectangle { color: theme.panel; border.color: theme.border; radius: 14 }

    function present(view, index) {
        target = view
        selection = view ? view.selectionText() : ""
        actions.refresh()
        keys.reset(false)
        selectPage(index)
        open()
    }
    function selectPage(index) {
        keys.recording = -1
        keys.warning = ""
        page = index
        pages.contentY = 0
        if (opened) tabs.itemAt(index).forceActiveFocus()
    }
    Connections {
        target: root
        function onActiveFocusItemChanged() {
            const item = root.activeFocusItem
            if (!box.opened || !item || !root.inPane(item,box.currentPage)) return
            const y = item.mapToItem(pages.contentItem,0,0).y
            if (y < pages.contentY) pages.contentY = y
            else if (y+item.height > pages.contentY+pages.height)
                pages.contentY = y+item.height-pages.height
        }
    }
    onOpened: tabs.itemAt(page).forceActiveFocus()
    onClosed: {
        selection = ""
        target = null
        keys.recording = -1
    }
    Row {
        Repeater {
            id: tabs
            model: ["普通设置","快捷键设置","MCP 服务设置"]
            Tool {
                width: (box.availableWidth-40)/3
                label: modelData
                primary: box.page === index
                onClicked: box.selectPage(index)
            }
        }
        Tool { width: 40; label: "×"; hint: "关闭设置"; onClicked: box.close() }
    }
    Rectangle { y: 41; width: parent.width; height: 1; color: theme.border }
    Flickable {
        id: pages
        y: 54; width: parent.width; height: parent.height-y
        clip: true
        contentWidth: width
        contentHeight: box.currentPage.implicitHeight
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
        Column {
            id: general
            visible: box.page === 0
            width: 375; x: (pages.width-width)/2
            spacing: 7
            Text {
                width: parent.width; height: 22; elide: Text.ElideMiddle; textFormat: Text.PlainText
                text: box.target ? "当前会话  " + box.target.session.address : "尚未打开会话"
                color: theme.muted
            }
            TerminalActions { id: actions; width: parent.width; menu: box }
            Rectangle { width: parent.width; height: 1; color: theme.border }
            Row {
                Tool { width: 92; label: "宠物设置"; onClicked: { box.close(); petOptions.present() } }
                Tool {
                    width: 96; label: serialSharing.active ? "共享中" : "串口共享"
                    selected: serialSharing.active
                    onClicked: { box.close(); serialShareDialog.open() }
                }
                Tool { width: 92; label: "操作审计"; onClicked: { box.close(); auditDialog.open() } }
                Tool {
                    width: 95; label: powerController.authorized ? "Test 已开启" : "Test 授权"
                    selected: powerController.authorized
                    onClicked: {
                        box.close()
                        root.boardVisible = root.aiVisible = false
                        root.powerVisible = true
                    }
                }
            }
        }
        ShortcutSettings {
            id: keys; width: 736; x: (pages.width-width)/2
            visible: box.page === 1
            onClose: box.close()
        }
        McpSettings {
            id: mcp; width: 442; x: (pages.width-width)/2
            visible: box.page === 2
            onClose: box.close()
        }
    }
}
