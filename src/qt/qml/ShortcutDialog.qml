import QtQuick 2.15
import QtQuick.Controls 2.15

Popup {
    id: box
    anchors.centerIn: parent
    width: 430; height: 500; padding: 18
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    background: Rectangle { color: theme.panel; border.color: theme.border; radius: 12 }
    property var draft: []
    property bool customF2
    property int recording: -1
    property string warning: ""
    readonly property var names: ["查找终端", "保存日志", "打开上次保存位置", "清空终端",
                                  "毫秒时间戳", "复制 / 中断", "粘贴", "备用粘贴", "发送选区到 AI"]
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
        const other = draft.indexOf(label)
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
        spacing: 4
        Text { height: 25; text: "终端快捷键"; font.bold: true; color: theme.ink }
        Text {
            width: parent.width; height: 22
            text: box.warning || "点击键位重新录入，退格清除，Esc 取消录入。"
            color: box.warning ? theme.danger : theme.muted
            font.pixelSize: 13
        }
        Repeater {
            model: box.names
            Row {
                width: parent.width
                Text {
                    width: 192; height: 32; verticalAlignment: Text.AlignVCenter
                    text: modelData; color: theme.ink
                }
                Tool {
                    width: 202
                    primary: box.recording === index
                    selected: !primary
                    label: primary ? "请按下快捷键…" : box.draft[index] || "未设置"
                    onClicked: {
                        box.warning = ""
                        box.recording = index
                        capture.forceActiveFocus()
                    }
                }
            }
        }
        Row {
            Text {
                width: 192; height: 32; verticalAlignment: Text.AlignVCenter
                text: "串口 F2"; color: theme.ink
            }
            Tool {
                width: 202
                selected: true
                label: box.customF2 ? "发送 232start" : "原生 F2"
                onClicked: { box.recording = -1; box.warning = ""; box.customF2 = !box.customF2 }
            }
        }
        Rectangle { width: parent.width; height: 1; color: theme.border }
        Row {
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
