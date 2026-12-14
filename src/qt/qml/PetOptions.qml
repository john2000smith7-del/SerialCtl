import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Window 2.15

Popup {
    id: options
    anchors.centerIn: parent
    width: 440; height: 370; padding: 20
    modal: true; focus: true
    background: Rectangle { radius: 12; color: theme.panel; border.color: theme.border }
    function present() {
        if (root.visibility === Window.Minimized) root.showNormal()
        root.raise()
        root.requestActivate()
        open()
    }
    onOpened: {
        character.index = root.petCharacter
        sizeChoice.index = root.petSize
        demo.index = 0
    }
    Column {
        width: parent.width; spacing: 12
        Text { text: "宠物设置"; color: theme.ink; font.pixelSize: 20; font.bold: true }
        Row {
            spacing: 12
            ConnectionChoice { id: character; width: 232; label: "角色"; model: companion.characters
                input.onActivated: { root.petCharacter = index; root.petEnabled = true; demo.index = 0 } }
            ConnectionChoice { id: sizeChoice; width: 156; label: "大小"; model: ["小（96）","中（120）","大（144）"]
                input.onActivated: root.petSize = index }
        }
        Row {
            spacing: 8
            ConnectionChoice { id: demo; width: 224; label: "播放动作"; model: companion.actions }
            Tool { y: 20; width: 80; primary: true; label: "播放"
                onClicked: { root.petEnabled = true; companion.play(demo.index); options.close() } }
            Tool { y: 20; width: 80; label: "停止"; onClicked: companion.play(-1) }
        }
        Grid {
            columns: 3; spacing: 6
            Repeater {
                model: ["显示宠物","开场动画","跟随 AI 状态","桌面悬浮","置顶","自由走动"]
                Tool {
                    width: 128
                    readonly property string key: ["petEnabled","petOpening","petFollow","petDesktop","petTopmost","petRoam"][index]
                    enabled: index < 4 || root.petDesktop
                    opacity: enabled ? 1 : 0.45
                    selected: root[key]
                    label: (selected ? "✓ " : "")+modelData
                    onClicked: root[key] = !root[key]
                }
            }
        }
        Text { text: "单击互动，右键打开设置。悬浮时可拖动，双击返回主窗口。"; color: theme.muted; font.pixelSize: 13 }
    }
    Tool { anchors.bottom: parent.bottom; anchors.left: parent.left; label: "重置位置"; width: 100
        onClicked: petWindow.place(root.x+32,root.y+root.height-364) }
    Tool { anchors.bottom: parent.bottom; anchors.right: parent.right; label: "完成"; primary: true; width: 92
        onClicked: options.close() }
}
