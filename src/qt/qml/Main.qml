import QtQuick 2.15
import QtQuick.Window 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

ApplicationWindow {
    id: root
    onClosing: terminalSession.disconnectTelnet()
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
    property bool busy: terminalSession.connected || terminalSession.connecting
    readonly property bool narrow: width < 840
    readonly property int expanded: Math.max(260, Math.min(preferredWidth, width - left.width - 448))
    Behavior on progress {
        NumberAnimation { duration: 200; easing.type: Easing.InOutCubic }
    }
    function openTelnet() {
        if (busy) {
            terminal.forceActiveFocus()
            return
        }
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
                    enabled: index === 2
                    onClicked: root.openTelnet()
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
                hint: "断开"
                enabled: root.busy
                onClicked: terminalSession.disconnectTelnet()
            }
            Tool {
                x: 130
                y: 16
                glyph: 14
                hint: "重新连接"
                enabled: !root.busy
                onClicked: root.openTelnet()
            }
            Rectangle {
                x: 16
                y: 62
                width: parent.width - 32
                height: 48
                radius: 12
                visible: terminalSession.address.length > 0
                color: root.busy ? theme.accent : theme.raised
                Icon {
                    x: 10
                    y: 12
                    glyph: 2
                    toolbar: true
                    white: root.busy || theme.dark
                    width: 24
                    height: width
                }
                Column {
                    x: 40
                    y: 4
                    width: parent.width - 44
                    Text {
                        width: parent.width
                        text: terminalSession.address
                        color: root.busy ? "white" : theme.ink
                        elide: Text.ElideRight
                        font.pixelSize: 13
                    }
                    Text {
                        text: terminalSession.connected ? "● 已连接" : terminalSession.connecting ? "连接中" : "已断开"
                        color: root.busy ? "white" : theme.muted
                        font.pixelSize: 12
                    }
                }
                MouseArea { anchors.fill: parent; onClicked: root.openTelnet() }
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
                label: root.busy ? "全部断开" : "全部关闭"
                ink: root.busy ? theme.danger : theme.muted
                enabled: root.busy
                onClicked: terminalSession.disconnectTelnet()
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
        TerminalView {
            id: terminal
            anchors.fill: parent
            anchors.margins: 2
            session: terminalSession
            dark: theme.dark
            focus: true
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
                        onClicked: editor.forceActiveFocus()
                    }
                }
            }
            Icon { x: 10; y: 46; width: 16; height: 16; glyph: 2 }
            Text {
                x: 30
                y: 42
                text: "命令笔记.txt"
                font.pixelSize: 13
                color: theme.ink
            }
            Text { anchors.right: parent.right; y: 42; text: "···"; font.letterSpacing: 8; color: theme.ink }
            Row {
                y: 76
                Repeater {
                    model: [8,22,23,24]
                    Tool {
                        width: (root.expanded - 32) / 4
                        glyph: modelData
                        enabled: false
                    }
                }
            }
            Flickable {
                y: 118
                width: parent.width
                height: parent.height - y
                clip: true
                contentWidth: Math.max(width, editor.contentWidth + 52)
                contentHeight: editor.height
                boundsBehavior: Flickable.StopAtBounds
                Column {
                    Repeater {
                        model: editor.lineCount
                        Text {
                            width: 42
                            height: editor.lineCount > 0 ? editor.contentHeight / editor.lineCount : 24
                            horizontalAlignment: Text.AlignRight
                            text: index + 1
                            color: theme.muted
                            font.pixelSize: 15
                        }
                    }
                }
                TextEdit {
                    id: editor
                    x: 50
                    width: Math.max(100, root.expanded - 82)
                    text: "# 帮助\nhelp\n\n# 启动信息\nprintenv\nmmc list\n"
                    color: theme.ink
                    font.family: Qt.platform.os === "windows" ? "Consolas" : "DejaVu Sans Mono"
                    font.pixelSize: 16
                    font.letterSpacing: -1
                    readOnly: true
                    selectByMouse: true
                    wrapMode: TextEdit.NoWrap
                }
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
                    enabled: terminalSession.available && host.text.trim().length > 0 && port.acceptableInput
                    onClicked: {
                        dialog.close()
                        terminal.forceActiveFocus()
                        terminalSession.connectTelnet(host.text, Number(port.text))
                    }
                }
            }
        }
    }
}
