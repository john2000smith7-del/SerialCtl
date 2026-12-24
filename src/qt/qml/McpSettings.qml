import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Item {
    id: box
    signal close()
    readonly property bool ready: mcpService.endpoint.length > 0
    readonly property bool validPort: listenPort.input.acceptableInput && Number(listenPort.text) <= 65535
    readonly property bool local: bindAddress.input.currentText === "127.0.0.1"
    readonly property bool validStart: validPort && (local || accessToken.input.acceptableInput)
    readonly property var catalog: mcpService.toolCatalog()
    readonly property color accentInk: theme.dark ? "#7aa2ff" : theme.accent
    property bool revealToken: false
    implicitHeight: content.implicitHeight

    function loadPreferences() {
        const interfaces = mcpService.interfaces()
        if (mcpService.active && !interfaces.includes(mcpService.preferredAddress)) interfaces.push(mcpService.preferredAddress)
        bindAddress.model = interfaces
        bindAddress.index = Math.max(0, interfaces.indexOf(mcpService.preferredAddress))
        listenPort.text = String(mcpService.port > 0 ? mcpService.port : mcpService.preferredPort)
        syncToken()
    }
    function syncToken() {
        if (local) accessToken.text = ""
        else if (mcpService.active && mcpService.activeToken.length) accessToken.text = mcpService.activeToken
        else if (!accessToken.text.length) accessToken.text = mcpService.ensureToken()
    }
    function toggleService() {
        if (mcpService.active) mcpService.stop()
        else mcpService.start(Number(listenPort.text), bindAddress.input.currentText, accessToken.text)
    }
    function copyText(value, okMsg) {
        if (!value || !value.length) return
        clipHelper.text = value
        clipHelper.selectAll()
        clipHelper.copy()
        clipHelper.text = ""
        statusPopup.show(okMsg)
    }
    function copyEndpoint() { copyText(mcpService.endpoint, "已复制服务地址") }
    function copyConfig() { copyText(mcpService.clientConfigJson(), "已复制 MCP 客户端配置（含地址与令牌）") }

    TextEdit { id: clipHelper; visible: false }

    Connections {
        target: mcpService
        function onChanged() {
            if (!box.visible) return
            if (mcpService.active) {
                const idx = bindAddress.model.indexOf(mcpService.preferredAddress)
                if (idx >= 0 && bindAddress.index !== idx) bindAddress.index = idx
                if (!box.local && mcpService.activeToken.length)
                    accessToken.text = mcpService.activeToken
            }
            if (mcpService.port > 0)
                listenPort.text = String(mcpService.port)
        }
    }

    Column {
        id: content
        width: parent.width
        spacing: 12

        // Service connection & authentication card
        RoundedBox {
            width: parent.width
            height: ctrlCol.implicitHeight + 24
            color: theme.field
            radius: theme.cardRadius
            borderWidth: theme.hairline
            borderColor: theme.border

            Column {
                id: ctrlCol
                x: 14; y: 12; width: parent.width - 28; spacing: 10

                Item {
                    width: parent.width; height: 26
                    Row {
                        height: 26; spacing: 8
                        Text {
                            height: 26; verticalAlignment: Text.AlignVCenter
                            text: "MCP 服务"; font.family: uiFontFamily; font.pixelSize: 14; font.weight: theme.titleWeight; color: theme.ink
                        }
                        Rectangle {
                            width: 8; height: 8; radius: 4; anchors.verticalCenter: parent.verticalCenter
                            color: box.ready ? box.accentInk : theme.muted
                        }
                        Text {
                            height: 26; verticalAlignment: Text.AlignVCenter
                            color: box.ready ? box.accentInk : theme.muted
                            font.pixelSize: 13
                            text: box.ready
                                ? ("运行中 · " + (mcpService.readOnly ? "仅只读" : "读写控制") + " · " + mcpService.sessionCount + " 个会话")
                                : (mcpService.status || "未启动")
                        }
                    }
                    Row {
                        anchors.right: parent.right; height: 26; spacing: 14
                        CompactCheck {
                            height: 26; text: "自动开启"
                            checked: mcpService.autoStart
                            onToggled: mcpService.autoStart = checked
                        }
                        CompactCheck {
                            height: 26; text: "仅只读"
                            checked: mcpService.readOnly
                            onToggled: mcpService.readOnly = checked
                        }
                    }
                }

                Row {
                    width: parent.width; spacing: 10
                    ConnectionChoice {
                        id: bindAddress; width: 162; label: "监听地址"
                        model: ["127.0.0.1"]; enabled: !mcpService.active
                        input.onActivated: {
                            accessToken.text = ""
                            box.syncToken()
                        }
                    }
                    ConnectionField {
                        id: listenPort; width: 112; label: "端口"; text: "7080"
                        enabled: !mcpService.active
                        input.placeholderText: "0 自动"
                        input.maximumLength: 5
                        input.validator: RegExpValidator { regExp: /[0-9]{1,5}/ }
                    }
                    ConnectionField {
                        id: accessToken
                        width: Math.max(140, parent.width - 162 - 112 - 20 - 36)
                        label: "访问令牌"
                        enabled: !box.local
                        input.readOnly: mcpService.active
                        input.echoMode: box.revealToken ? TextInput.Normal : TextInput.Password
                        input.maximumLength: 128
                        input.validator: RegularExpressionValidator { regularExpression: /[A-Za-z0-9._~-]{16,128}/ }
                    }
                    Tool {
                        y: 24; width: 28; height: 28
                        glyph: mcpService.active ? 4 : 32
                        enabled: !box.local && (!mcpService.active || accessToken.text.length >= 16)
                        opacity: enabled ? 1 : 0.45
                        hint: mcpService.active ? "复制访问令牌" : "重新生成访问令牌"
                        onClicked: {
                            if (mcpService.active) box.copyText(accessToken.text, "已复制访问令牌")
                            else accessToken.text = mcpService.regenerateToken()
                        }
                    }
                }

                ConnectionField {
                    id: endpoint
                    width: parent.width; label: "服务地址"; text: mcpService.endpoint
                    input.placeholderText: "未启动"
                    input.readOnly: true
                }
            }
        }

        // Grouped MCP capabilities list — matching ShortcutSettings card-list aesthetic
        Repeater {
            model: box.catalog
            Column {
                width: content.width
                spacing: 6
                readonly property var groupData: modelData

                Row {
                    width: parent.width
                    spacing: 8
                    Text {
                        height: 20; verticalAlignment: Text.AlignVCenter
                        text: groupData.title
                        color: theme.ink
                        font.family: uiFontFamily; font.pixelSize: 13; font.weight: theme.titleWeight
                    }
                    RoundedBox {
                        width: mcpCountLabel.implicitWidth + 14; height: 20; radius: 10
                        color: theme.field; borderWidth: theme.hairline; borderColor: theme.border
                        Text {
                            id: mcpCountLabel
                            anchors.centerIn: parent
                            text: groupData.tools.length + " 项"
                            color: theme.muted; font.family: uiFontFamily; font.pixelSize: 11
                        }
                    }
                }

                RoundedBox {
                    width: parent.width
                    height: toolGrid.implicitHeight + 12
                    color: theme.field
                    radius: theme.cardRadius
                    borderWidth: theme.hairline
                    borderColor: theme.border

                    Grid {
                        id: toolGrid
                        x: 6; y: 6
                        width: parent.width - 12
                        columns: width >= 560 ? 2 : 1
                        columnSpacing: 8
                        rowSpacing: 4
                        readonly property real cellWidth: (width - columnSpacing * (columns - 1)) / columns

                        Repeater {
                            model: groupData.tools
                            Rectangle {
                                readonly property bool disabledByRo: mcpService.readOnly && modelData.kind !== "read"
                                width: toolGrid.cellWidth
                                height: 46
                                radius: theme.itemRadius
                                color: toolHover.containsMouse ? theme.raised : "transparent"
                                opacity: disabledByRo ? 0.45 : 1.0

                                MouseArea {
                                    id: toolHover
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    acceptedButtons: Qt.NoButton
                                }

                                Column {
                                    x: 10
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: parent.width - 78
                                    spacing: 1
                                    Text {
                                        width: parent.width; elide: Text.ElideRight
                                        text: modelData.name
                                        color: theme.ink
                                        font.family: monoFontFamily; font.pixelSize: 12; font.weight: Font.Medium
                                    }
                                    Text {
                                        width: parent.width; elide: Text.ElideRight
                                        text: modelData.desc
                                        color: theme.muted
                                        font.family: uiFontFamily; font.pixelSize: 11
                                    }
                                }

                                RoundedBox {
                                    anchors.right: parent.right; anchors.rightMargin: 8
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 54; height: 22; radius: 11
                                    color: parent.disabledByRo ? theme.window
                                         : modelData.kind === "guarded" ? Qt.rgba(theme.danger.r, theme.danger.g, theme.danger.b, theme.dark ? 0.22 : 0.10)
                                         : modelData.kind === "write" ? Qt.rgba(box.accentInk.r, box.accentInk.g, box.accentInk.b, theme.dark ? 0.20 : 0.10)
                                         : theme.window
                                    borderWidth: theme.hairline
                                    borderColor: parent.disabledByRo ? theme.border
                                               : modelData.kind === "guarded" ? theme.danger
                                               : modelData.kind === "write" ? box.accentInk
                                               : theme.border
                                    Text {
                                        anchors.centerIn: parent
                                        font.family: uiFontFamily; font.pixelSize: 11
                                        color: parent.parent.disabledByRo ? theme.muted
                                             : modelData.kind === "guarded" ? theme.danger
                                             : modelData.kind === "write" ? box.accentInk
                                             : theme.muted
                                        text: parent.parent.disabledByRo ? "已禁用"
                                            : modelData.kind === "guarded" ? "受控"
                                            : modelData.kind === "write" ? "操作"
                                            : "读取"
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    onVisibleChanged: {
        if (!accessToken) return
        if (visible) loadPreferences()
        else { accessToken.text = ""; revealToken = false }
    }
}
