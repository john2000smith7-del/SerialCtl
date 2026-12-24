import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Popup {
    id: dialog
    parent: Overlay.overlay
    x: parent ? theme.snap((parent.width - width) / 2) : 0
    y: parent ? theme.snap((parent.height - height) / 2) : 0
    width: 488; height: Math.min(parent.height - 16, form.implicitHeight + theme.dialogPadding * 2)
    modal: true; focus: true; padding: theme.dialogPadding
    closePolicy: authRetry ? Popup.CloseOnEscape : (Popup.CloseOnEscape | Popup.CloseOnPressOutside)
    property bool forBuild: false
    property bool authRetry: false
    property string authMessage: ""
    property var assistantChat
    // UI combo order: 0 = 远程 SSH (default), 1 = API 网关, 2 = 本地 CLI.
    // Backend AiConnectionMode enum: 0 = Gateway, 1 = RemoteSsh, 2 = LocalCli.
    readonly property bool ssh: mode.index === 0
    readonly property bool gateway: mode.index === 1
    readonly property int backendMode: gateway ? 0 : ssh ? 1 : 2
    readonly property bool locked: !!assistantChat && assistantChat.active
    readonly property var savedList: !assistantChat ? [] : gateway ? assistantChat.savedGateways : ssh ? assistantChat.savedSsh : []
    readonly property int effectivePort: {
        var raw = port.text.trim()
        if (!/^[0-9]+$/.test(raw)) return 0
        var n = Number(raw)
        if (platformMode.checked) return (n >= 1 && n <= 55535) ? (10000 + n) : 0
        return (n >= 1 && n <= 65535) ? n : 0
    }
    readonly property bool remembered: !authRetry && !!assistantChat && (savedList.length >= 0) &&
        (gateway ? assistantChat.hasSavedGatewayKey(url.text)
                 : ssh ? (effectivePort > 0 && assistantChat.hasSavedSshPassword(host.text, effectivePort, user.text)) : false)
    readonly property string activeSecret: gateway ? gatewaySecret.text : sshPassword.text
    background: RoundedBox { radius: theme.cardRadius; color: theme.panel; borderWidth: theme.hairline; borderColor: theme.border }

    function modeToCombo(m) {
        const n = Number(m)
        if (n === 0) return 1
        if (n === 2) return 2
        return 0
    }
    function syncHistorySelection() {
        if (!assistantChat) { history.index = 0; return }
        if (gateway) {
            var target = url.text.trim().replace(/\/+$/, "").toLowerCase()
            var gws = assistantChat.savedGateways
            for (var i = 0; i < gws.length; ++i) {
                if (gws[i].url.replace(/\/+$/, "").toLowerCase() === target) {
                    history.index = i + 1
                    return
                }
            }
        } else if (ssh) {
            var h = host.text.trim().toLowerCase()
            var pt = dialog.effectivePort
            var u = user.text.trim()
            var sshs = assistantChat.savedSsh
            for (var j = 0; j < sshs.length; ++j) {
                if (sshs[j].host === h && sshs[j].port === pt && sshs[j].user === u) {
                    history.index = j + 1
                    return
                }
            }
        }
        history.index = 0
    }
    function focusPrimaryField() {
        if (locked) return
        if (authRetry) {
            Qt.callLater(function() {
                if (!dialog.visible || dialog.locked) return
                if (gateway) { gatewaySecret.input.forceActiveFocus(); gatewaySecret.input.selectAll() }
                else if (ssh) { sshPassword.input.forceActiveFocus(); sshPassword.input.selectAll() }
            })
            return
        }
        if (gateway) url.input.forceActiveFocus()
        else if (ssh) host.input.forceActiveFocus()
        else path.input.forceActiveFocus()
    }
    function clearAuthRetry() {
        authRetry = false
        authMessage = ""
    }
    function openForAuthRetry(reason) {
        forBuild = assistantChat === aiCards.boardChat
        authRetry = true
        authMessage = reason || ""
        if (dialog.visible) {
            sshPassword.text = ""
            gatewaySecret.text = ""
            remember.checked = true
            if (!authMessage)
                authMessage = gateway ? "认证失败，请输入新的 API 密钥" : "SSH 认证失败，请输入新的密码"
            focusPrimaryField()
            return
        }
        open()
    }
    onOpened: {
        assistantChat.refreshSavedConfigs()
        var p = assistantChat.profile
        mode.index = forBuild ? 0 : (p.mode === undefined ? 0 : modeToCombo(p.mode))
        provider.index = Number(p.provider || 0)
        url.text = p.url || ""
        modelName.text = p.model || ""
        host.text = p.host || ""
        user.text = p.user || ""
        platformMode.checked = (p.platformMode === true || p.platformMode === "true" || Number(p.platformMode) === 1)
        const savedPort = Number(p.port || 0)
        port.text = platformMode.checked
            ? (p.employeeNumber ? String(p.employeeNumber) : (savedPort > 10000 && savedPort <= 65535 ? String(savedPort - 10000) : ""))
            : String(savedPort || 22)
        path.text = p.cwd || ""
        sshPassword.text = ""
        gatewaySecret.text = ""
        remember.checked = true
        syncHistorySelection()
        if (authRetry && !authMessage)
            authMessage = gateway ? "认证失败，请输入新的 API 密钥" : "SSH 认证失败，请输入新的密码"
        focusPrimaryField()
    }
    onClosed: { sshPassword.text = ""; gatewaySecret.text = ""; forBuild = false; clearAuthRetry(); removal.close() }
    function connectNow() {
        if (!connectButton.enabled || locked) return
        var profile = {mode: backendMode, provider: provider.index, cwd: gateway ? "" : path.text.trim(),
                       url: url.text.trim(), model: gateway ? modelName.text.trim() : "",
                       host: host.text.trim(), user: user.text.trim(),
                       port: ssh ? effectivePort : Number(port.text),
                       platformMode: ssh && platformMode.checked,
                       employeeNumber: (ssh && platformMode.checked) ? port.text.trim() : ""}
        assistantChat.open(profile, activeSecret, remember.checked)
        sshPassword.text = ""
        gatewaySecret.text = ""
        close()
    }
    Column {
        id: form
        width: parent.width; spacing: theme.dialogGap
        Item {
            width: parent.width; height: 28
            Text {
                height: 28; verticalAlignment: Text.AlignVCenter
                text: dialog.authRetry ? (dialog.gateway ? "重新验证 API 密钥" : "重新验证 AI SSH 密码") : "连接 AI"
                color: theme.ink; font: titleFont
            }
            Tool { anchors.right: parent.right; width: 28; height: 28; glyph: 29; hint: "关闭"; onClicked: dialog.close() }
        }
        Row {
            width: parent.width
            spacing: theme.dialogGap
            ConnectionChoice {
                id: mode; enabled: !dialog.forBuild && !dialog.locked; label: "连接方式"; width: (parent.width - theme.dialogGap) / 2
                model: ["远程 SSH", "API 网关", "本地 CLI"]
                input.onActivated: {
                    dialog.clearAuthRetry()
                    sshPassword.text = ""
                    gatewaySecret.text = ""
                    dialog.syncHistorySelection()
                    dialog.focusPrimaryField()
                }
            }
            ConnectionChoice {
                id: provider; enabled: !dialog.locked; label: "服务"; width: (parent.width - theme.dialogGap) / 2; visible: !dialog.gateway
                model: ["Codex", "Antigravity"]
            }
        }
        Item {
            width: parent.width; height: history.implicitHeight
            visible: dialog.gateway || dialog.ssh
            ConnectionChoice {
                id: history
                width: parent.width - 36
                enabled: !dialog.locked
                label: "历史连接"
                model: ["历史连接…"].concat(dialog.savedList.map(function(row) {
                    if (dialog.gateway) return row.model ? row.url + " · " + row.model : row.url
                    return row.platformMode && row.employeeNumber
                        ? (row.user + "@" + row.host + " (工号 " + row.employeeNumber + ")")
                        : (row.user + "@" + row.host + ":" + row.port)
                }))
                input.onActivated: {
                    dialog.clearAuthRetry()
                    sshPassword.text = ""
                    gatewaySecret.text = ""
                    if (index < 1) return
                    var row = dialog.savedList[index - 1]
                    if (!row) return
                    if (dialog.gateway) {
                        url.text = row.url
                        modelName.text = row.model || ""
                    } else {
                        host.text = row.host
                        platformMode.checked = !!row.platformMode
                        port.text = platformMode.checked
                            ? (row.employeeNumber ? String(row.employeeNumber) : (row.port > 10000 ? String(row.port - 10000) : ""))
                            : String(row.port)
                        user.text = row.user
                        provider.index = row.provider || 0
                        path.text = row.cwd || ""
                    }
                    remember.checked = true
                    connectButton.forceActiveFocus()
                }
            }
            Tool {
                anchors.right: parent.right; y: 24; width: 28; height: 28; glyph: 3
                enabled: !dialog.locked && history.index > 0
                hint: dialog.gateway ? "删除已保存的网关配置和密钥" : "删除已保存的 SSH 连接和密码"
                onClicked: removal.open()
            }
        }
        ConnectionField {
            id: url; width: parent.width; visible: dialog.gateway; enabled: !dialog.locked
            label: "网关地址"; input.placeholderText: "https://…/v1"
            input.onTextEdited: { dialog.clearAuthRetry(); gatewaySecret.text = ""; dialog.syncHistorySelection() }
        }
        Row {
            width: parent.width; spacing: theme.dialogGap; visible: dialog.gateway
            ConnectionField {
                id: modelName; width: (parent.width - theme.dialogGap) / 2; enabled: !dialog.locked
                label: "默认模型"; input.placeholderText: "留空自动获取"
            }
            ConnectionField {
                id: gatewaySecret; width: (parent.width - theme.dialogGap) / 2; enabled: !dialog.locked
                label: "API 密钥"
                input.echoMode: TextInput.Password
                input.placeholderText: dialog.authRetry ? "输入新的 API 密钥" : dialog.remembered ? "已保存，留空直连" : "输入 API 密钥"
                input.onAccepted: dialog.connectNow()
            }
        }
        Row {
            width: parent.width; spacing: theme.dialogGap; visible: dialog.ssh
            ConnectionField {
                id: host; width: parent.width - 154; enabled: !dialog.locked; label: "服务器"
                input.placeholderText: platformMode.checked ? "一体化平台 IP 或域名" : "服务器 IP 或域名"
                input.onTextEdited: { dialog.clearAuthRetry(); sshPassword.text = ""; dialog.syncHistorySelection() }
                input.onAccepted: port.input.forceActiveFocus()
            }
            ConnectionField {
                id: port; width: 142; enabled: !dialog.locked
                label: platformMode.checked ? (dialog.effectivePort > 0 ? "员工工号 · " + dialog.effectivePort : "员工工号") : "端口"
                input.placeholderText: platformMode.checked ? "1–55535" : "22"
                input.validator: IntValidator { bottom: 1; top: platformMode.checked ? 55535 : 65535 }
                input.onTextEdited: { dialog.clearAuthRetry(); sshPassword.text = ""; dialog.syncHistorySelection() }
                input.onAccepted: user.input.forceActiveFocus()
            }
        }
        Row {
            width: parent.width; spacing: theme.dialogGap; visible: dialog.ssh
            ConnectionField {
                id: user; width: (parent.width - theme.dialogGap) / 2; enabled: !dialog.locked; label: "用户名"
                input.placeholderText: "例如 linux"
                input.onTextEdited: { dialog.clearAuthRetry(); sshPassword.text = ""; dialog.syncHistorySelection() }
                input.onAccepted: sshPassword.input.forceActiveFocus()
            }
            ConnectionField {
                id: sshPassword; width: (parent.width - theme.dialogGap) / 2; enabled: !dialog.locked
                label: "SSH 密码"
                input.echoMode: TextInput.Password
                input.placeholderText: dialog.authRetry ? "输入新的 SSH 密码" : dialog.remembered ? "已保存，留空直连" : "输入 SSH 密码"
                input.onAccepted: dialog.connectNow()
            }
        }
        ConnectionField {
            id: path; width: parent.width; visible: !dialog.gateway; enabled: !dialog.locked; label: "工作目录"
            input.placeholderText: dialog.ssh ? "/home/linux/workspace" : "本地目录"
            input.onAccepted: dialog.connectNow()
        }
        Row {
            width: parent.width; spacing: theme.dialogGap; visible: dialog.gateway || dialog.ssh
            CompactCheck {
                id: remember
                width: dialog.ssh ? (parent.width - theme.dialogGap) / 2 : parent.width
                enabled: !dialog.locked
                leftPadding: 0
                checked: true
                text: dialog.authRetry
                    ? (dialog.gateway ? "成功后更新已保存密钥" : "成功后更新已保存密码")
                    : (dialog.gateway ? "连接成功后保存密钥" : "连接成功后保存密码")
            }
            CompactCheck {
                id: platformMode
                visible: dialog.ssh
                width: (parent.width - theme.dialogGap) / 2
                enabled: !dialog.locked
                leftPadding: 0
                checked: false
                text: "员工工号模式"
                onClicked: {
                    var raw = port.text.trim()
                    var n = /^[0-9]+$/.test(raw) ? Number(raw) : 0
                    if (checked) {
                        port.text = (n > 10000 && n <= 65535) ? String(n - 10000) : ""
                    } else {
                        port.text = (n >= 1 && n <= 55535) ? String(10000 + n) : "22"
                    }
                    sshPassword.text = ""
                    dialog.syncHistorySelection()
                }
            }
        }
        Text {
            visible: !!dialog.authMessage
            height: visible ? implicitHeight : 0
            width: parent.width
            wrapMode: Text.WordWrap
            color: theme.danger
            font.family: uiFontFamily
            font.pixelSize: 13
            text: dialog.authMessage
        }
        Row {
            width: parent.width
            spacing: theme.dialogGap
            Tool { width: (parent.width - theme.dialogGap) / 2; label: "取消"; selected: true; onClicked: dialog.close() }
            Tool {
                id: connectButton
                width: (parent.width - theme.dialogGap) / 2
                label: dialog.locked ? "断开连接" : dialog.authRetry ? "重新连接" : "连接"
                primary: !dialog.locked && enabled
                selected: dialog.locked || !enabled
                ink: dialog.locked ? theme.danger : (enabled ? theme.ink : theme.muted)
                enabled: dialog.locked ? (assistantChat.connected && !assistantChat.busy) :
                         (dialog.gateway ? !!url.text.trim() && (!!gatewaySecret.text || dialog.remembered) :
                          dialog.ssh ? !!host.text.trim() && !!user.text.trim() && dialog.effectivePort > 0 && (!!sshPassword.text || dialog.remembered) :
                          !!path.text.trim())
                onClicked: {
                    if (dialog.locked) { assistantChat.close(); dialog.close() }
                    else dialog.connectNow()
                }
            }
        }
    }
    Popup {
        id: removal
        parent: dialog.contentItem
        x: Math.round((parent.width - width) / 2)
        y: Math.round((parent.height - height) / 2)
        width: Math.min(370, parent.width); height: removeCol.implicitHeight + theme.dialogPadding * 2
        padding: theme.dialogPadding; focus: true; modal: true
        background: RoundedBox { color: theme.panel; radius: theme.cardRadius; borderWidth: theme.hairline; borderColor: theme.border }
        Column {
            id: removeCol
            width: parent.width; spacing: 10
            Text {
                text: dialog.gateway ? "删除这条网关配置和已保存的密钥？" : "删除这条连接和已保存的密码？"
                color: theme.ink; font.family: uiFontFamily; font.pixelSize: 15
            }
            Text {
                text: history.input.currentText; textFormat: Text.PlainText
                width: parent.width; elide: Text.ElideMiddle; color: theme.muted; font.pixelSize: 13
            }
            Row {
                width: parent.width; spacing: theme.dialogGap
                Tool { label: "取消"; width: (parent.width - theme.dialogGap) / 2; selected: true; onClicked: removal.close() }
                Tool {
                    label: "删除"; ink: theme.danger; selected: true; width: (parent.width - theme.dialogGap) / 2
                    onClicked: {
                        var row = dialog.savedList[history.index - 1]
                        if (row) {
                            if (dialog.gateway) {
                                assistantChat.forgetSavedGateway(row.url)
                                url.text = ""; modelName.text = ""
                            } else {
                                assistantChat.forgetSavedSsh(row.host, row.port, row.user)
                                host.text = ""; user.text = ""; path.text = ""
                            }
                        }
                        sshPassword.text = ""
                        gatewaySecret.text = ""
                        history.index = 0
                        removal.close()
                    }
                }
            }
        }
    }
}
