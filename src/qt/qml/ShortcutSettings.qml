import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Item {
    id: box
    signal close()
    implicitHeight: content.implicitHeight
    property var draft: []
    property bool customF2: true
    property int recording: -1
    property string warning: ""

    readonly property var names: [
        "查找终端", "保存日志", "打开上次保存位置", "清空终端",
        "毫秒时间戳", "复制 / 中断", "粘贴", "备用粘贴", "发送选区到 AI",
        "导入命令笔记", "全选（编辑区）", "执行命令（编辑区）", "粘贴（编辑区）",
        "剪切（编辑区）", "撤销（编辑区）", "重做（编辑区）",
        "下一窗格", "上一窗格", "编辑 SFTP 路径", "删除 SFTP 项"
    ]

    readonly property var groups: [
        {
            title: "终端操作",
            items: [
                { action: 0, label: "查找终端", desc: "在当前终端搜索文本" },
                { action: 1, label: "保存日志", desc: "开启或停止持续日志保存" },
                { action: 2, label: "打开上次保存位置", desc: "定位最近日志保存目录" },
                { action: 3, label: "清空终端", desc: "清空当前终端屏幕" },
                { action: 4, label: "毫秒时间戳", desc: "切换行首毫秒时间显示" },
                { action: 5, label: "复制 / 中断", desc: "有选区复制，否则发送 Ctrl+C" },
                { action: 6, label: "粘贴", desc: "向活动终端粘贴剪贴板" },
                { action: 7, label: "备用粘贴", desc: "备用快捷键粘贴文本" },
                { action: 8, label: "发送选区到 AI", desc: "引用选中终端内容至 AI 草稿" },
                { action: -1, label: "串口 F2 行为", desc: "串口会话按下 F2 时触发动作" }
            ]
        },
        {
            title: "命令编辑区",
            items: [
                { action: 9, label: "导入命令笔记", desc: "从本地文件导入命令列表" },
                { action: 11, label: "执行命令", desc: "发送当前行或选中命令" },
                { action: 10, label: "全选", desc: "选中命令编辑区全部内容" },
                { action: 12, label: "粘贴", desc: "向命令编辑区粘贴文本" },
                { action: 13, label: "剪切", desc: "剪切编辑区选中内容" },
                { action: 14, label: "撤销", desc: "撤销编辑区上一步修改" },
                { action: 15, label: "重做", desc: "重做已撤销的修改" }
            ]
        },
        {
            title: "SFTP 文件与窗格导航",
            items: [
                { action: 18, label: "编辑 SFTP 路径", desc: "聚焦并编辑远程路径框" },
                { action: 19, label: "删除 SFTP 项", desc: "删除选中的远程文件或目录" },
                { action: 16, label: "下一窗格", desc: "焦点切换至下一工作窗格" },
                { action: 17, label: "上一窗格", desc: "焦点切换至上一工作窗格" }
            ]
        }
    ]

    function reset(defaults) {
        draft = (defaults ? terminalKeys.defaults() : terminalKeys.labels).slice()
        customF2 = defaults || terminalKeys.serialF2
        recording = -1
        warning = ""
    }
    function saveBindings() {
        if (recording >= 0) return
        if (terminalKeys.apply(draft, customF2)) close()
        else warning = "保存失败，请检查键位或设置文件权限。"
    }
    function record(event) {
        event.accepted = true
        if (event.isAutoRepeat || [Qt.Key_Control, Qt.Key_Shift, Qt.Key_Alt, Qt.Key_Meta].indexOf(event.key) >= 0) return
        if (event.key === Qt.Key_Escape) {
            recording = -1
            warning = ""
            return
        }
        const clear = event.key === Qt.Key_Backspace && !event.modifiers
        const label = clear ? "" : terminalKeys.labelFor(event.key, event.modifiers)
        const other = terminalKeys.conflict(draft, recording, label)
        if (!clear && !label) {
            warning = "该键位不可用，请使用 Ctrl 组合键或功能键。"
            return
        }
        if (!clear && other >= 0 && other !== recording) {
            warning = "已用于“" + names[other] + "”，请换一个键位。"
            return
        }
        const copy = draft.slice()
        copy[recording] = label
        draft = copy
        recording = -1
        warning = ""
    }

    Column {
        id: content
        width: parent.width
        spacing: 12

        RoundedBox {
            width: parent.width
            height: warnText.implicitHeight + 16
            visible: !!box.warning
            color: theme.field
            radius: theme.fieldRadius
            borderWidth: theme.hairline
            borderColor: theme.danger
            Text {
                id: warnText
                x: 12; y: 8; width: parent.width - 24
                text: box.warning; color: theme.danger; font.pixelSize: 13; wrapMode: Text.Wrap
            }
        }

        Repeater {
            model: box.groups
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
                        width: countLabel.implicitWidth + 14; height: 20; radius: 10
                        color: theme.field; borderWidth: theme.hairline; borderColor: theme.border
                        Text {
                            id: countLabel
                            anchors.centerIn: parent
                            text: groupData.items.length + " 项"
                            color: theme.muted; font.family: uiFontFamily; font.pixelSize: 11
                        }
                    }
                }

                RoundedBox {
                    width: parent.width
                    height: itemGrid.implicitHeight + 12
                    color: theme.field
                    radius: theme.cardRadius
                    borderWidth: theme.hairline
                    borderColor: theme.border

                    Grid {
                        id: itemGrid
                        x: 6; y: 6
                        width: parent.width - 12
                        columns: width >= 560 ? 2 : 1
                        columnSpacing: 8
                        rowSpacing: 4
                        readonly property real cellWidth: (width - columnSpacing * (columns - 1)) / columns

                        Repeater {
                            model: groupData.items
                            Rectangle {
                                width: itemGrid.cellWidth
                                height: 46
                                radius: theme.itemRadius
                                color: rowHover.containsMouse ? theme.raised : "transparent"

                                MouseArea {
                                    id: rowHover
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    acceptedButtons: Qt.NoButton
                                }

                                Column {
                                    x: 10
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: parent.width - 154
                                    spacing: 1
                                    Text {
                                        width: parent.width; elide: Text.ElideRight
                                        text: modelData.label
                                        color: theme.ink
                                        font.family: uiFontFamily; font.pixelSize: 13; font.weight: Font.Medium
                                    }
                                    Text {
                                        width: parent.width; elide: Text.ElideRight
                                        text: modelData.desc
                                        color: theme.muted
                                        font.family: uiFontFamily; font.pixelSize: 11
                                    }
                                }

                                Tool {
                                    anchors.right: parent.right; anchors.rightMargin: 8
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 132; height: 28
                                    readonly property bool isF2: modelData.action === -1
                                    readonly property bool isRec: !isF2 && box.recording === modelData.action
                                    primary: isRec
                                    selected: !isRec
                                    label: isF2 ? (box.customF2 ? "发送 232start" : "原生 F2")
                                         : isRec ? "按下快捷键…"
                                         : (box.draft[modelData.action] || "未设置")
                                    hint: isF2 ? "点击切换 F2 行为" : "点击录制快捷键（Backspace 清除，Esc 取消）"
                                    onClicked: {
                                        if (isF2) {
                                            box.recording = -1
                                            box.warning = ""
                                            box.customF2 = !box.customF2
                                        } else {
                                            box.warning = ""
                                            box.recording = modelData.action
                                            capture.forceActiveFocus()
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    Item {
        id: capture
        Keys.onPressed: if (box.recording >= 0) box.record(event)
    }
}
