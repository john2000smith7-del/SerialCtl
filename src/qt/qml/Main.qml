import QtQuick 2.15
import QtQuick.Window 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

ApplicationWindow {
    id: root
    readonly property bool updateReady: !!startupUpdate && startupUpdate.ready
    Connections {
        target: startupUpdate
        function onNotice(message) { statusPopup.show(message) }
    }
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
        x: parent ? theme.snap((parent.width - width) / 2) : 0
        y: parent ? theme.snap((parent.height - height) / 2) : 0
        modal: true
        focus: true
        width: 388
        height: confirmCol.implicitHeight + theme.dialogPadding * 2
        padding: theme.dialogPadding
        background: RoundedBox { color: theme.panel; radius: theme.cardRadius; borderWidth: theme.hairline; borderColor: theme.border }
        Column {
            id: confirmCol
            width: parent.width
            spacing: 20
            Text { text: "命令笔记尚未保存，" + (confirm.pending.length ? "导入" : "退出") + "前是否保存？"; color: theme.ink }
            Row {
                anchors.right: parent.right
                spacing: theme.rowGap
                Tool { label: "取消"; selected: true; onClicked: confirm.close() }
                Tool { label: "不保存"; selected: true; onClicked: confirm.proceed(false) }
                Tool { label: "保存"; primary: true; onClicked: confirm.proceed(true) }
            }
        }
    }
    Popup {
        id: statusPopup
        x: (root.width - width) / 2
        y: root.height - height - 26
        padding: 12
        closePolicy: Popup.NoAutoClose
        background: RoundedBox { color: theme.ink; radius: theme.cardRadius; borderWidth: 0 }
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
    property bool terminalLongLines: false
    property int terminalFontSize: 16
    property int terminalCursorStyle: 0
    property bool sftpFollowTerminal: true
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
    property bool aiCollapsed: false
    property real aiRatio: 0.5
    property bool powerCollapsed: false
    property real powerRatio: 0.5
    property real boardRatio: 0.5
    readonly property bool liveMonitor: aiVisible || powerVisible
    readonly property bool sidebarCollapsed: aiVisible ? aiCollapsed : powerVisible ? powerCollapsed : collapsed
    readonly property bool autoCollapse: !boardVisible && width < left.width + (liveMonitor ? 568 : 774)
    property bool leftCollapsed: false
    property int preferredWidth: 348
    property int preferredLeft: 178
    property real progress: !boardVisible && (sidebarCollapsed || autoCollapse) ? 1 : 0
    readonly property TerminalSession terminalSession: sessions.current
    property bool boardVisible: false
    property bool boardVisited: false
    property string boardAlias: ""
    function showBoard() {
        boardVisited=true
        powerVisible=aiVisible=false
        boardVisible=true
    }
    property bool aiVisible: false
    readonly property var assistantPane: aiPanes.itemAt(aiCards.selected)
    onAiVisibleChanged: aiCards.setVisible(aiVisible)
    Connections {
        target: aiCards
        function onChanged() {
            if (root.aiVisible && !aiCards.count) { root.aiVisible=false; Qt.callLater(root.focusTerminal) }
        }
        function onLiveMonitorRequested() {
            if (root.aiVisible) root.aiCollapsed = false
        }
        function onAuthFailed(chat, message) {
            const row = aiCards.indexOf(chat)
            if (row < 0) return
            root.activateAi(row, false)
            Qt.callLater(function() {
                if (root.aiVisible && assistantPane && aiCards.current === chat)
                    assistantPane.openAuthRetry(message)
            })
        }
        function onConnectionFailed(chat, message) {
            if (message && (!root.aiVisible || aiCards.current !== chat))
                statusPopup.show("AI 连接失败：" + message)
        }
    }
    function openAi(forBoard) {
        if (!aiCards.create(forBoard)) { statusPopup.show("最多同时打开 12 个 AI 卡片"); return }
        activateAi(aiCards.selected,false)
        const owner=aiCards.current
        Qt.callLater(function() {
            if (root.aiVisible && assistantPane && aiCards.current===owner && owner && !owner.active) assistantPane.openConnection()
        })
    }
    function quoteAi(address,text) {
        if (!aiCards.count && !aiCards.create(false)) return
        activateAi(aiCards.selected,false)
        if (assistantPane) assistantPane.insertQuote(address,text)
    }
    function quoteTerminal() {
        const view=activeTerminalView()
        const text=view ? view.selectionText() : ""
        if (text) quoteAi(view.session.address,text)
        else statusPopup.show("请先选中终端中的文字")
    }
    function activeTerminalView() {
        if (!root.liveMonitor) return terminals.itemAt(sessions.selected)
        const pane=root.powerVisible ? supply : assistantPane
        if (!pane || !pane.monitorTarget) return null
        for (let i=0;i<terminals.count;i++) {
            const view=terminals.itemAt(i)
            if (view && view.session===pane.monitorTarget) return view
        }
        return null
    }
    function activateAi(row,keyboard) {
        aiCards.select(row)
        boardVisible=powerVisible=false
        aiVisible=true
        if (keyboard) sessionList.forceActiveFocus()
        else if (assistantPane) assistantPane.focusPrompt()
        if (sessionList.footerItem) sessionList.reveal(sessionList.footerItem.railAt(row))
    }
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
    readonly property bool narrow: width < (updateReady ? 1000 : 840)
    readonly property int expanded: boardVisible || liveMonitor ? Math.max(260,Math.min(width-left.width-308,
        Math.round((width-left.width-48)*(boardVisible ? boardRatio : aiVisible ? aiRatio : powerRatio)))) :
        Math.max(260, Math.min(preferredWidth, width-left.width-448))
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
        const view=activeTerminalView()
        const items=[]
        if (sessionList.visible && sessionList.cardCount) items.push(sessionList)
        if (boardVisible) items.push(station)
        else if (aiVisible && assistantPane) items.push(assistantPane)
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
        const view = activeTerminalView()
        if (view && view.visible && view.enabled && view.height>0) view.forceActiveFocus()
    }
    function activateSession(index,keyboard) {
        if (boardVisited && index===sessionList.cardCount-1) {
            showBoard()
            if (keyboard && sessionList.footerItem) {
                sessionList.forceActiveFocus(); sessionList.reveal(sessionList.footerItem.boardItem)
            }
            return
        }
        if (index >= sessionList.aiOffset) {
            activateAi(index-sessionList.aiOffset,keyboard)
            return
        }
        if (powerCard.open && index===sessionList.count) {
            boardVisible=aiVisible=false
            powerVisible=true
            if (keyboard) {
                sessionList.forceActiveFocus()
                if (sessionList.footerItem) sessionList.reveal(sessionList.footerItem.powerItem)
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
    RoundedBox {
        id: toolbar
        x: 12
        y: 14
        height: 44
        width: nav.width + 8
        radius: 22
        color: theme.panel
        borderWidth: theme.hairline
        borderColor: theme.border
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
                    width: compact ? 48 : implicitWidth
                    height: 36
                    selected: index === 6 ? root.boardVisible : index === 5 ? root.aiVisible : index === 4 && (root.powerVisible || !!powerController.state.connected)
                    onClicked: {
                        if (index===6) {
                            if (root.boardVisible) root.boardVisible=false
                            else root.showBoard()
                            return
                        }
                        if (index === 5) {
                            root.openAi(false)
                        } else if (index === 4) {
                            root.boardVisible=false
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
        width: Math.min(246, Math.max(0, root.width - x - (root.updateReady ? 276 : 156)))
        height: 38
        visible: theme.christmas && width >= 84
        source: "image://art/garland"
        sourceSize: Qt.size(Math.max(1, Math.round(width)), Math.max(1, Math.round(height)))
        fillMode: Image.PreserveAspectFit
        smooth: true
    }
    Image {
        x: root.width - 132
        y: 26
        width: 39
        height: 20
        visible: theme.christmas && !root.updateReady && x > toolbar.x + toolbar.width + 30
        source: "image://art/holly"
        sourceSize: Qt.size(39, 20)
        smooth: true
    }
    Tool {
        x: root.width - width - 92; y: 18; height: 36
        width: root.narrow ? 36 : implicitWidth
        visible: root.updateReady && x > toolbar.x + toolbar.width + 8
        primary: true; label: "更新并重启"; compact: root.narrow; glyph: 24
        onClicked: startupUpdate.install()
    }
    Tool {
        x: root.width - 84
        y: 18
        width: 36
        height: 36
        glyph: 8
        iconSize: 20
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
            x: theme.snap((parent.width - width) / 2)
            y: theme.snap((parent.height - height) / 2)
            visible: theme.christmas
            source: "image://art/tree-mini"
            sourceSize: Qt.size(20, 20)
            width: 20
            height: 20
            smooth: true
        }
    }
    RoundedBox {
        id: left
        x: 12
        y: 70
        width: root.leftCollapsed ? 48 : Math.min(root.preferredLeft, root.width - 508)
        height: root.height - 82
        color: theme.panel
        borderWidth: theme.hairline
        borderColor: theme.border
        radius: theme.cardRadius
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
                glyph: live ? 28 : 29
                readonly property bool live: root.aiVisible ? !!aiCards.current && aiCards.current.active :
                                             root.powerVisible ? root.powerCard.live : root.busy
                ink: live ? theme.danger : theme.muted
                hint: live ? "断开" : "关闭"
                enabled: root.aiVisible ? !!aiCards.current && !aiCards.current.busy && (!live || aiCards.current.connected) &&
                    (aiCards.current!==aiCards.boardChat || (!boardTest.fullRun && !boardTest.pending && !boardTest.state.running)) :
                    root.powerVisible ? !boardTest.fullRun && !!root.powerCard.close : sessions.selected >= 0
                onClicked: sessionMenu.header(root.aiVisible ? aiCards.current : terminalSession,
                                              live ? "disconnect" : "close",root.powerVisible,root.aiVisible)
            }
            Tool {
                x: 130
                y: 16
                glyph: 32
                ink: theme.dark ? "#30d158" : "#1c893d"
                hint: "重新连接"
                enabled: root.aiVisible ? (!!aiCards.current && aiCards.current.canReconnect) :
                         (!root.powerVisible && sessions.selected >= 0 && !root.busy)
                onClicked: sessionMenu.header(root.aiVisible ? aiCards.current : terminalSession, "reconnect", false, root.aiVisible)
            }
            ListView {
                id: sessionList
                readonly property int aiOffset: count + (root.powerCard.open ? 1 : 0)
                readonly property int cardCount: aiOffset + aiCards.count + (root.boardVisited ? 1 : 0)
                function reveal(item) {
                    if (!item) return
                    const y=item.mapToItem(contentItem,0,0).y
                    if (y<contentY) contentY=y
                    else if (y+item.height>contentY+height) contentY=y+item.height-height
                }
                keyNavigationEnabled: false
                Keys.onPressed: {
                    if (cardCount && (event.key===Qt.Key_Menu || (event.key===Qt.Key_F10 && event.modifiers===Qt.ShiftModifier))) {
                        event.accepted=true
                        if (root.boardVisible) return
                        const target=root.aiVisible ? footerItem.railAt(aiCards.selected) : root.powerVisible ? footerItem.powerItem : currentItem
                        if (!event.isAutoRepeat && target)
                            sessionMenu.present(root.aiVisible ? aiCards.current : root.powerVisible ? null : sessions.current,
                                                target.mapToItem(root.contentItem,32,36),root.aiVisible)
                        return
                    }
                    if (!cardCount || (event.modifiers & ~Qt.KeypadModifier)) return
                    const pageRows=Math.max(1,Math.floor((height+spacing)/(48+spacing))-1)
                    let row=root.boardVisible ? cardCount-1 : root.aiVisible ? aiOffset+aiCards.selected : root.powerVisible ? count : sessions.selected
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
                y: 62
                width: parent.width - 32
                height: Math.max(48, parent.height - y - (pet.visible ? 360 : 148))
                clip: true
                spacing: 6
                model: sessions
                currentIndex: sessions.selected
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: AppScrollBar { id: sessionScroll }
                readonly property real cardWidth: Math.max(0, width - (sessionScroll.shown ? 12 : 0))
                footer: Column {
                    property alias powerItem: powerRail
                    property alias boardItem: boardRail
                    function railAt(row) { return aiRail.itemAt(row) }
                    width: sessionList.cardWidth; spacing: 6
                    topPadding: sessionList.count && (root.powerCard.open || aiCards.count || root.boardVisited) ? 6 : 0
                    RoundedBox {
                        id: powerRail
                        objectName: "powerConnectionCard"
                        visible: root.powerCard.open
                        width: parent.width; height: 48; radius: theme.cardRadius
                        color: root.powerVisible ? theme.accent : theme.raised
                        borderWidth: sessionList.activeFocus && root.powerVisible ? 2 : 0
                        borderColor: theme.danger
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
                                    width: 7; height: 7; radius: 3.5
                                    color: root.powerCard.connected
                                           ? (root.powerVisible ? theme.statusOnlineOnAccent : theme.statusOnline)
                                           : root.powerCard.live
                                             ? (root.powerVisible ? theme.statusPendingOnAccent : theme.statusPending)
                                             : (root.powerVisible ? theme.statusOfflineOnAccent : theme.statusOffline)
                                }
                                Text {
                                    width: parent.width-12; elide: Text.ElideRight; textFormat: Text.PlainText
                                    text: root.powerCard.label || ""; font.pixelSize: 12
                                    color: root.powerVisible ? "white" : root.powerCard.warning ? theme.danger : theme.muted
                                }
                            }
                        }
                        MouseArea {
                            id: powerCardHover
                            anchors.fill: parent; hoverEnabled: true
                            acceptedButtons: Qt.LeftButton | Qt.RightButton
                            AppToolTip {
                                visible: powerCardHover.containsMouse && !sessionMenu.visible
                                text: (root.powerCard.alias || root.powerCard.address || "") + "\n" + (root.powerCard.label || "")
                            }
                            onClicked: {
                                if (mouse.button===Qt.RightButton) sessionMenu.present(null,mapToItem(root.contentItem,mouse.x,mouse.y))
                                else root.activateSession(sessionList.count,false)
                            }
                        }
                    }
                    Repeater {
                        id: aiRail
                        model: aiCards
                        RoundedBox {
                            objectName: "aiConnectionCard"
                            width: sessionList.cardWidth; height: 48; radius: theme.cardRadius
                            readonly property bool chosen: root.aiVisible && index===aiCards.selected
                            color: chosen ? theme.accent : theme.raised
                            borderWidth: chosen && sessionList.activeFocus ? 2 : 0
                            borderColor: theme.danger
                            Icon { x: 10; y: 12; width: 24; height: width; glyph: 9; toolbar: true; white: chosen || theme.dark }
                            Column {
                                x: 40; y: 4; width: parent.width-44
                                Text { width: parent.width; text: cardTitle; textFormat: Text.PlainText; elide: Text.ElideRight;
                                       font.family: uiFontFamily; font.pixelSize: 13; color: chosen ? "white" : theme.ink }
                                Row {
                                    width: parent.width; spacing: 5
                                    Rectangle {
                                        anchors.verticalCenter: parent.verticalCenter; width: 7; height: 7; radius: 3.5
                                        color: cardChat.active
                                               ? (chosen ? theme.statusOnlineOnAccent : theme.statusOnline)
                                               : (chosen ? theme.statusOfflineOnAccent : theme.statusOffline)
                                    }
                                    Text { width: parent.width-12; text: cardCaption; textFormat: Text.PlainText; elide: Text.ElideRight;
                                           font.family: uiFontFamily; font.pixelSize: 12; color: chosen ? "white" : (cardAlert===2 || (!cardChat.active && !!cardChat.connectionError)) ? theme.danger : cardAlert===1 ? theme.accent : theme.muted }
                                }
                            }
                            MouseArea {
                                id: aiCardHover
                                anchors.fill: parent; hoverEnabled: true; acceptedButtons: Qt.LeftButton | Qt.RightButton
                                AppToolTip {
                                    visible: aiCardHover.containsMouse && !sessionMenu.visible
                                    text: cardTitle + "\n" + cardChat.status
                                }
                                onClicked: {
                                    if (mouse.button===Qt.RightButton) sessionMenu.present(cardChat,mapToItem(root.contentItem,mouse.x,mouse.y),true)
                                    else root.activateAi(index,false)
                                }
                            }
                        }
                    }
                    RoundedBox {
                        id: boardRail; visible: root.boardVisited; width: sessionList.cardWidth; height: 48; radius: theme.cardRadius
                        color: root.boardVisible ? theme.accent : theme.raised
                        borderWidth: root.boardVisible && sessionList.activeFocus ? 2 : 0; borderColor: theme.danger
                        Icon { x: 10; y: 12; width: 24; height: width; glyph: 9; toolbar: true; white: root.boardVisible || theme.dark }
                        Column {
                            x: 40; y: 4; width: parent.width - 44
                            Text { width: parent.width; text: root.boardAlias || "板卡测试"; elide: Text.ElideRight; font.family: uiFontFamily; font.pixelSize: 13; color: root.boardVisible ? "white" : theme.ink }
                            Row {
                                width: parent.width; spacing: 5
                                Rectangle {
                                    anchors.verticalCenter: parent.verticalCenter; width: 7; height: 7; radius: 3.5
                                    color: boardTest.state.running
                                           ? (root.boardVisible ? theme.statusOnlineOnAccent : theme.statusOnline)
                                           : (root.boardVisible ? theme.statusOfflineOnAccent : theme.statusOffline)
                                }
                                Text { width: parent.width - 12; elide: Text.ElideRight; text: boardTest.state.running ? "工位运行中" : "测试工位";
                                       font.family: uiFontFamily; font.pixelSize: 12; color: root.boardVisible ? "white" : theme.muted }
                            }
                        }
                        MouseArea {
                            anchors.fill: parent
                            acceptedButtons: Qt.LeftButton | Qt.RightButton
                            onClicked: {
                                if (mouse.button === Qt.RightButton)
                                    sessionMenu.present(null, mapToItem(root.contentItem, mouse.x, mouse.y), false, true)
                                else root.showBoard()
                            }
                        }
                    }
                }
                delegate: RoundedBox {
                    width: sessionList.cardWidth
                    height: 48
                    radius: theme.cardRadius
                    readonly property bool chosen: !root.boardVisible && !root.powerVisible && !root.aiVisible && index === sessions.selected
                    borderWidth: sessionList.activeFocus && chosen ? 2 : 0
                    borderColor: theme.danger
                    color: chosen ? theme.accent : theme.raised
                    Icon {
                        x: 10
                        y: 12
                        glyph: channel.ssh ? 0 : channel.cmd ? 4 : channel.serial ? (channel.localSerial ? 1 : 3) : 2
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
                        Row {
                            width: parent.width
                            spacing: 5
                            Rectangle {
                                anchors.verticalCenter: parent.verticalCenter
                                width: 7; height: 7; radius: 3.5
                                color: (channel.connecting || channel.loginPending)
                                       ? (chosen ? theme.statusPendingOnAccent : theme.statusPending)
                                       : channel.connected
                                         ? (chosen ? theme.statusOnlineOnAccent : theme.statusOnline)
                                         : (chosen ? theme.statusOfflineOnAccent : theme.statusOffline)
                            }
                            Text {
                                width: parent.width - 12
                                elide: Text.ElideRight
                                id: sessionState
                                text: (unreadStatus ? "新状态 · " : "") +
                                      (channel.loginPending ? "登录中" : channel.connected ? "已连接" : channel.connecting ? "连接中" : "已断开") +
                                      (channel.logLabel ? " · " + channel.logLabel : "")
                                color: chosen ? "white" : unreadStatus ? (channel.connected ? theme.accent : theme.danger) : theme.muted
                                font.pixelSize: 12
                            }
                        }
                    }
                    MouseArea {
                        id: sessionCardHover
                        anchors.fill: parent
                        hoverEnabled: true
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        AppToolTip {
                            visible: sessionCardHover.containsMouse && !sessionMenu.visible && (!!cardAlias || sessionAddress.truncated || sessionState.truncated || unreadStatus)
                            text: channel.address + "\n" + channel.status
                        }
                        onClicked: {
                            if (mouse.button===Qt.RightButton)
                                sessionMenu.present(channel,mapToItem(root.contentItem,mouse.x,mouse.y))
                            else root.activateSession(index,false)
                        }
                    }
                }
            }
            Image {
                source: "image://art/holly"
                sourceSize: Qt.size(48, 26)
                visible: theme.christmas && pet.visible
                x: 28
                y: parent.height - 192
                width: 48
                height: 26
                smooth: true
            }
            Rectangle {
                x: 16
                width: parent.width - 32
                y: parent.height - 138
                height: 1
                color: theme.border
            }
            Text {
                id: leftStatusText
                readonly property var currentAi: root.aiVisible && root.assistantPane ? root.assistantPane.assistantChat : null
                readonly property bool aiError: !!currentAi && !currentAi.connected && !currentAi.active && !!currentAi.connectionError
                x: 16
                y: parent.height - 132
                width: parent.width - 32
                height: 74
                text: root.powerCard.warning ? "电源输出未确认，请检查硬件。\n" + terminalSession.status :
                      root.powerVisible ? powerController.notice :
                      currentAi ? (currentAi.connectionError || currentAi.status) : terminalSession.status
                textFormat: Text.PlainText
                wrapMode: Text.WrapAnywhere
                elide: Text.ElideRight
                color: (root.powerCard.warning || aiError) ? theme.danger : theme.muted
                font.pixelSize: 13
                MouseArea { id: leftStatusHover; anchors.fill: parent; hoverEnabled: true; acceptedButtons: Qt.NoButton }
                AppToolTip { visible: leftStatusHover.containsMouse && leftStatusText.truncated && !!leftStatusText.text; text: leftStatusText.text }
            }
            Tool {
                x: 16
                width: parent.width - 32
                y: parent.height - 48
                selected: true
                readonly property bool live: sessions.busy || root.powerCard.live || aiCards.live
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
    RoundedBox {
        id: center
        BoardPane {
            id: station
            visible: root.boardVisible
            anchors.fill: parent; anchors.margins: 1
        }
        Repeater {
            id: aiPanes
            model: aiCards
            AiPane {
                assistantChat: cardChat
                visible: root.aiVisible && index===aiCards.selected
                x: 1; y: 1; width: center.width-2
                height: visible ? center.height-2 : 0
            }
        }
        PowerPane {
            id: supply
            visible: root.powerVisible
            x: 1; y: 1
            width: parent.width - 2
            height: visible ? parent.height-2 : 0
        }
        x: left.x + left.width + 12
        y: left.y
        width: sidePanel.x - x - 12
        height: left.height
        radius: theme.cardRadius
        borderWidth: theme.hairline
        borderColor: theme.border
        color: root.liveMonitor ? theme.dark ? theme.raised : theme.window : theme.terminal
        Item {
            id: terminalSurface
            parent: root.liveMonitor ? aiMonitor.viewport : center
            anchors.fill: parent
            visible: !root.boardVisible && (!root.liveMonitor || aiMonitor.tab===0 && !!aiMonitor.pane)
            clip: true
            Image {
                visible: theme.christmas && !root.liveMonitor
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.rightMargin: 44
                anchors.bottomMargin: 38
                width: 92
                height: 92
                fillMode: Image.PreserveAspectFit
                source: "image://art/tree"
                sourceSize: Qt.size(92, 92)
                opacity: 0.38
                smooth: true
            }
            Repeater {
                id: terminals
                model: sessions
                TerminalView {
                    anchors.fill: parent
                    anchors.margins: 2
                    session: channel
                    visible: root.liveMonitor ? session===aiMonitor.selected : index === sessions.selected
                    enabled: visible && height>0
                    id: terminalView
                    dark: theme.dark
                    background: theme.terminal
                    scrollThumb: theme.scrollThumb
                    scrollThumbHover: theme.scrollThumbHover
                    scrollThumbPressed: theme.scrollThumbPressed
                    longLines: root.liveMonitor ? (!!aiMonitor.pane && aiMonitor.pane.longLines) : root.terminalLongLines
                    fontSize: root.terminalFontSize
                    cursorStyle: root.terminalCursorStyle
                    timestamps: root.timestamps
                    rightPaste: root.rightPaste
                    shortcuts: terminalKeys
                    onFontSizeRequested: function(sz) { root.terminalFontSize = sz }
                    onSearchRequested: searchBar.openFor(terminalView)
                    onToggleTimestamps: root.timestamps = !root.timestamps
                    onNotice: statusPopup.show(message)
                    onQuoteRequested: root.quoteTerminal()
                    onMenuRequested: function(px, py) { terminalMenu.show(terminalView, mapToItem(root.contentItem, px, py)) }
                }
            }
            Tool {
                id: jumpBottomBtn
                readonly property var activeView: {
                    if (!terminalSurface.visible) return null
                    const target = root.liveMonitor ? aiMonitor.selected : sessions.current
                    if (!root.liveMonitor && sessions.selected >= 0 && sessions.selected < terminals.count) {
                        const direct = terminals.itemAt(sessions.selected)
                        if (direct && direct.visible) return direct
                    }
                    for (let i = 0; i < terminals.count; ++i) {
                        const tv = terminals.itemAt(i)
                        if (tv && tv.session === target && tv.visible) return tv
                    }
                    return null
                }
                visible: !!activeView && activeView.scrolledUp
                anchors.right: parent.right
                anchors.rightMargin: 18
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 18
                width: 34
                height: 34
                radius: 17
                glyph: 30
                turn: 180
                iconSize: 15
                hint: "跳转到最新位置"
                primary: true
                z: 6
                onClicked: if (activeView) activeView.scrollToBottom()
            }
            TerminalSearchBar { id: searchBar }
        }
    }
    MouseArea {
        x: sidePanel.x - 12
        y: sidePanel.y
        width: 12
        height: sidePanel.height
        enabled: (root.boardVisible || !root.sidebarCollapsed) && root.progress === 0
        cursorShape: Qt.SplitHCursor
        onPositionChanged: if (pressed) {
            const wanted=root.width-mapToItem(root.contentItem,mouse.x,0).x-18
            if (root.boardVisible) root.boardRatio=Math.max(0.2,Math.min(0.8,wanted/(root.width-left.width-48)))
            else if (root.aiVisible) root.aiRatio=Math.max(0.2,Math.min(0.8,wanted/(root.width-left.width-48)))
            else if (root.powerVisible) root.powerRatio=Math.max(0.2,Math.min(0.8,wanted/(root.width-left.width-48)))
            else root.preferredWidth=Math.max(260,Math.min(650,wanted))
        }
    }
    RoundedBox {
        id: sidePanel
        readonly property int terminalTab: root.terminalSession ? root.terminalSession.sidebarTab : 0
        readonly property int tab: root.boardVisible ? 5 : root.liveMonitor ? -1 : terminalTab
        readonly property var transferJobs: {
            const jobs = []
            if (tab === 1) {
                const rows = root.terminalSession.sftp.tasks || []
                if (rows.length) {
                    let completed = 0, failed = 0, running = null, queued = false
                    let sumDone = 0, sumTotal = 0
                    for (let i = 0; i < rows.length; ++i) {
                        const r = rows[i]
                        if (r.state === 2) completed += 1
                        else if (r.state === 3) failed += 1
                        else if (r.state === 1 && !running) running = r
                        else if (r.state === 0) queued = true
                        const t = Math.max(0, Number(r.total) || 0)
                        const b = r.state === 2 ? t : Math.max(0, Number(r.bytes) || 0)
                        sumTotal += t
                        sumDone += t > 0 ? Math.min(t, b) : 0
                    }
                    const active = !!running || queued
                    let fraction = 0
                    if (completed === rows.length) fraction = 1
                    else if (sumTotal > 0) fraction = Math.max(0, Math.min(1, sumDone / sumTotal))
                    else {
                        const part = running && running.percent >= 0 ? Math.min(100, running.percent) / 100 : 0
                        fraction = Math.max(0, Math.min(1, (completed + part) / rows.length))
                    }
                    const detail = running
                        ? ((running.upload ? "上传 · " : "下载 · ") + running.name)
                        : (queued ? "等待传输" : failed > 0 ? "部分失败" : completed === rows.length ? "已完成" : "已取消")
                    jobs.push({
                        title: detail,
                        done: sumTotal > 0 ? sumDone : completed,
                        total: sumTotal > 0 ? sumTotal : rows.length,
                        fraction: fraction,
                        doneFiles: completed,
                        totalFiles: rows.length,
                        active: active,
                        failed: failed > 0
                    })
                }
            } else if (tab === 2) {
                const rows = tftp.progress.transfers || []
                for (const row of rows) jobs.push({title: "TFTP · " + (row.name || "下载"), done: row.sent, total: row.total, active: true})
                const serial = root.terminalSession.transfer
                if (serial.busy || serial.success) jobs.push({title: "串口传输",
                    done: serial.success ? Math.max(1, serial.bytes) : serial.bytes,
                    total: serial.success ? Math.max(1, serial.bytes) : serial.total,
                    active: !!serial.busy,
                    doneFiles: serial.success ? 1 : 0,
                    totalFiles: 1})
                if (!jobs.length && tftp.progress.unknown) jobs.push({title: "TFTP · 传输状态未知", active: true})
            }
            return jobs
        }
        x: root.width - width - 12
        y: left.y
        width: Math.round(root.expanded + (48 - root.expanded) * root.progress)
        height: left.height
        color: root.aiVisible ? theme.dark ? theme.raised : theme.window : theme.panel
        borderWidth: theme.hairline
        borderColor: theme.border
        radius: theme.cardRadius
        clip: true
        Item {
            x: 16
            y: 16
            id: sideContent
            width: root.expanded - 32
            height: parent.height - y - 16
            opacity: Math.max(0, 1 - root.progress * 3)
            visible: opacity > 0
            enabled: root.boardVisible || !root.sidebarCollapsed
            BoardEvidence { visible: root.boardVisible; anchors.fill: parent }
            Row {
                visible: !root.boardVisible && !root.liveMonitor
                spacing: 6
                Repeater {
                    model: ["命令", "SFTP", "传输"]
                    Tool {
                        width: Math.min(implicitWidth, Math.floor((root.expanded - 78) / 3))
                        label: modelData
                        selected: sidePanel.tab === index
                        enabled: index!==1 || sftpPane.online
                        opacity: enabled ? 1 : 0.5
                        onClicked: {
                            root.terminalSession.sidebarTab = index
                            if (index === 0) notes.focusEditor()
                            else if (index===1 && sftpPane.online) sftpPane.focusList()
                            else if (!root.aiVisible) root.focusTerminal()
                        }
                    }
                }
            }
            AiMonitor { id: aiMonitor; anchors.fill: parent; visible: root.liveMonitor;
                power: root.powerVisible; pane: power ? supply : root.assistantPane }
            NotebookPane {
                id: notes
                visible: sidePanel.tab === 0
                y: 42
                width: parent.width
                height: parent.height - y
            }
            Flickable {
                id: transferScroll
                y: 42
                visible: sidePanel.tab === 2
                width: parent.width
                height: Math.max(0, progressBar.y - y - theme.outerGap)
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                readonly property int cardOverhead: theme.cardPadding * 2 + 20 + theme.rowGap
                readonly property int serialCardHeight: Math.max(188, serialPane.implicitHeight + cardOverhead)
                readonly property int tftpMinHeight: Math.max(210, tftpPane.minimumHeight + cardOverhead)
                readonly property int tftpCardHeight: Math.max(tftpMinHeight, height - serialCardHeight - theme.outerGap)
                contentWidth: width
                contentHeight: tftpCardHeight + theme.outerGap + serialCardHeight
                ScrollBar.vertical: AppScrollBar { id: transferBar }
                readonly property real cardWidth: Math.max(0, width - (transferBar.shown ? 12 : 0))
                RoundedBox {
                    id: tftpFrame
                    width: transferScroll.cardWidth
                    height: transferScroll.tftpCardHeight
                    color: theme.window; radius: theme.cardRadius
                    borderWidth: theme.hairline; borderColor: theme.border
                    Text {
                        x: theme.cardPadding; y: theme.cardPadding; height: 20; verticalAlignment: Text.AlignVCenter
                        text: "TFTP"; color: theme.ink; font.family: uiFontFamily; font.pixelSize: 14; font.weight: theme.titleWeight
                    }
                    TftpPane {
                        id: tftpPane
                        anchors.fill: parent
                        anchors.leftMargin: theme.cardPadding; anchors.rightMargin: theme.cardPadding
                        anchors.bottomMargin: theme.cardPadding; anchors.topMargin: theme.cardPadding + 20 + theme.rowGap
                    }
                }
                RoundedBox {
                    y: tftpFrame.height + theme.outerGap
                    width: transferScroll.cardWidth
                    height: transferScroll.serialCardHeight
                    color: theme.window; radius: theme.cardRadius
                    borderWidth: theme.hairline; borderColor: theme.border
                    Text {
                        x: theme.cardPadding; y: theme.cardPadding; height: 20; verticalAlignment: Text.AlignVCenter
                        text: "串口传输"; color: theme.ink; font.family: uiFontFamily; font.pixelSize: 14; font.weight: theme.titleWeight
                    }
                    SerialTransferPane {
                        id: serialPane
                        anchors.fill: parent
                        anchors.leftMargin: theme.cardPadding; anchors.rightMargin: theme.cardPadding
                        anchors.bottomMargin: theme.cardPadding; anchors.topMargin: theme.cardPadding + 20 + theme.rowGap
                    }
                }
            }
            SftpPane {
                id: sftpPane
                y: 42
                visible: sidePanel.tab === 1 && online
                width: parent.width
                height: Math.max(0, progressBar.y - y - theme.outerGap)
            }
            TransferProgress {
                id: progressBar
                anchors.bottom: parent.bottom; width: parent.width
                visible: sidePanel.tab === 2 || (sidePanel.tab === 1 && sftpPane.online)
                jobs: sidePanel.transferJobs
                Connections { target: root; function onTerminalSessionChanged() { progressBar.cursor = 0 } }
                Connections { target: sidePanel; function onTabChanged() { progressBar.cursor = 0 } }
            }
        }
        Tool {
            x: root.aiVisible && root.progress === 0 ? parent.width - 52 : parent.width - 40
            y: root.aiVisible && root.progress === 0 ? 22 : 16
            visible: !root.boardVisible
            glyph: 13
            hint: root.sidebarCollapsed ? "展开" : "收起"
            enabled: !root.autoCollapse
            turn: 180 * root.progress
            onClicked: if (root.aiVisible) root.aiCollapsed=!root.aiCollapsed;
                       else if (root.powerVisible) root.powerCollapsed=!root.powerCollapsed;
                       else root.collapsed=!root.collapsed
        }
    }
    property int petCharacter: 4
    property string petCustomId: ""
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
        petCustomId = companion.currentCustomId
        if (petDesktop) petWindow.reposition()
        petClock.refresh()
    }
    Connections {
        target: companion
        function onNotice(message) { statusPopup.show(message) }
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
        transientParent: null
        function keepFloating() {
            if (!visible) return
            reposition()
            companion.ensureFloating(petWindow, root.petTopmost)
            if (root.petTopmost) raise()
        }
        onVisibleChanged: if (visible) Qt.callLater(keepFloating)
        Connections {
            target: root
            function onVisibilityChanged() {
                if (petWindow.visible) Qt.callLater(petWindow.keepFloating)
            }
            function onPetTopmostChanged() {
                if (petWindow.visible) Qt.callLater(petWindow.keepFloating)
            }
        }
        flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowDoesNotAcceptFocus |
               (root.petTopmost ? Qt.WindowStaysOnTopHint : 0)
        color: "transparent"
        visible: root.visible && root.petEnabled && root.petDesktop && !petOptions.visible
        width: root.petSide+36
        height: root.petSide+44
        function reposition() {
            var validRoot = root.visibility !== Window.Minimized && root.x > -10000 && root.y > -10000
            var px = root.petX !== -2147483647 ? root.petX : (validRoot ? root.x + 32 : 32)
            var py = root.petY !== -2147483647 ? root.petY : (validRoot ? root.y + root.height - 364 : 360)
            if (root.petX === -2147483647 && validRoot) {
                root.petX = Math.round(px)
                root.petY = Math.round(py)
            }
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
