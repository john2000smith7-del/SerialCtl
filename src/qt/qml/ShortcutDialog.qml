import QtQuick 2.15
import QtQuick.Controls 2.15

Popup {
    id: box
    anchors.centerIn: parent
    width: 764; height: 506; padding: 14
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    background: Rectangle { color: theme.panel; border.color: theme.border; radius: 12 }
    property var draft: []
    property bool customF2
    property int recording: -1
    property string warning: ""
    readonly property var names: ["查找终端", "保存日志", "打开上次保存位置", "清空终端",
                                  "毫秒时间戳", "复制 / 中断", "粘贴", "备用粘贴", "发送选区到 AI",
                                  "导入命令笔记","全选（编辑区）","执行命令（编辑区）","粘贴（编辑区）",
                                  "剪切（编辑区）","撤销（编辑区）","重做（编辑区）",
                                  "下一窗格","上一窗格","编辑 SFTP 路径","删除 SFTP 项"]
    function reset(defaults) {
        draft = (defaults ? terminalKeys.defaults() : terminalKeys.labels).slice()
        customF2 = defaults || terminalKeys.serialF2
        recording = -1
        warning = ""
    }
    onAboutToShow: reset(false)
    onClosed: root.focusTerminal()
    function record(event) {
        event.accepted = true
        if (event.isAutoRepeat || [Qt.Key_Control,Qt.Key_Shift,Qt.Key_Alt,Qt.Key_Meta].indexOf(event.key) >= 0) return
        if (event.key === Qt.Key_Escape) {
            recording = -1
            warning = ""
            return
        }
        const clear = event.key === Qt.Key_Backspace && !event.modifiers
        const label = clear ? "" : terminalKeys.labelFor(event.key, event.modifiers)
        const other = terminalKeys.conflict(draft,recording,label)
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
        width: parent.width
        spacing: 2
        Text { height: 25; text: "快捷键设置"; font.bold: true; color: theme.ink }
        Text {
            width: parent.width; height: 22
            text: box.warning || "点击键位重新录入，退格清除，Esc 取消录入。"
            color: box.warning ? theme.danger : theme.muted
            font.pixelSize: 13
        }
        Grid {
            columns: 2; columnSpacing: 24; rowSpacing: 3
            Repeater {
                model: [0,9,1,10,2,11,3,12,4,13,5,14,6,15,7,16,8,17,18,19]
                Row {
                    property int action: modelData
                    Text {
                        width: 176; height: 32; verticalAlignment: Text.AlignVCenter
                        text: box.names[parent.action]; color: theme.ink
                    }
                    Tool {
                        width: 180
                        primary: box.recording === parent.action
                        selected: !primary
                        label: primary ? "请按下快捷键…" : box.draft[parent.action] || "未设置"
                        onClicked: {
                            box.warning = ""
                            box.recording = parent.action
                            capture.forceActiveFocus()
                        }
                    }
                }
            }
        }
        Row {
            Text {
                width: 176; height: 32; verticalAlignment: Text.AlignVCenter
                text: "串口 F2"; color: theme.ink
            }
            Tool {
                width: 180
                selected: true
                label: box.customF2 ? "发送 232start" : "原生 F2"
                onClicked: { box.recording = -1; box.warning = ""; box.customF2 = !box.customF2 }
            }
        }
        Rectangle { width: parent.width; height: 1; color: theme.border }
        Row {
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 8
            Tool { width: 126; label: "恢复默认"; onClicked: box.reset(true) }
            Tool { width: 126; label: "取消"; selected: true; onClicked: box.close() }
            Tool {
                width: 126; label: "保存"; primary: enabled
                enabled: box.recording < 0
                onClicked: {
                    if (terminalKeys.apply(box.draft, box.customF2)) box.close()
                    else box.warning = "保存失败，请检查键位或设置文件权限。"
                }
            }
        }
    }
    Item {
        id: capture
        Keys.onPressed: if (box.recording >= 0) box.record(event)
    }
}
