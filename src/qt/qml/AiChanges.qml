import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Item {
    id: pane
    property int scope: 0 // 0 = 本轮 (当前对话修改), 1 = Git (仓库变更)
    property string folder: ""
    property string localFolder: ""
    property string requested: ""
    property string searchQuery: ""
    property bool wrapLines: false
    property int headerHeight: 89
    property bool summaryExpanded: true
    readonly property bool git: scope === 1
    property var assistantChat: null
    readonly property bool remoteGitMode: git && !!assistantChat && !folder && !localFolder &&
                                          assistantChat.profile.mode === 1 && !assistantChat.profile.provider
    readonly property string effectiveLocalFolder: folder || localFolder ||
        (assistantChat && assistantChat.profile.mode === 2 ? (assistantChat.directory || assistantChat.profile.cwd || "") : "")
    readonly property int chatChangeCount: assistantChat ? assistantChat.changes.length : 0
    readonly property bool gitBusy: remoteGitMode ? (!!assistantChat && assistantChat.remoteGitBusy) : gitChanges.busy
    readonly property string gitNotice: remoteGitMode ? (assistantChat ? assistantChat.remoteGitNotice : "") : gitChanges.notice
    readonly property string gitPreview: remoteGitMode ? (assistantChat ? assistantChat.remoteGitPreview : "") : gitChanges.preview
    property var entries: git ? (remoteGitMode ? (assistantChat ? assistantChat.remoteGitEntries : []) : gitChanges.entries)
                              : (assistantChat ? assistantChat.changes : [])
    property int selected: 0
    readonly property var current: entries.length > 0 && selected >= 0 && selected < entries.length ? entries[selected] : null
    property var parsedLines: []
    property var expandedHunks: ({})
    property var searchMatches: []
    property int activeMatch: 0
    property int maxLineChars: 40
    property int totalAdded: 0
    property int totalRemoved: 0

    function toggleHunk(hunkKey) {
        if (!hunkKey) return
        const next = Object.assign({}, expandedHunks)
        next[hunkKey] = !next[hunkKey]
        expandedHunks = next
        rebuildDiff()
    }

    function shortActionTag(key) {
        return ({create:"新增", edit:"编辑", move:"移动", delete:"删除"})[key] || "修改"
    }
    function splitPath(fullPath) {
        const clean = (fullPath || "").replace(/\\/g, "/")
        const idx = clean.lastIndexOf("/")
        if (idx < 0) return { file: clean, dir: "" }
        return { file: clean.slice(idx + 1), dir: clean.slice(0, idx) }
    }
    function formatFileItem(item) {
        const parts = splitPath(item.path || "")
        let label = shortActionTag(item.action) + " " + (parts.file || item.path || "")
        const add = item.addedLines || 0
        const rem = item.removedLines || 0
        if (add > 0 || rem > 0) label += " (+" + add + " / -" + rem + ")"
        if (parts.dir) label += " · " + parts.dir
        if (pane.git && item.source) label += " · " + item.source
        return label
    }
    function emptyFileLabel() {
        if (pane.git) {
            if (!pane.remoteGitMode && !pane.effectiveLocalFolder) return "请先选择本地工作区"
            if (pane.gitBusy) return "正在读取 Git 状态…"
            return pane.gitNotice || "Git 工作区干净"
        }
        return "暂无修改的文件"
    }
    function rebuildFileCombo() {
        const items = []
        let addSum = 0, remSum = 0
        if (!entries || !entries.length) {
            items.push(emptyFileLabel())
            fileChoice.model = items
            fileChoice.index = 0
            totalAdded = 0
            totalRemoved = 0
            return
        }
        for (let i = 0; i < entries.length; ++i) {
            items.push(formatFileItem(entries[i]))
            addSum += entries[i].addedLines || 0
            remSum += entries[i].removedLines || 0
        }
        totalAdded = addSum
        totalRemoved = remSum
        fileChoice.model = items
        if (selected < 0 || selected >= entries.length) selected = 0
        fileChoice.index = selected
    }
    function rebuildDiff() {
        const rec = (pane.entries && pane.selected >= 0 && pane.selected < pane.entries.length)
            ? pane.entries[pane.selected]
            : pane.current
        if (!rec) {
            parsedLines = []
            maxLineChars = 40
            searchMatches = []
            activeMatch = 0
            return
        }
        let body = ""
        if (pane.git) {
            if (pane.gitBusy && !rec.diff) body = ""
            else body = rec.diff || rec.detail || ""
        } else {
            body = rec.diff || rec.detail || ""
        }
        if (!body) {
            parsedLines = []
            maxLineChars = 40
            searchMatches = []
            activeMatch = 0
            return
        }
        const raw = body.replace(/\r\n/g, "\n").replace(/\r/g, "\n").split("\n")
        if (raw.length > 1 && raw[raw.length - 1] === "") raw.pop()
        const fullRaw = (typeof rec.fullText === "string" && rec.fullText.length > 0)
            ? rec.fullText.replace(/\r\n/g, "\n").replace(/\r/g, "\n").split("\n")
            : []
        if (fullRaw.length > 1 && fullRaw[fullRaw.length - 1] === "") fullRaw.pop()
        const out = []
        const codeBuffer = []
        const codeRowMap = []
        let oldNum = 0, newNum = 0, prevNewEnd = 0, hunkIdx = 0, inHunk = false, longest = 40
        function emitExpandedRange(fromLine, toLine) {
            const lo = Math.max(1, fromLine)
            const hi = Math.min(fullRaw.length, toLine)
            for (let ln = lo; ln <= hi; ++ln) {
                const code = (fullRaw[ln - 1] || "").replace(/\t/g, "    ")
                if (code.length > longest) longest = code.length
                codeRowMap.push(out.length)
                codeBuffer.push(code)
                out.push({ kind: "expanded", num: String(ln), prefix: " ", code: code, text: code, html: "", expandable: false, expanded: false, hunkKey: "" })
            }
        }
        for (let i = 0; i < raw.length; ++i) {
            const expanded = raw[i].replace(/\t/g, "    ")
            if (expanded.length > longest) longest = expanded.length
            const hunk = /^@@ -(\d+)(?:,\d+)? \+(\d+)(?:,\d+)? @@(.*)/.exec(expanded)
            if (hunk) {
                oldNum = parseInt(hunk[1], 10)
                newNum = parseInt(hunk[2], 10)
                inHunk = true
                const tail = (hunk[3] || "").trim()
                const baseLabel = tail ? ("第 " + newNum + " 行 · " + tail) : ("第 " + newNum + " 行 · " + expanded)
                const gapStart = prevNewEnd + 1
                const gapEnd = newNum - 1
                const hiddenCount = (fullRaw.length > 0 && newNum > 0)
                    ? Math.max(0, Math.min(fullRaw.length, gapEnd) - gapStart + 1) : 0
                const hKey = "h_" + (hunkIdx++)
                if (hiddenCount > 0) {
                    const isExp = !!(pane.expandedHunks && pane.expandedHunks[hKey])
                    if (isExp) {
                        out.push({ kind: "hunk", num: "", prefix: "", code: "收起第 " + gapStart + "-" + Math.min(fullRaw.length, gapEnd) + " 行（共 " + hiddenCount + " 行 · 双击收起）", text: expanded, html: "", expandable: true, expanded: true, hunkKey: hKey })
                        emitExpandedRange(gapStart, gapEnd)
                    } else {
                        out.push({ kind: "hunk", num: "", prefix: "", code: baseLabel + " · 双击展开上方 " + hiddenCount + " 行", text: expanded, html: "", expandable: true, expanded: false, hunkKey: hKey })
                    }
                } else {
                    out.push({ kind: "hunk", num: "", prefix: "", code: baseLabel, text: expanded, html: "", expandable: false, expanded: false, hunkKey: "" })
                }
            } else if (expanded.indexOf("diff --git ") === 0 || expanded.indexOf("index ") === 0 ||
                       expanded.indexOf("--- ") === 0 || expanded.indexOf("+++ ") === 0) {
                continue
            } else if (inHunk && expanded.length > 0 && expanded[0] === "+") {
                const code = expanded.slice(1)
                const curN = newNum++
                if (curN > prevNewEnd) prevNewEnd = curN
                codeRowMap.push(out.length)
                codeBuffer.push(code)
                out.push({ kind: "added", num: String(curN), prefix: "+", code: code, text: code, html: "", expandable: false, expanded: false, hunkKey: "" })
            } else if (inHunk && expanded.length > 0 && expanded[0] === "-") {
                const code = expanded.slice(1)
                codeRowMap.push(out.length)
                codeBuffer.push(code)
                out.push({ kind: "removed", num: String(oldNum++), prefix: "-", code: code, text: code, html: "", expandable: false, expanded: false, hunkKey: "" })
            } else if (inHunk) {
                const n = newNum > 0 ? String(newNum) : (oldNum > 0 ? String(oldNum) : "")
                if (oldNum > 0) oldNum++
                if (newNum > 0) {
                    if (newNum > prevNewEnd) prevNewEnd = newNum
                    newNum++
                }
                const code = (expanded.length > 0 && expanded[0] === " ") ? expanded.slice(1) : expanded
                codeRowMap.push(out.length)
                codeBuffer.push(code)
                out.push({ kind: "context", num: n, prefix: " ", code: code, text: code, html: "", expandable: false, expanded: false, hunkKey: "" })
            } else if (expanded.length > 0 && expanded[0] === "+" && expanded.indexOf("+++") !== 0) {
                const code = expanded.slice(1)
                codeRowMap.push(out.length)
                codeBuffer.push(code)
                out.push({ kind: "added", num: "", prefix: "+", code: code, text: code, html: "", expandable: false, expanded: false, hunkKey: "" })
            } else if (expanded.length > 0 && expanded[0] === "-" && expanded.indexOf("---") !== 0) {
                const code = expanded.slice(1)
                codeRowMap.push(out.length)
                codeBuffer.push(code)
                out.push({ kind: "removed", num: "", prefix: "-", code: code, text: code, html: "", expandable: false, expanded: false, hunkKey: "" })
            } else {
                codeRowMap.push(out.length)
                codeBuffer.push(expanded)
                out.push({ kind: "plain", num: String(i + 1), prefix: "", code: expanded, text: expanded, html: "", expandable: false, expanded: false, hunkKey: "" })
            }
        }
        if (fullRaw.length > 0 && prevNewEnd > 0 && prevNewEnd < fullRaw.length) {
            const tailStart = prevNewEnd + 1
            const tailEnd = fullRaw.length
            const tailCount = tailEnd - tailStart + 1
            const tailKey = "h_tail"
            const tailExp = !!(pane.expandedHunks && pane.expandedHunks[tailKey])
            if (tailExp) {
                emitExpandedRange(tailStart, tailEnd)
                out.push({ kind: "hunk", num: "", prefix: "", code: "收起下方 " + tailCount + " 行（第 " + tailStart + "-" + tailEnd + " 行 · 双击收起）", text: "", html: "", expandable: true, expanded: true, hunkKey: tailKey })
            } else {
                out.push({ kind: "hunk", num: "", prefix: "", code: "第 " + tailStart + "-" + tailEnd + " 行 · 双击展开下方 " + tailCount + " 行", text: "", html: "", expandable: true, expanded: false, hunkKey: tailKey })
            }
        }
        const q = pane.searchQuery.toLowerCase()
        const hits = []
        if (q.length > 0) {
            for (let r = 0; r < out.length; ++r) {
                const hay = out[r].text.toLowerCase()
                let pos = 0
                while ((pos = hay.indexOf(q, pos)) >= 0) {
                    hits.push({ row: r, start: pos, len: q.length })
                    pos += q.length
                }
            }
        }
        searchMatches = hits
        if (activeMatch >= hits.length) activeMatch = 0

        const act = hits.length > 0 ? hits[activeMatch] : null
        let activeCodeIdx = -1
        let activeCodeCol = -1
        if (act) {
            for (let k = 0; k < codeRowMap.length; ++k) {
                if (codeRowMap[k] === act.row) {
                    activeCodeIdx = k
                    activeCodeCol = act.start
                    break
                }
            }
        }
        const lang = aiMarkdown.languageForPath(rec.path || "")
        const highlighted = codeBuffer.length
            ? aiMarkdown.highlightLines(codeBuffer, lang, theme.dark, theme.christmas, pane.searchQuery, activeCodeIdx, activeCodeCol)
            : []
        for (let k = 0; k < codeRowMap.length; ++k) {
            out[codeRowMap[k]].html = highlighted[k] || ""
        }
        maxLineChars = longest
        parsedLines = out
        if (hits.length > 0 && pane.searchQuery.length > 0)
            diffList.positionViewAtIndex(hits[activeMatch].row, ListView.Center)
    }
    function stepSearch(delta) {
        if (!searchMatches.length) return
        activeMatch = (activeMatch + delta + searchMatches.length) % searchMatches.length
        rebuildDiff()
        diffList.positionViewAtIndex(searchMatches[activeMatch].row, ListView.Center)
    }
    function refresh(id) {
        if (!git) {
            requested = ""
            gitChanges.clear()
            return
        }
        requested = id || ""
        if (remoteGitMode) {
            gitChanges.clear()
            if (assistantChat && assistantChat.connected)
                assistantChat.refreshRemoteGit(requested)
        } else if (effectiveLocalFolder) {
            gitChanges.query(effectiveLocalFolder, false, requested)
        } else {
            gitChanges.clear()
        }
    }
    function changeScope(index) {
        if (scope === index) return
        selected = 0
        requested = ""
        expandedHunks = ({})
        scope = index
        modeChoice.index = scope
        refresh("")
        rebuildFileCombo()
        rebuildDiff()
    }
    function ensureGitPreview() {
        if (!pane.git || pane.gitBusy || !pane.current) return
        const id = pane.current.id || ""
        if (id && !pane.current.diff && pane.gitPreview !== id && pane.requested !== id) {
            pane.refresh(id)
        }
    }
    onVisibleChanged: {
        if (!visible) diffSearchBar.dismiss()
        else if (git) refresh(current ? (current.id || "") : "")
    }
    onAssistantChatChanged: {
        if (!git) {
            selected = 0
            rebuildFileCombo()
            rebuildDiff()
        } else if (visible) {
            refresh("")
        }
    }
    onLocalFolderChanged: if (git && visible) refresh("")
    onEntriesChanged: {
        expandedHunks = ({})
        if (!git) selected = 0
        else if (selected >= entries.length) selected = 0
        rebuildFileCombo()
        rebuildDiff()
        if (git) Qt.callLater(ensureGitPreview)
    }
    onCurrentChanged: {
        expandedHunks = ({})
        rebuildDiff()
    }
    onSelectedChanged: {
        expandedHunks = ({})
        if (fileChoice.index !== selected && entries.length > 0) fileChoice.index = selected
        rebuildDiff()
        if (git) Qt.callLater(ensureGitPreview)
    }
    onSearchQueryChanged: { activeMatch = 0; rebuildDiff() }
    onChatChangeCountChanged: if (!git) rebuildFileCombo()
    onGitBusyChanged: if (git) rebuildFileCombo()
    onGitNoticeChanged: if (git) rebuildFileCombo()
    Component.onCompleted: {
        rebuildFileCombo()
        rebuildDiff()
    }

    Connections {
        target: theme
        function onModeChanged() { pane.rebuildDiff() }
    }
    Connections {
        target: assistantChat
        function onRemoteGitUpdated() {
            if (!pane.git || !pane.remoteGitMode) return
            if (pane.requested && !pane.gitBusy) {
                for (let i = 0; i < pane.entries.length; ++i) {
                    if (pane.entries[i].id === pane.requested) {
                        pane.selected = i
                        break
                    }
                }
            }
            pane.rebuildFileCombo()
            pane.rebuildDiff()
            if (!pane.gitBusy) Qt.callLater(pane.ensureGitPreview)
        }
        function onChanged() {
            if (pane.git && pane.visible && pane.remoteGitMode && assistantChat && assistantChat.connected && !assistantChat.busy)
                pane.refresh(pane.current ? (pane.current.id || "") : "")
        }
    }
    Connections {
        target: gitChanges
        function onUpdated() {
            if (!pane.git || pane.remoteGitMode) return
            if (pane.requested && !gitChanges.busy) {
                for (let i = 0; i < gitChanges.entries.length; ++i) {
                    if (gitChanges.entries[i].id === pane.requested) {
                        pane.selected = i
                        break
                    }
                }
            }
            pane.rebuildFileCombo()
            pane.rebuildDiff()
            if (!gitChanges.busy) Qt.callLater(pane.ensureGitPreview)
        }
    }

    FontMetrics { id: codeMetrics; font.family: monoFontFamily; font.pixelSize: 13 }

    // Ctrl+F floating search adapter (matching main terminal)
    QtObject {
        id: diffSearchAdapter
        readonly property string searchCount: pane.searchQuery.length > 0
            ? (pane.searchMatches.length > 0 ? ((pane.activeMatch + 1) + "/" + pane.searchMatches.length) : "0/0")
            : ""
        function findText(text) { pane.searchQuery = text }
        function stepSearch(delta) { pane.stepSearch(delta) }
    }
    Shortcut {
        sequence: "Ctrl+F"
        enabled: pane.visible
        onActivated: diffSearchBar.openFor(diffSearchAdapter)
    }

    // Row 2 toolbar: clean 2-option scope selector (本轮 / Git) + full-width file selector (+ refresh in Git mode)
    Item {
        id: toolbarRow
        x: 8; y: 51; width: Math.max(120, parent.width - 16); height: 32
        readonly property int gap: 6
        readonly property int modeW: Math.max(82, Math.min(104, Math.floor(width * 0.28)))
        readonly property int extraRight: pane.git ? 34 : 0
        readonly property int fileW: Math.max(60, width - modeW - gap - extraRight)

        ConnectionChoice {
            id: modeChoice
            x: 0; y: 0; width: toolbarRow.modeW
            showLabel: false; label: "查看范围"
            popupMinWidth: 112
            model: [
                "本轮 (" + pane.chatChangeCount + ")",
                "Git"
            ]
            onModelChanged: index = pane.scope
            Component.onCompleted: index = pane.scope
            input.height: 32
            input.font.pixelSize: 13
            input.leftPadding: 8
            input.rightPadding: 24
            input.onActivated: pane.changeScope(index)
        }
        ConnectionChoice {
            id: fileChoice
            x: modeChoice.width + toolbarRow.gap; y: 0; width: toolbarRow.fileW
            showLabel: false; label: "修改的文件"
            popupMinWidth: Math.min(320, Math.max(width, toolbarRow.width - x))
            enabled: pane.entries.length > 0
            input.height: 32
            input.font.pixelSize: 13
            input.leftPadding: 8
            input.rightPadding: 24
            input.onActivated: {
                if (index >= 0 && index < pane.entries.length) {
                    pane.selected = index
                    if (pane.git && pane.entries[index].id && pane.gitPreview !== pane.entries[index].id) {
                        pane.refresh(pane.entries[index].id)
                    }
                }
            }
        }
        Tool {
            visible: pane.git
            anchors.right: parent.right; y: 2
            width: 28; height: 28; glyph: 32; iconSize: 14
            hint: "刷新 Git 状态"
            enabled: !pane.gitBusy && (pane.remoteGitMode ? (!!assistantChat && assistantChat.connected) : !!pane.effectiveLocalFolder)
            opacity: enabled ? 1 : 0.45
            onClicked: pane.refresh(pane.current ? (pane.current.id || "") : "")
        }
    }

    // Bottom bordered main card with harmonized codeSurface & Antigravity-style review layout
    RoundedBox {
        id: viewerCard
        x: 0; y: pane.headerHeight + 8
        width: parent.width; height: Math.max(48, parent.height - y)
        radius: theme.cardRadius
        color: theme.codeSurface
        borderWidth: theme.hairline; borderColor: theme.border
        clip: true

        // Compact Git directory bar (shown in Git mode when local directory can be picked/changed)
        Rectangle {
            id: gitStrip
            visible: pane.git && !pane.remoteGitMode
            x: 1; y: 1; width: parent.width - 2; height: visible ? 34 : 0
            color: theme.dark ? theme.panel : theme.raised
            Text {
                anchors.left: parent.left; anchors.leftMargin: 10
                anchors.right: gitActions.left; anchors.rightMargin: 6
                anchors.verticalCenter: parent.verticalCenter
                text: pane.effectiveLocalFolder || "未选择本地 Git 目录"
                color: pane.effectiveLocalFolder ? theme.ink : theme.muted
                font.family: uiFontFamily; font.pixelSize: 12
                elide: Text.ElideMiddle; textFormat: Text.PlainText
            }
            Row {
                id: gitActions
                anchors.right: parent.right; anchors.rightMargin: 6
                anchors.verticalCenter: parent.verticalCenter
                spacing: 2
                Tool {
                    width: 26; height: 26; glyph: 16; iconSize: 14; hint: "选择本地 Git 目录"
                    onClicked: {
                        const path = sftpDialogs.gitDirectory()
                        if (path) { pane.folder = path; pane.refresh("") }
                    }
                }
                Tool {
                    width: 26; height: 26; glyph: 29; iconSize: 14; hint: "清除目录"
                    enabled: !!pane.folder; opacity: enabled ? 1 : 0.45
                    onClicked: { pane.folder = ""; pane.requested = ""; pane.refresh("") }
                }
            }
            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: theme.border }
        }

        // Antigravity-style collapsible file changes overview list ("N 个文件修改 +X -Y")
        Item {
            id: summarySection
            visible: pane.entries.length > 0
            x: 1; y: (gitStrip.visible ? gitStrip.height : 0) + 1
            width: parent.width - 2
            readonly property int listH: pane.summaryExpanded ? Math.min(pane.entries.length * 28 + 6, 124) : 0
            height: visible ? (30 + listH) : 0

            Rectangle {
                id: summaryHeader
                width: parent.width; height: 30
                color: theme.dark ? "#20222a" : theme.christmas ? "#ebe4d5" : "#eaedf3"
                Row {
                    anchors.left: parent.left; anchors.leftMargin: 10
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 8
                    Text {
                        text: pane.entries.length + " 个文件修改"
                        color: theme.ink
                        font.family: uiFontFamily; font.pixelSize: 12; font.weight: Font.DemiBold
                        textFormat: Text.PlainText
                    }
                    Text {
                        visible: pane.totalAdded > 0
                        text: "+" + pane.totalAdded
                        color: theme.dark ? "#56d684" : "#16803d"
                        font.family: monoFontFamily; font.pixelSize: 12; font.weight: Font.DemiBold
                    }
                    Text {
                        visible: pane.totalRemoved > 0
                        text: "-" + pane.totalRemoved
                        color: theme.danger
                        font.family: monoFontFamily; font.pixelSize: 12; font.weight: Font.DemiBold
                    }
                }
                Icon {
                    anchors.right: parent.right; anchors.rightMargin: 10
                    anchors.verticalCenter: parent.verticalCenter
                    width: 14; height: 14
                    glyph: pane.summaryExpanded ? 18 : 12
                    tint: theme.muted
                }
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: pane.summaryExpanded = !pane.summaryExpanded
                }
                Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: theme.border }
            }

            Rectangle {
                visible: pane.summaryExpanded
                y: 30; width: parent.width; height: summarySection.listH
                color: theme.dark ? "#1b1d23" : theme.christmas ? "#f6f1e6" : "#f7f8fa"
                ListView {
                    id: summaryList
                    anchors.fill: parent; anchors.topMargin: 3; anchors.bottomMargin: 3
                    clip: true; boundsBehavior: Flickable.StopAtBounds
                    model: pane.entries
                    ScrollBar.vertical: AppScrollBar {}
                    delegate: Item {
                        width: summaryList.width; height: 28
                        readonly property bool chosen: index === pane.selected
                        readonly property var parts: pane.splitPath(modelData.path || "")
                        readonly property var badge: aiMarkdown.fileBadge(modelData.path || "", theme.dark)
                        readonly property int addN: modelData.addedLines || 0
                        readonly property int remN: modelData.removedLines || 0
                        Rectangle {
                            anchors.fill: parent; anchors.leftMargin: 4; anchors.rightMargin: 4
                            radius: theme.itemRadius
                            color: chosen ? (theme.dark ? "#2b3040" : theme.raised)
                                 : rowHover.containsMouse ? (theme.dark ? "#232630" : theme.window) : "transparent"
                        }
                        Row {
                            anchors.left: parent.left; anchors.leftMargin: 12
                            anchors.right: rowStats.left; anchors.rightMargin: 8
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 7; clip: true
                            Text {
                                width: 26
                                horizontalAlignment: Text.AlignHCenter
                                text: badge.label || "FILE"
                                color: badge.color || theme.muted
                                font.family: monoFontFamily; font.pixelSize: 11; font.weight: Font.Bold
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            Text {
                                text: parts.file || modelData.path || ""
                                color: theme.ink
                                font.family: uiFontFamily; font.pixelSize: 12; font.weight: chosen ? Font.DemiBold : Font.Normal
                                textFormat: Text.PlainText
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            Text {
                                visible: parts.dir.length > 0
                                width: Math.max(0, parent.width - x)
                                text: parts.dir
                                color: theme.muted
                                font.family: uiFontFamily; font.pixelSize: 11
                                elide: Text.ElideMiddle; textFormat: Text.PlainText
                                anchors.verticalCenter: parent.verticalCenter
                            }
                        }
                        Row {
                            id: rowStats
                            anchors.right: parent.right; anchors.rightMargin: 12
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 6
                            Text {
                                visible: addN > 0 || modelData.action === "create"
                                text: "+" + addN
                                color: theme.dark ? "#56d684" : "#16803d"
                                font.family: monoFontFamily; font.pixelSize: 12
                            }
                            Text {
                                visible: remN > 0 || modelData.action === "delete"
                                text: "-" + remN
                                color: theme.danger
                                font.family: monoFontFamily; font.pixelSize: 12
                            }
                        }
                        MouseArea {
                            id: rowHover
                            anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                pane.selected = index
                                if (pane.git && modelData.id && pane.gitPreview !== modelData.id)
                                    pane.refresh(modelData.id)
                            }
                        }
                    }
                }
                Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: theme.border }
            }
        }

        // Sticky active file header bar
        Rectangle {
            id: fileHeader
            visible: !!pane.current
            x: 1; y: (gitStrip.visible ? gitStrip.height : 0) + (summarySection.visible ? summarySection.height : 0) + 1
            width: parent.width - 2; height: visible ? 30 : 0
            color: theme.dark ? theme.panel : theme.raised
            readonly property var parts: pane.splitPath(pane.current ? pane.current.path : "")
            readonly property var badge: aiMarkdown.fileBadge(pane.current ? (pane.current.path || "") : "", theme.dark)
            readonly property int addCount: pane.current ? (pane.current.addedLines || 0) : 0
            readonly property int remCount: pane.current ? (pane.current.removedLines || 0) : 0

            Row {
                anchors.left: parent.left; anchors.leftMargin: 10
                anchors.right: headerRight.left; anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                spacing: 6
                clip: true
                Text {
                    text: fileHeader.badge.label || ""
                    color: fileHeader.badge.color || theme.muted
                    font.family: monoFontFamily; font.pixelSize: 11; font.weight: Font.Bold
                    anchors.verticalCenter: parent.verticalCenter
                }
                Text {
                    text: fileHeader.parts.file || ""
                    color: theme.ink
                    font.family: uiFontFamily; font.pixelSize: 13; font.weight: Font.DemiBold
                    textFormat: Text.PlainText
                    anchors.verticalCenter: parent.verticalCenter
                }
                Text {
                    visible: fileHeader.parts.dir.length > 0
                    width: Math.max(0, parent.width - x)
                    text: fileHeader.parts.dir
                    color: theme.muted
                    font.family: uiFontFamily; font.pixelSize: 12
                    elide: Text.ElideMiddle; textFormat: Text.PlainText
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
            Row {
                id: headerRight
                anchors.right: parent.right; anchors.rightMargin: 6
                anchors.verticalCenter: parent.verticalCenter
                spacing: 6
                Text {
                    visible: fileHeader.addCount > 0 || (fileHeader.remCount === 0 && !!pane.current && pane.current.action === "create")
                    text: "+" + fileHeader.addCount
                    color: theme.dark ? "#56d684" : "#16803d"
                    font.family: monoFontFamily; font.pixelSize: 12; font.weight: Font.DemiBold
                    anchors.verticalCenter: parent.verticalCenter
                }
                Text {
                    visible: fileHeader.remCount > 0 || (fileHeader.addCount === 0 && !!pane.current && pane.current.action === "delete")
                    text: "-" + fileHeader.remCount
                    color: theme.danger
                    font.family: monoFontFamily; font.pixelSize: 12; font.weight: Font.DemiBold
                    anchors.verticalCenter: parent.verticalCenter
                }
                Text {
                    visible: !!pane.current && !!pane.current.truncated
                    text: "已截断"
                    color: theme.muted
                    font.family: uiFontFamily; font.pixelSize: 11
                    anchors.verticalCenter: parent.verticalCenter
                }
                Tool {
                    width: 24; height: 24; glyph: 4; iconSize: 13; hint: "复制当前文件差异"
                    onClicked: {
                        if (!pane.current) return
                        const payload = pane.current.diff || pane.current.detail || ""
                        if (!payload) return
                        aiMarkdown.copyToClipboard(payload)
                        statusPopup.show("已复制修改内容")
                    }
                }
            }
            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: theme.border }
        }

        // Empty / loading / no-diff message
        Text {
            readonly property string msg: pane.current
                ? (pane.git && pane.gitBusy && !pane.parsedLines.length ? "正在读取 Git 补丁…"
                   : (!pane.parsedLines.length ? "该操作无文本 Diff 预览" : ""))
                : (pane.git
                   ? (!pane.remoteGitMode && !pane.effectiveLocalFolder ? "未选择本地 Git 目录"
                      : pane.gitBusy ? "正在读取 Git 状态…" : (pane.gitNotice || "Git 工作区干净"))
                   : "暂无修改的文件")
            visible: msg.length > 0
            anchors.centerIn: parent
            anchors.verticalCenterOffset: ((gitStrip.visible ? gitStrip.height : 0) + (summarySection.visible ? summarySection.height : 0) + (fileHeader.visible ? fileHeader.height : 0)) / 2
            width: Math.max(80, parent.width - 24)
            horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
            text: msg; textFormat: Text.PlainText
            font.family: uiFontFamily; font.pixelSize: 13; color: theme.muted
        }

        // Antigravity-style Syntax-Highlighted Diff Viewer
        ListView {
            id: diffList
            visible: !!pane.current && pane.parsedLines.length > 0
            x: 1
            y: (gitStrip.visible ? gitStrip.height : 0) + (summarySection.visible ? summarySection.height : 0) + (fileHeader.visible ? fileHeader.height : 0) + 1
            width: parent.width - 2
            height: Math.max(0, parent.height - y - 1)
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            flickableDirection: pane.wrapLines ? Flickable.VerticalFlick : Flickable.HorizontalAndVerticalFlick
            readonly property int gutterW: Math.max(46, Math.ceil(Math.max(3, String(pane.parsedLines.length).length) * codeMetrics.averageCharacterWidth) + 22)
            contentWidth: pane.wrapLines
                ? width
                : Math.max(width, gutterW + Math.ceil(pane.maxLineChars * Math.max(7.2, codeMetrics.averageCharacterWidth)) + 40)
            model: pane.parsedLines
            topMargin: 4
            bottomMargin: pane.wrapLines ? 4 : 14
            ScrollBar.vertical: AppScrollBar {}
            ScrollBar.horizontal: AppScrollBar {
                policy: !pane.wrapLines && diffList.contentWidth > diffList.width + 4 ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
            }
            MouseArea {
                anchors.fill: parent
                acceptedButtons: Qt.NoButton
                onWheel: {
                    if (!pane.wrapLines && ((wheel.modifiers & Qt.ShiftModifier) || wheel.angleDelta.x !== 0)) {
                        const delta = wheel.angleDelta.x !== 0 ? wheel.angleDelta.x : wheel.angleDelta.y
                        const maxX = Math.max(0, diffList.contentWidth - diffList.width)
                        diffList.contentX = Math.max(0, Math.min(maxX, diffList.contentX - delta * 0.6))
                        wheel.accepted = true
                    } else {
                        wheel.accepted = false
                    }
                }
            }
            delegate: Item {
                id: rowItem
                readonly property bool isAdd: modelData.kind === "added"
                readonly property bool isRem: modelData.kind === "removed"
                readonly property bool isHunk: modelData.kind === "hunk"
                readonly property bool isExp: modelData.kind === "expanded"
                width: pane.wrapLines ? diffList.width : diffList.contentWidth
                height: isHunk ? 28 : Math.max(20, codeText.implicitHeight + 4)

                Item {
                    visible: rowItem.isHunk
                    anchors.fill: parent
                    Rectangle { anchors.verticalCenter: parent.verticalCenter; width: parent.width; height: 1; color: theme.border }
                    RoundedBox {
                        id: hunkPill
                        readonly property bool canExpand: !!modelData.expandable
                        x: (pane.wrapLines ? 0 : Math.max(0, diffList.contentX)) + 12
                        anchors.verticalCenter: parent.verticalCenter
                        width: Math.min(diffList.width - 24, hunkLabel.implicitWidth + 20)
                        height: 22; radius: 11
                        color: canExpand && hunkHover.containsMouse
                             ? (theme.dark ? "#303647" : theme.christmas ? "#ddd3c0" : "#d8e0ef")
                             : (theme.dark ? "#252936" : theme.christmas ? "#e7dfd0" : "#e5e9f2")
                        borderWidth: theme.hairline
                        borderColor: canExpand && hunkHover.containsMouse ? theme.borderHover : theme.border
                        Text {
                            id: hunkLabel
                            anchors.centerIn: parent
                            width: Math.min(implicitWidth, parent.width - 14)
                            elide: Text.ElideRight; textFormat: Text.PlainText
                            text: modelData.code || modelData.text || ""
                            color: hunkPill.canExpand ? theme.ink : theme.muted
                            font.family: monoFontFamily; font.pixelSize: 11
                        }
                        MouseArea {
                            id: hunkHover
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: hunkPill.canExpand ? Qt.PointingHandCursor : Qt.ArrowCursor
                            onDoubleClicked: if (hunkPill.canExpand) pane.toggleHunk(modelData.hunkKey)
                        }
                        AppToolTip {
                            visible: hunkPill.canExpand && hunkHover.containsMouse
                            delay: 450
                            text: modelData.expanded ? "双击收起展开的上下文" : "双击展开隐藏的代码上下文"
                        }
                    }
                }

                Rectangle {
                    visible: !rowItem.isHunk
                    anchors.fill: parent
                    color: rowItem.isAdd ? (theme.dark ? "#153624" : "#dff5e6")
                         : rowItem.isRem ? (theme.dark ? "#3f1a1d" : "#fbe3e3")
                         : rowItem.isExp ? (theme.dark ? "#1d2028" : theme.christmas ? "#efe8da" : "#eef0f5")
                         : "transparent"
                }

                TextEdit {
                    id: codeText
                    visible: !rowItem.isHunk
                    x: diffList.gutterW + 10
                    y: 2
                    width: pane.wrapLines ? Math.max(40, diffList.width - diffList.gutterW - 22) : Math.max(40, rowItem.width - x - 12)
                    readOnly: true
                    selectByMouse: true
                    wrapMode: pane.wrapLines ? TextEdit.WrapAnywhere : TextEdit.NoWrap
                    textFormat: (modelData.html && modelData.html.length > 0) ? TextEdit.RichText : TextEdit.PlainText
                    text: (modelData.html && modelData.html.length > 0) ? modelData.html : (modelData.code || "")
                    font.family: monoFontFamily
                    font.pixelSize: 13
                    selectionColor: theme.accent
                    selectedTextColor: "white"
                    color: theme.ink
                }

                Rectangle {
                    visible: !rowItem.isHunk
                    z: 2
                    x: pane.wrapLines ? 0 : Math.max(0, diffList.contentX)
                    width: diffList.gutterW
                    height: parent.height
                    color: rowItem.isAdd ? (theme.dark ? "#1b452e" : "#c7ecd2")
                         : rowItem.isRem ? (theme.dark ? "#4f2023" : "#f5caca")
                         : theme.codeSurface
                    Rectangle {
                        visible: rowItem.isAdd || rowItem.isRem
                        anchors.left: parent.left
                        width: 3; height: parent.height
                        color: rowItem.isAdd ? (theme.dark ? "#3fb950" : "#16803d") : theme.danger
                    }
                    Text {
                        anchors.right: signText.left; anchors.rightMargin: 4
                        y: 2
                        text: modelData.num || ""
                        font.family: monoFontFamily; font.pixelSize: 12
                        color: rowItem.isAdd ? (theme.dark ? "#76eb9c" : "#15803d")
                             : rowItem.isRem ? (theme.dark ? "#ff827e" : "#b91c1c")
                             : theme.muted
                    }
                    Text {
                        id: signText
                        anchors.right: parent.right; anchors.rightMargin: 5
                        y: 2
                        width: 9; horizontalAlignment: Text.AlignHCenter
                        text: modelData.prefix || ""
                        font.family: monoFontFamily; font.pixelSize: 12; font.weight: Font.Bold
                        color: rowItem.isAdd ? (theme.dark ? "#56d684" : "#16803d")
                             : rowItem.isRem ? theme.danger
                             : "transparent"
                    }
                    Rectangle {
                        anchors.right: parent.right
                        width: 1; height: parent.height
                        color: theme.border
                    }
                }
            }
        }

        // Draggable Ctrl+F search bar matching main terminal
        TerminalSearchBar {
            id: diffSearchBar
            z: 20
            placeholder: "查找修改内容"
        }
    }
}
