import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Popup {
    id: browser
    property var assistantChat
    property var preferredSession: null
    property string currentRemotePath: ""
    property int currentPermission: 2
    signal remoteWorkspaceSelected(var session, string path, int permission)
    signal remoteWorkspaceCleared()

    readonly property bool remoteCodex: !!assistantChat && assistantChat.profile.mode === 1 && !assistantChat.profile.provider
    parent: Overlay.overlay
    x: parent ? theme.snap((parent.width - width) / 2) : 0
    y: parent ? theme.snap((parent.height - height) / 2) : 0
    width: Math.min(560, parent.width - 16)
    height: Math.min(browser.remoteCodex ? 500 : 560, parent.height - 16)
    padding: theme.dialogPadding; modal: true; focus: true
    background: RoundedBox { color: theme.panel; radius: theme.cardRadius; borderWidth: theme.hairline; borderColor: theme.border }
    property string notice: ""
    property bool loading: false
    property bool creatingDir: false
    property bool createOpen: false
    property bool showHidden: false
    property var rawChildren: []
    property var sources: []
    property var channel: null
    property string key: ""
    property string verifiedPath: ""
    function applyFilter() {
        const out = []
        for (let i = 0; i < rawChildren.length; ++i) {
            const p = rawChildren[i]
            const leaf = p.slice(p.lastIndexOf("/") + 1)
            if (!showHidden && leaf.charAt(0) === ".") continue
            out.push(p)
        }
        list.model = out
        if (!loading && verifiedPath) {
            notice = out.length ? "" : (rawChildren.length ? "仅包含隐藏目录（可勾选「显示隐藏」）" : "没有可见子目录")
        }
    }
    onShowHiddenChanged: applyFilter()

    function validSource() {
        if (remoteCodex) {
            return !key || (channel && channel.connected &&
                            sessions.projectSource(assistantChat.profile, key) === channel)
        }
        return !!key && !!channel && channel.connected && sessions.sshProjectSource(key) === channel
    }
    function cancel() {
        if (assistantChat) assistantChat.cancelBrowse()
        if (channel) channel.cancelProject()
        loading = false
        creatingDir = false
        createOpen = false
        newDirInput.text = ""
        verifiedPath = ""
    }
    function submitCreateDir() {
        const name = newDirInput.text.trim()
        const parentDir = verifiedPath || folder.text.trim()
        if (!name || !parentDir || parentDir.charAt(0) !== "/" || !validSource()) return
        if (name === "." || name === ".." || name.indexOf("/") >= 0 || name.indexOf("\\") >= 0) {
            notice = "目录名称不能包含路径分隔符"
            return
        }
        creatingDir = true
        notice = "正在创建目录…"
        if (key) channel.createProjectDirectory(parentDir, name)
        else assistantChat.createDirectory(parentDir, name)
    }
    function finishCreateDir(path, error) {
        if (!visible || !creatingDir) return
        creatingDir = false
        if (error) {
            notice = error
            return
        }
        createOpen = false
        newDirInput.text = ""
        browse(path || verifiedPath || folder.text)
    }
    function choose(index) {
        cancel()
        if (remoteCodex) {
            key = index > 0 ? sources[index - 1].key : ""
            channel = key ? sessions.projectSource(assistantChat.profile, key) : null
            folder.text = key ? (channel && channel.sftp.loaded ? channel.sftp.path : "") : assistantChat.directory
            browse(folder.text)
            return
        }
        if (index < 0 || index >= sources.length) {
            key = ""
            channel = null
            folder.text = ""
            list.model = []
            notice = "当前没有已连接的 SSH 会话，请先通过顶部「SSH」连接服务器"
            return
        }
        key = sources[index].key
        channel = sessions.sshProjectSource(key)
        if (!validSource()) {
            folder.text = ""
            list.model = []
            notice = "所选 SSH 会话已断开，请重新选择"
            return
        }
        if (channel === preferredSession && currentRemotePath.charAt(0) === "/")
            folder.text = currentRemotePath
        else if (sources[index].path)
            folder.text = sources[index].path
        else
            folder.text = ""
        browse(folder.text)
    }
    function browse(path) {
        rawChildren = []
        list.model = []
        verifiedPath = ""
        if (!validSource()) {
            notice = remoteCodex ? "所选 SSH 会话已断开，请重新打开项目目录"
                                 : "当前没有可用的已连接 SSH 会话，请先通过顶部「SSH」连接服务器"
            return
        }
        notice = "正在读取服务器目录…"
        loading = true
        if (key) channel.browseProject(path)
        else assistantChat.browseDirectory(path)
    }
    function complete(path, children, error) {
        if (!visible || !loading || !validSource()) return
        loading = false
        if (error) {
            rawChildren = []
            list.model = []
            notice = error
            return
        }
        folder.text = verifiedPath = path
        rawChildren = children || []
        applyFilter()
    }
    onOpened: {
        if (remoteCodex) {
            sources = sessions.projectSources(assistantChat.profile)
            source.model = ["AI 连接"].concat(sources.map(function(item) { return item.label }))
            source.index = 0
            choose(0)
        } else {
            permChoice.index = currentPermission === 2 ? 1 : 0
            sources = sessions.sshProjectSources()
            if (sources.length === 0) {
                source.model = ["暂无已连接的 SSH 会话"]
                source.index = 0
                choose(-1)
                return
            }
            source.model = sources.map(function(item) { return item.label })
            var initial = 0
            if (preferredSession) {
                for (var i = 0; i < sources.length; ++i) {
                    if (sessions.sshProjectSource(sources[i].key) === preferredSession) {
                        initial = i
                        break
                    }
                }
            }
            source.index = initial
            choose(initial)
        }
    }
    onClosed: {
        cancel()
        channel = null
        key = ""
        sources = []
        rawChildren = []
        list.model = []
    }
    Connections {
        target: browser.channel
        function onProjectResult(path, children, error) { browser.complete(path, children, error) }
        function onProjectDirectoryCreated(path, error) { browser.finishCreateDir(path, error) }
        function onStateChanged() { if (!browser.validSource()) browser.close() }
    }
    Connections {
        target: assistantChat
        function onChanged() { if (!assistantChat.connected || assistantChat.busy) browser.close() }
        function onDirectoryResult(path, children, error) {
            if (browser.remoteCodex && !browser.key) browser.complete(path, children, error)
        }
        function onDirectoryCreated(path, error) {
            if (browser.remoteCodex && !browser.key) browser.finishCreateDir(path, error)
        }
    }

    Item {
        id: headerRow
        width: parent.width; height: 28
        Text { height: 28; verticalAlignment: Text.AlignVCenter; text: "远程项目目录"; color: theme.ink; font: titleFont }
        Tool { anchors.right: parent.right; width: 28; height: 28; glyph: 29; hint: "关闭"; onClicked: browser.close() }
    }
    ConnectionChoice {
        id: source
        anchors.top: headerRow.bottom; anchors.topMargin: visible ? 10 : 0
        width: parent.width
        visible: !browser.remoteCodex || browser.sources.length > 0
        height: visible ? implicitHeight : 0
        enabled: browser.remoteCodex ? browser.sources.length > 0 : browser.sources.length > 0
        label: browser.remoteCodex ? "浏览目录使用的连接" : "关联 SSH 连接"
        input.onActivated: browser.choose(index)
    }
    ConnectionField {
        id: folder
        anchors.top: source.bottom; anchors.topMargin: 10
        width: parent.width; label: "SSH 项目目录"
        input.enabled: !browser.loading && (browser.remoteCodex || browser.sources.length > 0)
        input.placeholderText: "/home/linux/workspace"
        input.onAccepted: browser.browse(folder.text)
    }
    Item {
        id: actions
        anchors.top: folder.bottom; anchors.topMargin: 10
        width: parent.width; height: 28
        Row {
            spacing: 8
            Tool {
                height: 28; selected: true; glyph: 16; label: "主目录"
                enabled: !browser.loading && !browser.creatingDir && (browser.remoteCodex || browser.sources.length > 0)
                opacity: enabled ? 1 : 0.45
                onClicked: browser.browse("")
            }
            Tool {
                height: 28; selected: true; glyph: 33; label: "上一级"
                enabled: !browser.loading && !browser.creatingDir && (browser.remoteCodex || browser.sources.length > 0) && folder.text.length > 1
                opacity: enabled ? 1 : 0.45
                onClicked: {
                    var path = folder.text.replace(/\/+$/, "")
                    browser.browse(path.slice(0, path.lastIndexOf("/")) || "/")
                }
            }
            Tool {
                height: 28; selected: true; glyph: 14; label: "浏览"
                enabled: !browser.loading && !browser.creatingDir && (browser.remoteCodex || browser.sources.length > 0)
                opacity: enabled ? 1 : 0.45
                onClicked: browser.browse(folder.text)
            }
            Tool {
                height: 28; selected: true; glyph: 1; label: "新建目录"
                enabled: !browser.loading && !browser.creatingDir && (browser.remoteCodex || browser.sources.length > 0) &&
                         (browser.verifiedPath.length > 0 || folder.text.charAt(0) === "/")
                opacity: enabled ? 1 : 0.45
                onClicked: {
                    browser.createOpen = !browser.createOpen
                    if (browser.createOpen) {
                        newDirInput.text = ""
                        newDirInput.forceActiveFocus()
                    }
                }
            }
        }
        CompactCheck {
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            leftPadding: 0
            checked: browser.showHidden
            text: "显示隐藏"
            onClicked: browser.showHidden = checked
        }
    }
    Row {
        id: createRow
        anchors.top: actions.bottom; anchors.topMargin: visible ? 8 : 0
        width: parent.width; spacing: 8
        visible: browser.createOpen
        height: visible ? 32 : 0
        TextField {
            id: newDirInput
            width: Math.max(80, parent.width - createConfirmBtn.width - createCancelBtn.width - 16)
            height: 32
            leftPadding: 10; rightPadding: 10; topPadding: 0; bottomPadding: 0
            verticalAlignment: TextInput.AlignVCenter
            enabled: !browser.creatingDir
            placeholderText: "输入新目录名称"
            color: theme.ink; placeholderTextColor: theme.muted; selectByMouse: true; hoverEnabled: true
            selectedTextColor: "white"; selectionColor: theme.accent
            font.family: uiFontFamily; font.pixelSize: 14
            maximumLength: 128
            background: RoundedBox {
                radius: theme.fieldRadius; color: theme.field; borderWidth: theme.hairline
                borderColor: newDirInput.activeFocus ? theme.accent : (newDirInput.hovered ? theme.borderHover : theme.border)
            }
            onAccepted: browser.submitCreateDir()
            Keys.onEscapePressed: { browser.createOpen = false; newDirInput.text = "" }
        }
        Tool {
            id: createConfirmBtn
            height: 32; primary: enabled; selected: !enabled; ink: enabled ? theme.ink : theme.muted
            label: browser.creatingDir ? "创建中…" : "创建"
            enabled: !browser.creatingDir && !!newDirInput.text.trim()
            onClicked: browser.submitCreateDir()
        }
        Tool {
            id: createCancelBtn
            height: 32; selected: true; label: "取消"
            enabled: !browser.creatingDir
            onClicked: { browser.createOpen = false; newDirInput.text = "" }
        }
    }
    Text {
        id: note
        anchors.top: createRow.bottom; anchors.topMargin: visible ? 8 : 0
        width: parent.width
        visible: browser.notice.length > 0
        height: visible ? implicitHeight : 0
        wrapMode: Text.WrapAnywhere; maximumLineCount: 2; elide: Text.ElideRight
        color: theme.muted; font.pixelSize: 13; textFormat: Text.PlainText; text: browser.notice
    }
    RoundedBox {
        width: parent.width
        anchors.top: note.bottom; anchors.topMargin: 10
        anchors.bottom: permRow.top; anchors.bottomMargin: 10
        color: theme.field; radius: theme.cardRadius; borderWidth: theme.hairline; borderColor: theme.border
        ListView {
            id: list
            anchors.fill: parent; anchors.margins: 6; clip: true; spacing: 2
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar { id: dirScroll }
            delegate: Rectangle {
                width: Math.max(0, list.width - (dirScroll.visible ? 12 : 0))
                height: 32; radius: theme.itemRadius
                color: dirRowHover.containsMouse ? theme.raised : "transparent"
                readonly property string leafName: modelData.slice(modelData.lastIndexOf("/") + 1)
                Icon {
                    x: 8; width: 18; height: width
                    anchors.verticalCenter: parent.verticalCenter
                    glyph: 16; tint: theme.accent
                }
                Text {
                    x: 32; width: Math.max(0, parent.width - 40)
                    anchors.verticalCenter: parent.verticalCenter
                    text: parent.leafName; textFormat: Text.PlainText
                    color: theme.ink; elide: Text.ElideMiddle
                    font.family: uiFontFamily; font.pixelSize: 14
                }
                MouseArea {
                    id: dirRowHover
                    anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                    onClicked: browser.browse(modelData)
                }
            }
        }
    }
    Column {
        id: permRow
        anchors.bottom: apply.top; anchors.bottomMargin: visible ? 12 : 2
        width: parent.width; spacing: 6
        visible: !browser.remoteCodex
        height: visible ? implicitHeight : 0
        ConnectionChoice {
            id: permChoice
            width: parent.width
            label: "访问权限"
            enabled: browser.sources.length > 0
            model: ["只读", "读写"]
        }
    }
    Item {
        id: apply; anchors.bottom: parent.bottom; width: parent.width; height: 32
        readonly property bool showClear: !browser.remoteCodex && !!browser.currentRemotePath
        Tool {
            visible: apply.showClear
            label: "清除"; selected: true; ink: theme.danger
            onClicked: { browser.remoteWorkspaceCleared(); browser.close() }
        }
        Row {
            anchors.right: parent.right; spacing: theme.rowGap
            Tool { label: "取消"; selected: true; onClicked: browser.close() }
            Tool {
                label: browser.remoteCodex ? "在此目录新建对话" : "确认"
                primary: enabled; selected: !enabled; ink: enabled ? theme.ink : theme.muted
                enabled: !browser.loading && folder.text.charAt(0) === "/" &&
                         (browser.remoteCodex
                          ? (!browser.key || (browser.validSource() && folder.text === browser.verifiedPath))
                          : (browser.validSource() && folder.text === browser.verifiedPath))
                onClicked: {
                    if (!browser.validSource()) return
                    if (browser.remoteCodex) {
                        assistantChat.newChat(folder.text)
                        browser.remoteWorkspaceCleared()
                    } else {
                        browser.remoteWorkspaceSelected(browser.channel, folder.text, permChoice.index + 1)
                    }
                    browser.close()
                }
            }
        }
    }
}
