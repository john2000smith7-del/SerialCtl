import QtQuick 2.15
import QtQuick.Window 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

ApplicationWindow {
    id: root
    property bool discardOnClose: false
    onClosing: {
        if (boardTest.fullRun) {
            close.accepted = false
            root.showBoard()
            statusPopup.show("请先停止板卡测试并等待下电确认")
            return
        }
        if (notebook.dirty && !discardOnClose) {
            close.accepted = false
            confirm.openFor("")
        } else { petWindow.hide(); sessions.disconnectAll() }
    }
    Popup {
        id: confirm
        property string pending: ""
        function openFor(path) {
            pending = path
            open()
        }
        function proceed(saveFirst) {
            if (saveFirst && !notebook.save()) return
            close()
            if (pending.length) notebook.loadFile(pending)
            else {
                root.discardOnClose = true
                root.close()
            }
        }
        anchors.centerIn: parent
        modal: true
        focus: true
        width: 388
        height: 126
        padding: 20
        background: Rectangle { color: theme.panel; radius: 12; border.color: theme.border }
        Column {
            spacing: 22
            Text { text: "命令笔记尚未保存，" + (confirm.pending.length ? "导入" : "退出") + "前是否保存？"; color: theme.ink }
            Row {
                spacing: 12
                Tool { label: "取消"; width: 108; onClicked: confirm.close() }
                Tool { label: "不保存"; width: 108; onClicked: confirm.proceed(false) }
                Tool { label: "保存"; primary: true; width: 108; onClicked: confirm.proceed(true) }
            }
        }
    }
    Popup {
        id: statusPopup
        x: (root.width - width) / 2
        y: root.height - height - 26
        padding: 12
        closePolicy: Popup.NoAutoClose
        background: Rectangle { color: theme.ink; radius: 10 }
        property string message
        contentItem: Text { text: statusPopup.message; color: theme.field; textFormat: Text.PlainText }
        Timer { id: hideNotice; interval: 2800; onTriggered: statusPopup.close() }
        function show(value) { message = value || notebook.status; open(); hideNotice.restart() }
        Component.onCompleted: if (notebook.status.length) Qt.callLater(show)
        Connections {
            target: notebook
            function onStatusChanged() { statusPopup.show() }
        }
    }

    visible: true
    title: "SerialCtl"
    width: 1292
    height: 726
    minimumWidth: 800
    minimumHeight: 520
    color: theme.window
    font.family: uiFontFamily
    font.pixelSize: 15
    property int themeMode: 0
    property bool timestamps: true
    property bool rightPaste: true
    Palette { id: theme; mode: root.themeMode }
    TerminalMenu { id: terminalMenu }
    SessionMenu { id: sessionMenu }
    Connections {
        target: powerController
        function onCardError(message) { statusPopup.show(message) }
    }
    SettingsDialog { id: settingsDialog }
    AuditDialog { id: auditDialog }
    SerialShareDialog { id: serialShareDialog }
    onTerminalSessionChanged: {
        if (searchBar) searchBar.dismiss()
        if (terminalMenu) terminalMenu.close()
        if (settingsDialog) settingsDialog.close()
    }
    property bool collapsed: false
    readonly property bool autoCollapse: width < left.width + 774
    property bool leftCollapsed: false
    property int preferredWidth: 348
    property int preferredLeft: 178
    property real progress: (collapsed || autoCollapse) ? 1 : 0
    readonly property TerminalSession terminalSession: sessions.current
    property bool boardVisible: false
    property bool boardVisited: false
    function showBoard() {
        boardVisited=true
        powerVisible=aiVisible=false
        boardVisible=true
    }
    property bool aiVisible: false
    property bool powerVisible: false
    readonly property var powerCard: powerController.card
    onPowerVisibleChanged: if (powerVisible) powerController.openCard()
    onPowerCardChanged: {
        if (!powerCard.open && powerVisible) {
            powerVisible=false
            Qt.callLater(focusTerminal)
        }
    }
    property bool busy: terminalSession.connected || terminalSession.connecting
    readonly property bool narrow: width < 840
    readonly property int expanded: Math.max(260, Math.min(preferredWidth, width - left.width - 448))
    onProgressChanged: if (progress > 0 && notes.editing) root.focusTerminal()
    Behavior on progress {
        NumberAnimation { duration: 200; easing.type: Easing.InOutCubic }
    }
    function inPane(item,container) {
        while (item) {
            if (item===container) return true
            item=item.parent
        }
        return false
    }
    readonly property bool paneKeys: !!activeFocusItem && !inPane(activeFocusItem,Overlay.overlay)
    Shortcut {
        sequence: terminalKeys.labels[TerminalShortcuts.NextPane] || ""
        enabled: root.paneKeys; autoRepeat: false
        onActivated: root.movePane(1)
    }
    Shortcut {
        sequence: terminalKeys.labels[TerminalShortcuts.PreviousPane] || ""
        enabled: root.paneKeys; autoRepeat: false
        onActivated: root.movePane(-1)
    }
    function movePane(step) {
        const view=terminals.itemAt(sessions.selected)
        const items=[]
        if (sessionList.visible && sessionList.cardCount) items.push(sessionList)
        if (boardVisible) items.push(station)
        else if (aiVisible) items.push(assistantPane)
        else if (powerVisible) items.push(supply)
        if (view && view.visible && view.height>0) items.push(view)
        if (sideContent.visible && sideContent.enabled && !boardVisible) items.push(sidePanel)
        if (!items.length) return
        let i=0
        for (let j=0;j<items.length;j++) {
            if (inPane(activeFocusItem,items[j])) { i=(j+step+items.length)%items.length; break }
        }
        const next=items[i]
        if (next===sidePanel && notes.visible) notes.focusEditor()
        else if (next===sidePanel && sftpPane.visible && sftpPane.online) sftpPane.focusList()
        else if (next===assistantPane) assistantPane.focusPrompt()
        else if (next===view || next===sessionList) next.forceActiveFocus()
        else {
            const child=next.nextItemInFocusChain(true)
            if (child && inPane(child,next)) child.forceActiveFocus()
            else next.forceActiveFocus()
        }
    }
    function focusTerminal() {
        const view = terminals.itemAt(sessions.selected)
        if (view && view.visible && view.enabled && view.height>0) view.forceActiveFocus()
    }
    function activateSession(index,keyboard) {
        if (powerCard.open && index===sessionList.count) {
            boardVisible=aiVisible=false
            powerVisible=true
            if (keyboard) {
                sessionList.forceActiveFocus()
                sessionList.positionViewAtEnd()
            } else supply.forceActiveFocus()
            return
        }
        root.boardVisible=false
        root.aiVisible=false
        root.powerVisible=false
        sessions.select(index)
        if (keyboard) {
            sessionList.forceActiveFocus()
            sessionList.positionViewAtIndex(index,ListView.Contain)
        } else root.focusTerminal()
    }
    Rectangle {
        id: toolbar
        x: 12
        y: 14
        height: 44
        width: nav.width + 8
        radius: 22
        color: theme.panel
        border.color: theme.border
        Row {
            id: nav
            anchors.centerIn: parent
            spacing: 8
            Repeater {
                model: ["SSH", "串口", "Telnet", "CMD", "电源", "AI", "测试"]
                Tool {
                    toolbar: true
                    label: modelData
                    glyph: [0,1,2,4,5,9,4][index]
                    compact: root.narrow
                    width: compact ? 48 : [96,94,108,100,94,84,94][index]
                    height: 36
                    selected: index === 6 ? root.boardVisible : index === 5 ? root.aiVisible : index === 4 && (root.powerVisible || !!powerController.state.connected)
                    onClicked: {
                        if (index===6) {
                            if (root.boardVisible) root.boardVisible=false
                            else root.showBoard()
                            return
                        }
                        root.boardVisible=false
                        if (index === 5) {
                            root.powerVisible = false
                            root.aiVisible = !root.aiVisible
                            if (root.aiVisible) assistantPane.focusPrompt()
                            else root.focusTerminal()
                        } else if (index === 4) {
                            root.aiVisible = false
                            root.powerVisible = !root.powerVisible
                            if (!root.powerVisible) root.focusTerminal()
                        } else if (index < 3) dialog.showFor(index)
                        else {
                            sessions.openCmd()
                            root.activateSession(sessions.selected,false)
                        }
                    }
                }
            }
        }
    }
    Image {
        x: toolbar.x + toolbar.width + 12
        y: 17
        width: Math.min(246, Math.max(0, root.width - x - 156))
        height: 38
        visible: theme.christmas && width >= 84
        source: "qrc:/art/garland.png"
        fillMode: Image.PreserveAspectFit
        mipmap: true
    }
    Image {
        x: root.width - 132
        y: 26
        width: 39
        height: 20
        visible: theme.christmas && x > toolbar.x + toolbar.width + 30
        source: "qrc:/art/holly.png"
        mipmap: true
    }
    Tool {
        x: root.width - 84
        y: 18
        width: 36
        height: 36
        glyph: 8
        iconSize: 18
        toolbar: true
        hint: serialSharing.active ? "终端设置 · 串口共享中\n" + serialSharing.status : "终端设置"
        Rectangle {
            visible: serialSharing.active
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 3
            width: 8; height: 8; radius: 4
            color: theme.accent
        }
        onClicked: settingsDialog.present(terminals.itemAt(sessions.selected),0)
    }
    Tool {
        x: root.width - 44
        y: 18
        width: 36
        height: 36
        toolbar: true
        glyph: theme.christmas ? -1 : theme.dark ? 7 : 6
        hint: "切换主题"
        onClicked: root.themeMode = (root.themeMode + 1) % 3
        Image {
            anchors.centerIn: parent
            visible: theme.christmas
            source: "qrc:/art/tree.png"
            width: 16
            height: 19
            mipmap: true
        }
    }
    Rectangle {
        id: left
        x: 12
        y: 70
        width: root.leftCollapsed ? 48 : Math.min(root.preferredLeft, root.width - 508)
        height: root.height - 82
        color: theme.panel
        border.color: theme.border
        radius: 12
        Tool {
            x: root.leftCollapsed ? 8 : 10
            y: 16
            glyph: 25
            hint: "连接列表"
            onClicked: root.leftCollapsed = !root.leftCollapsed
        }
        Item {
            anchors.fill: parent
            visible: !root.leftCollapsed
            Tool {
                x: 90
                y: 16
                label: "✕"
                readonly property bool live: root.powerVisible ? root.powerCard.live : root.busy
                ink: live ? theme.danger : theme.muted
                hint: live ? "断开" : "关闭"
                enabled: root.powerVisible ? !boardTest.fullRun && !!root.powerCard.close : sessions.selected >= 0
                onClicked: sessionMenu.header(terminalSession,live ? "disconnect" : "close",root.powerVisible)
            }
            Tool {
                x: 130
                y: 16
                glyph: 14
                hint: "重新连接"
                enabled: !root.powerVisible && sessions.selected >= 0 && !root.busy
                onClicked: sessionMenu.header(terminalSession,"reconnect")
            }
            Tool {
                x: 16; y: 56; width: parent.width-32; visible: root.boardVisited
                selected: root.boardVisible; label: boardTest.state.running ? "工位运行中" : "板卡测试"
                onClicked: root.showBoard()
            }
            ListView {
                id: sessionList
                readonly property int cardCount: count + (root.powerCard.open ? 1 : 0)
                keyNavigationEnabled: false
                Keys.onPressed: {
                    if (cardCount && (event.key===Qt.Key_Menu || (event.key===Qt.Key_F10 && event.modifiers===Qt.ShiftModifier))) {
                        event.accepted=true
                        const target=root.powerVisible ? footerItem : currentItem
                        if (!event.isAutoRepeat && target)
                            sessionMenu.present(root.powerVisible ? null : sessions.current,target.mapToItem(root.contentItem,32,36))
                        return
                    }
                    if (!cardCount || (event.modifiers & ~Qt.KeypadModifier)) return
                    const pageRows=Math.max(1,Math.floor((height+spacing)/(48+spacing))-1)
                    let row=root.powerVisible ? count : sessions.selected
                    switch (event.key) {
                    case Qt.Key_Up: --row; break
                    case Qt.Key_Down: ++row; break
                    case Qt.Key_Home: row=0; break
                    case Qt.Key_End: row=cardCount-1; break
                    case Qt.Key_PageUp: row-=pageRows; break
                    case Qt.Key_PageDown: row+=pageRows; break
                    case Qt.Key_Return:
                    case Qt.Key_Enter:
                        event.accepted=true
                        root.activateSession(Math.max(0,row),false)
                        return
                    default: return
                    }
                    event.accepted=true
                    root.activateSession(Math.max(0,Math.min(cardCount-1,row)),true)
                }
                x: 16
                y: root.boardVisited ? 96 : 62
                width: parent.width - 32
                height: Math.max(48, parent.height - y - (pet.visible ? 360 : 148))
                clip: true
                spacing: 6
                model: sessions
                currentIndex: sessions.selected
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}
                footer: Item {
                    width: sessionList.width; height: root.powerCard.open ? 48 + (sessionList.count ? 6 : 0) : 0
                    Rectangle {
                        objectName: "powerConnectionCard"
                        visible: root.powerCard.open; anchors.bottom: parent.bottom
                        width: parent.width; height: 48; radius: 12
                        color: root.powerVisible ? theme.accent : theme.raised
                        border.width: sessionList.activeFocus && root.powerVisible ? 2 : 0
                        border.color: theme.danger
                        Icon {
                            x: 10; y: 12; width: 24; height: width
                            glyph: 5; toolbar: true; white: root.powerVisible || theme.dark
                        }
                        Column {
                            x: 40; y: 4; width: parent.width-44
                            Text {
                                width: parent.width; elide: Text.ElideRight; textFormat: Text.PlainText
                                text: root.powerCard.alias || root.powerCard.address || ""
                                color: root.powerVisible ? "white" : theme.ink; font.pixelSize: 13
                            }
                            Row {
                                width: parent.width; spacing: 5
                                Rectangle {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 6; height: 6; radius: 3
                                    color: root.powerCard.connected ? (root.powerVisible ? "white" : theme.accent) :
                                           root.powerVisible ? "#f48f91" : theme.danger
                                }
                                Text {
                                    width: parent.width-11; elide: Text.ElideRight; textFormat: Text.PlainText
                                    text: root.powerCard.label || ""; font.pixelSize: 12
                                    color: root.powerVisible ? "white" : root.powerCard.warning ? theme.danger : theme.muted
                                }
                            }
                        }
                        MouseArea {
                            anchors.fill: parent; hoverEnabled: true
                            acceptedButtons: Qt.LeftButton | Qt.RightButton
                            ToolTip.visible: containsMouse && !sessionMenu.visible
                            ToolTip.delay: 450
                            ToolTip.text: ((root.powerCard.alias || root.powerCard.address || "") + "\n" +
                                (root.powerCard.label || "")).replace(/&/g,"&amp;").replace(/</g,"&lt;")
                            onClicked: {
                                if (mouse.button===Qt.RightButton) sessionMenu.present(null,mapToItem(root.contentItem,mouse.x,mouse.y))
                                else root.activateSession(sessionList.count,false)
                            }
                        }
                    }
                }
                delegate: Rectangle {
                    width: sessionList.width
                    height: 48
                    radius: 12
                    readonly property bool chosen: !root.boardVisible && !root.powerVisible && !root.aiVisible && index === sessions.selected
                    border.width: sessionList.activeFocus && !root.powerVisible && index===sessions.selected ? 2 : 0
                    border.color: theme.danger
                    color: chosen ? theme.accent : theme.raised
                    Icon {
                        x: 10
                        y: 12
                        glyph: channel.ssh ? 0 : channel.cmd ? 4 : channel.serial ? 1 : 2
                        toolbar: true
                        white: chosen || theme.dark
                        width: 24
                        height: width
                    }
                    Column {
                        x: 40
                        y: 4
                        width: parent.width - 44
                        Text {
                            width: parent.width
                            id: sessionAddress
                            text: cardAlias || channel.address
                            textFormat: Text.PlainText
                            color: chosen ? "white" : theme.ink
                            elide: Text.ElideRight
                            font.pixelSize: 13
                        }
                        Text {
                            width: parent.width
                            elide: Text.ElideRight
                            id: sessionState
                            text: (unreadStatus ? "新状态 · " : "") + (channel.connected ? "● 已连接" : channel.connecting ? "连接中" : "已断开") +
                                  (channel.logLabel ? " · " + channel.logLabel : "")
                            color: chosen ? "white" : unreadStatus ? (channel.connected ? theme.accent : theme.danger) : theme.muted
                            font.pixelSize: 12
                        }
                    }
                    MouseArea {
                        anchors.fill: parent
                        hoverEnabled: true
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        ToolTip.visible: containsMouse && !sessionMenu.visible && (!!cardAlias || sessionAddress.truncated || sessionState.truncated || unreadStatus)
                        ToolTip.delay: 450
                        ToolTip.text: (channel.address+"\n"+channel.status).replace(/&/g,"&amp;").replace(/</g,"&lt;")
                        onClicked: {
                            if (mouse.button===Qt.RightButton)
                                sessionMenu.present(channel,mapToItem(root.contentItem,mouse.x,mouse.y))
                            else root.activateSession(index,false)
                        }
                    }
                }
            }
            Image {
                source: "qrc:/art/holly.png"
                visible: theme.christmas
                x: 28
                y: parent.height - 192
                width: 48
                height: 26
                mipmap: true
            }
            Rectangle {
                x: 16
                width: parent.width - 32
                y: parent.height - 138
                height: 1
                color: theme.border
            }
            Text {
                x: 16
                y: parent.height - 132
                width: parent.width - 32
                height: 74
                text: root.powerCard.warning ? "电源输出未确认，请检查硬件。\n" + terminalSession.status :
                      root.powerVisible ? powerController.notice : terminalSession.status
                textFormat: Text.PlainText
                wrapMode: Text.WrapAnywhere
                elide: Text.ElideRight
                color: root.powerCard.warning ? theme.danger : theme.muted
                font.pixelSize: 13
            }
            Tool {
                x: 16
                width: parent.width - 32
                y: parent.height - 48
                selected: true
                readonly property bool live: sessions.busy || root.powerCard.live
                label: live ? "全部断开" : "全部关闭"
                ink: live ? theme.danger : theme.muted
                enabled: sessionList.cardCount > 0 && !boardTest.fullRun && (!root.powerCard.open || !!root.powerCard.close)
                onClicked: sessionMenu.header(null,"all")
            }
        }
    }
    MouseArea {
        x: left.x + left.width
        y: left.y
        width: 12
        height: left.height
        enabled: !root.leftCollapsed
        cursorShape: Qt.SplitHCursor
        onPositionChanged: if (pressed)
            root.preferredLeft = Math.max(178, Math.min(360, mapToItem(root.contentItem, mouse.x, 0).x - 18))
    }
    Rectangle {
        id: center
        BoardPane {
            id: station
            visible: root.boardVisible
            anchors.fill: parent; anchors.margins: 1
        }
        AiPane {
            id: assistantPane
            visible: root.aiVisible
            x: 1; y: 1; width: parent.width-2
            height: visible ? parent.height-(monitor && sessions.selected >= 0 ? Math.max(120,parent.height*0.29) : 2) : 0
        }
        PowerPane {
            id: supply
            visible: root.powerVisible
            x: 1; y: 1
            width: parent.width - 2
            height: visible ? parent.height - (sessions.selected >= 0 ? Math.max(120, parent.height * 0.29) : 2) : 0
        }
        x: left.x + left.width + 12
        y: left.y
        width: sidePanel.x - x - 12
        height: left.height
        radius: 12
        border.color: theme.border
        color: theme.field
        Item {
            anchors.fill: parent
            visible: !root.boardVisible && (!root.aiVisible || assistantPane.monitor)
            anchors.topMargin: supply.height + assistantPane.height
            clip: true
            Image {
                visible: theme.christmas
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.rightMargin: 44
                anchors.bottomMargin: 38
                width: 92
                height: 92
                fillMode: Image.PreserveAspectFit
                source: "qrc:/art/tree.png"
                opacity: 0.38
                mipmap: true
            }
            Repeater {
                id: terminals
                model: sessions
                TerminalView {
                    anchors.fill: parent
                    anchors.margins: 2
                    session: channel
                    visible: index === sessions.selected
                    enabled: visible && height>0
                    id: terminalView
                    dark: theme.dark
                    timestamps: root.timestamps
                    rightPaste: root.rightPaste
                    shortcuts: terminalKeys
                    onSearchRequested: searchBar.openFor(terminalView)
                    onToggleTimestamps: root.timestamps = !root.timestamps
                    onNotice: statusPopup.show(message)
                    onQuoteRequested: assistantPane.quote()
                    onMenuRequested: function(px, py) { terminalMenu.show(terminalView, mapToItem(root.contentItem, px, py)) }
                }
            }
        }
        TerminalSearchBar { id: searchBar }
    }
    MouseArea {
        x: sidePanel.x - 12
        y: sidePanel.y
        width: 12
        height: sidePanel.height
        enabled: !root.collapsed && root.progress === 0
        cursorShape: Qt.SplitHCursor
        onPositionChanged: if (pressed)
            root.preferredWidth = Math.max(260, Math.min(650, root.width - mapToItem(root.contentItem, mouse.x, 0).x - 18))
    }
    Rectangle {
        id: sidePanel
        property int terminalTab: 0
        property int aiTab: 4
        readonly property int tab: root.boardVisible ? 5 : root.aiVisible ? aiTab : terminalTab
        x: root.width - width - 12
        y: left.y
        width: Math.round(root.expanded + (48 - root.expanded) * root.progress)
        height: left.height
        color: theme.panel
        border.color: theme.border
        radius: 12
        clip: true
        Item {
            x: 16
            y: 18
            id: sideContent
            width: root.expanded - 32
            height: parent.height - 36
            opacity: Math.max(0, 1 - root.progress * 3)
            visible: opacity > 0
            enabled: !root.collapsed
            BoardEvidence { visible: root.boardVisible; anchors.fill: parent }
            Row {
                visible: !root.boardVisible
                spacing: 6
                Repeater {
                    model: root.aiVisible ? ["命令", "SFTP", "传输", "TFTP", "修改"] : ["命令", "SFTP", "传输", "TFTP"]
                    Tool {
                        width: Math.min(72, root.aiVisible ? (root.expanded - 84) / 5 : (root.expanded - 78) / 4)
                        label: modelData
                        selected: sidePanel.tab === index
                        onClicked: {
                            if (root.aiVisible) sidePanel.aiTab = index
                            else sidePanel.terminalTab = index
                            if (index === 0) notes.focusEditor()
                            else if (index===1 && sftpPane.online) sftpPane.focusList()
                            else if (!root.aiVisible) root.focusTerminal()
                        }
                    }
                }
            }
            AiChanges {
                visible: sidePanel.tab === 4
                y: 38
                width: parent.width
                height: parent.height - y
            }
            NotebookPane {
                id: notes
                visible: sidePanel.tab === 0
                y: 38
                width: parent.width
                height: parent.height - y
            }
            TftpPane {
                y: 38
                visible: sidePanel.tab === 3
                width: parent.width
                height: parent.height - y
            }
            SerialTransferPane {
                y: 38
                visible: sidePanel.tab === 2 && root.terminalSession.serial
                width: parent.width
                height: parent.height - y
            }
            SftpPane {
                id: sftpPane
                y: 38
                visible: sidePanel.tab === 1 || (sidePanel.tab === 2 && !root.terminalSession.serial)
                transfers: sidePanel.tab === 2
                width: parent.width
                height: parent.height - y
            }
        }
        Tool {
            x: parent.width - 40
            y: 16
            glyph: 13
            hint: root.collapsed ? "展开" : "收起"
            enabled: !root.autoCollapse
            turn: 180 * root.progress
            onClicked: root.collapsed = !root.collapsed
        }
    }
    property int petCharacter: 4
    property int petSize: 2
    property bool petEnabled: true
    property bool petFollow: true
    property bool petOpening: true
    property bool petDesktop: false
    property bool petTopmost: true
    property bool petRoam: false
    property int petX: -2147483647
    property int petY: -2147483647
    readonly property int petSide: [120,150,180][petSize]
    property var petFrame: ({})
    property bool petReady: false
    function syncPet() {
        if (!petReady) return
        companion.configure(petCharacter,petEnabled,petFollow,petOpening,petDesktop,petRoam)
        if (petDesktop) petWindow.reposition()
        petClock.refresh()
    }
    onPetCharacterChanged: syncPet()
    onPetSizeChanged: syncPet()
    onPetEnabledChanged: syncPet()
    onPetFollowChanged: syncPet()
    onPetOpeningChanged: syncPet()
    onPetDesktopChanged: syncPet()
    onPetRoamChanged: syncPet()
    PetOptions { id: petOptions }
    Timer {
        id: petClock
        interval: 40; repeat: true
        running: root.petReady && ((pet.visible && root.visibility !== Window.Minimized) || petWindow.visible)
        function refresh() {
            root.petFrame = companion.tick(running,pet.interacting || floatingPet.interacting || petOptions.visible)
            if (petWindow.visible) {
                if (root.petRoam) petWindow.reposition()
                companion.shape(petWindow, root.petFrame, root.petSide)
            }
        }
        onRunningChanged: if (root.petReady) refresh()
        onTriggered: refresh()
        Component.onCompleted: { root.petReady = true; root.syncPet() }
    }
    PetSprite {
        id: pet
        frame: root.petFrame
        visible: root.petEnabled && !root.petDesktop && !root.leftCollapsed && root.height >= 600
        x: left.x + (left.width - width)/2
        y: root.height - (root.busy ? 351 : 364) + (180-side)
        width: Math.max(1, Math.min(216, left.width - 12))
        side: Math.min(root.petSide,width)
        height: side+44
    }
    Window {
        id: petWindow
        title: "SerialCtl 宠物"
        onVisibleChanged: if (visible) Qt.callLater(function() {
            if (petWindow.visible) {
                petWindow.reposition()
                if (root.petTopmost) petWindow.raise()
            }
        })
        flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowDoesNotAcceptFocus |
               (root.petTopmost ? Qt.WindowStaysOnTopHint : 0)
        color: "transparent"
        visible: root.visible && root.petEnabled && root.petDesktop && !petOptions.visible
        width: root.petSide+36
        height: root.petSide+44
        function reposition() {
            var px = root.petX === -2147483647 ? root.x + 32 : root.petX
            var py = root.petY === -2147483647 ? root.y + root.height - 364 : root.petY
            var bounds = companion.desktopBounds(px+width/2,py+height/2)
            x = Math.round(Math.max(bounds.x,Math.min(px+(root.petFrame.walkX||0),bounds.x+bounds.width-width)))
            y = Math.round(Math.max(bounds.y,Math.min(py+(root.petFrame.walkY||0),bounds.y+bounds.height-height)))
        }
        function place(px,py) {
            root.petX = Math.round(px-(root.petFrame.walkX||0))
            root.petY = Math.round(py-(root.petFrame.walkY||0))
            reposition()
        }
        PetSprite { id: floatingPet; anchors.fill: parent; frame: root.petFrame; side: root.petSide; floating: true }
    }
    ConnectionDialog {
        id: dialog
        onConnected: root.activateSession(sessions.selected,false)
    }
}
