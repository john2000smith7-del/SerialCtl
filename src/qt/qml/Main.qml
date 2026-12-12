import QtQuick 2.15
import QtQuick.Window 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

ApplicationWindow {
    id: root
    property bool discardOnClose: false
    onClosing: {
        if (notebook.dirty && !discardOnClose) {
            close.accepted = false
            confirm.openFor("")
        } else sessions.disconnectAll()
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
        id: notice
        x: (root.width - width) / 2
        y: root.height - height - 26
        padding: 12
        closePolicy: Popup.NoAutoClose
        background: Rectangle { color: theme.ink; radius: 10 }
        contentItem: Text { text: notebook.status; color: theme.field; textFormat: Text.PlainText }
        Timer { id: hideNotice; interval: 2800; onTriggered: notice.close() }
        function show() { open(); hideNotice.restart() }
        Component.onCompleted: if (notebook.status.length) Qt.callLater(show)
        Connections {
            target: notebook
            function onStatusChanged() { notice.show() }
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
    Palette { id: theme }
    property bool collapsed: false
    readonly property bool autoCollapse: width < left.width + 774
    property bool leftCollapsed: false
    property int preferredWidth: 348
    property int preferredLeft: 178
    property real progress: (collapsed || autoCollapse) ? 1 : 0
    readonly property TerminalSession terminalSession: sessions.current
    property bool busy: terminalSession.connected || terminalSession.connecting
    readonly property bool narrow: width < 840
    readonly property int expanded: Math.max(260, Math.min(preferredWidth, width - left.width - 448))
    onProgressChanged: if (progress > 0 && notes.editing) root.focusTerminal()
    Behavior on progress {
        NumberAnimation { duration: 200; easing.type: Easing.InOutCubic }
    }
    function focusTerminal() {
        const view = terminals.itemAt(sessions.selected)
        if (view) view.forceActiveFocus()
    }
    function openTelnet() {
        dialog.open()
        host.forceActiveFocus()
        host.selectAll()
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
                    enabled: index === 2 || index === 3
                    onClicked: {
                        if (index === 2) root.openTelnet()
                        else {
                            sessions.openCmd()
                            root.focusTerminal()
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
        enabled: false
    }
    Tool {
        x: root.width - 44
        y: 18
        width: 36
        height: 36
        toolbar: true
        glyph: theme.christmas ? -1 : theme.dark ? 7 : 6
        hint: "切换主题"
        onClicked: theme.mode = (theme.mode + 1) % 3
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
                ink: root.busy ? theme.danger : theme.muted
                hint: root.busy ? "断开" : "关闭"
                enabled: sessions.selected >= 0
                onClicked: { sessions.closeCurrent(); root.focusTerminal() }
            }
            Tool {
                x: 130
                y: 16
                glyph: 14
                hint: "重新连接"
                enabled: sessions.selected >= 0 && !root.busy
                onClicked: { terminalSession.reconnect(); root.focusTerminal() }
            }
            ListView {
                id: sessionList
                x: 16
                y: 62
                width: parent.width - 32
                height: Math.max(48, parent.height - y - (pet.visible ? 360 : 148))
                clip: true
                spacing: 6
                model: sessions
                currentIndex: sessions.selected
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}
                delegate: Rectangle {
                    width: sessionList.width
                    height: 48
                    radius: 12
                    readonly property bool chosen: index === sessions.selected
                    color: chosen ? theme.accent : theme.raised
                    Icon {
                        x: 10
                        y: 12
                        glyph: channel.cmd ? 4 : 2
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
                            text: channel.address
                            textFormat: Text.PlainText
                            color: chosen ? "white" : theme.ink
                            elide: Text.ElideRight
                            font.pixelSize: 13
                        }
                        Text {
                            text: channel.connected ? "● 已连接" : channel.connecting ? "连接中" : "已断开"
                            color: chosen ? "white" : theme.muted
                            font.pixelSize: 12
                        }
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: { sessions.select(index); root.focusTerminal() }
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
                text: terminalSession.status
                textFormat: Text.PlainText
                wrapMode: Text.WrapAnywhere
                elide: Text.ElideRight
                color: theme.muted
                font.pixelSize: 13
            }
            Tool {
                x: 16
                width: parent.width - 32
                y: parent.height - 48
                selected: true
                label: sessions.busy ? "全部断开" : "全部关闭"
                ink: sessions.busy ? theme.danger : theme.muted
                enabled: sessions.selected >= 0
                onClicked: sessions.closeAll()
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
        x: left.x + left.width + 12
        y: left.y
        width: right.x - x - 12
        height: left.height
        radius: 12
        border.color: theme.border
        color: theme.field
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
                enabled: visible
                dark: theme.dark
            }
        }
    }
    MouseArea {
        x: right.x - 12
        y: right.y
        width: 12
        height: right.height
        enabled: !root.collapsed && root.progress === 0
        cursorShape: Qt.SplitHCursor
        onPositionChanged: if (pressed)
            root.preferredWidth = Math.max(260, Math.min(650, root.width - mapToItem(root.contentItem, mouse.x, 0).x - 18))
    }
    Rectangle {
        id: right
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
            width: root.expanded - 32
            height: parent.height - 36
            opacity: Math.max(0, 1 - root.progress * 3)
            visible: opacity > 0
            enabled: !root.collapsed
            Row {
                spacing: 6
                Repeater {
                    model: ["命令", "SFTP", "传输"]
                    Tool {
                        width: Math.min(72, (root.expanded - 72) / 3)
                        label: modelData
                        selected: index === 0
                        enabled: index === 0
                        onClicked: notes.focusEditor()
                    }
                }
            }
            NotebookPane {
                id: notes
                y: 38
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
    Item {
        id: pet
        // Embedded red-scarf cat clips and cadence match AiPetPane.
        property int frame: 32
        readonly property bool opening: frame >= 32
        Timer {
            running: pet.visible && root.visibility !== Window.Minimized
            repeat: true
            interval: pet.opening ? (pet.frame === 39 ? 680 : 160) : 240
            onTriggered: pet.frame = pet.opening ? (pet.frame === 39 ? 0 : pet.frame + 1) : (pet.frame + 1) % 4
        }
        visible: theme.christmas && !root.leftCollapsed && root.height >= 600
        x: 32
        y: root.height - (root.busy ? 351 : 364)
        width: 216
        height: 224
        Rectangle {
            width: parent.width
            height: 28
            color: theme.panel
            radius: 12
            border.color: theme.border
            Text { anchors.centerIn: parent; text: pet.opening ? "送花" : "AI 未连接"; font.pixelSize: 13; color: theme.ink }
        }
        Item {
            x: 18
            y: 39
            width: 180
            height: 180
            clip: true
            Image {
                source: "qrc:/art/cat.png"
                x: -(pet.frame % 8) * parent.width
                y: -Math.floor(pet.frame / 8) * parent.height
                width: parent.width * 8
                height: parent.height * 5
                mipmap: true
            }
        }
    }
    Popup {
        id: dialog
        anchors.centerIn: parent
        modal: true
        width: 416
        height: 188
        padding: 20
        background: Rectangle { color: theme.panel; radius: 12; border.color: theme.border }
        Column {
            spacing: 12
            Text { text: terminalSession.available ? "新建 Telnet 连接" : "未找到可用的 Telnet 组件"; color: theme.ink }
            Row {
                spacing: 20
                Column {
                    Text { text: "主机"; color: theme.ink }
                    TextField {
                        id: host
                        width: 178
                        height: 32
                        text: "127.0.0.1"
                        color: theme.ink
                        selectionColor: theme.accent
                        background: Rectangle {
                            color: theme.field
                            radius: 8
                            border.color: host.activeFocus ? theme.accent : theme.border
                        }
                        onAccepted: port.forceActiveFocus()
                    }
                }
                Column {
                    Text { text: "端口"; color: theme.ink }
                    TextField {
                        id: port
                        width: 178
                        text: "23"
                        height: 32
                        color: theme.ink
                        selectionColor: theme.accent
                        background: Rectangle {
                            color: theme.field
                            radius: 8
                            border.color: port.activeFocus ? theme.accent : theme.border
                        }
                        validator: IntValidator { bottom: 1; top: 65535 }
                        onAccepted: if (connectButton.enabled) connectButton.clicked()
                    }
                }
            }
            Row {
                anchors.right: parent.right
                spacing: 12
                Tool { label: "取消"; selected: true; width: 120; onClicked: dialog.close() }
                Tool {
                    id: connectButton
                    width: 120
                    label: "连接"
                    primary: true
                    enabled: terminalSession.available && host.text.trim().length > 0 && !host.text.trim().startsWith("-") && port.acceptableInput
                    onClicked: {
                        dialog.close()
                        sessions.openTelnet(host.text, Number(port.text))
                        root.focusTerminal()
                    }
                }
            }
        }
    }
}
