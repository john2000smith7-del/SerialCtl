import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Window 2.15
import SerialCtl 1.0

Popup {
    id: options
    x: parent ? theme.snap((parent.width - width) / 2) : 0
    y: parent ? theme.snap((parent.height - height) / 2) : 0
    width: 440; height: 392; padding: theme.dialogPadding
    modal: true; focus: true
    background: RoundedBox { radius: theme.cardRadius; color: theme.panel; borderWidth: theme.hairline; borderColor: theme.border }
    function present() {
        if (root.visibility === Window.Minimized) root.showNormal()
        root.raise()
        root.requestActivate()
        open()
    }
    function applyImported(added) {
        if (added < 0) return
        root.petCharacter = added
        root.petEnabled = true
        character.index = added
        demo.index = 0
    }
    onOpened: {
        character.index = root.petCharacter
        sizeChoice.index = root.petSize
        demo.index = 0
    }
    Connections {
        target: companion
        function onCharactersChanged() {
            if (options.visible) {
                character.index = Math.max(0, Math.min(root.petCharacter, companion.characters.length - 1))
                demo.index = 0
            }
        }
    }
    Column {
        width: parent.width; spacing: theme.dialogGap
        Item {
            width: parent.width; height: 28
            Text { height: 28; verticalAlignment: Text.AlignVCenter; text: "宠物设置"; color: theme.ink; font: titleFont }
            Tool { anchors.right: parent.right; width: 28; height: 28; glyph: 29; hint: "关闭"; onClicked: options.close() }
        }
        Row {
            spacing: 12
            ConnectionChoice { id: character; width: 232; label: "角色"; model: companion.characters
                input.onActivated: { root.petCharacter = index; root.petEnabled = true; demo.index = 0 } }
            ConnectionChoice { id: sizeChoice; width: 156; label: "大小"; model: ["小（96）","中（120）","大（144）"]
                input.onActivated: root.petSize = index }
        }
        Row {
            spacing: theme.rowGap
            Tool { selected: true; label: "导入宠物包…"
                onClicked: {
                    const dir = sftpDialogs.petPackDirectory()
                    if (dir.length) options.applyImported(companion.importPackDirectory(dir))
                } }
            Tool { selected: true; label: "导入图片…"
                onClicked: {
                    const files = sftpDialogs.petPackImages()
                    if (files.length) options.applyImported(companion.importPackImages(files))
                } }
            Tool { selected: true; label: "删除当前宠物"; enabled: companion.customSelected; opacity: enabled ? 1 : 0.45
                ink: theme.danger
                onClicked: {
                    const next = companion.removeCurrentCustom()
                    if (next >= 0) {
                        root.petCharacter = next
                        character.index = next
                        demo.index = 0
                    }
                } }
        }
        Row {
            width: parent.width; spacing: 8
            ConnectionChoice { id: demo; width: parent.width - playBtn.width - stopBtn.width - 16; label: "播放动作"; model: companion.actions }
            Tool { id: playBtn; y: 24; height: 28; primary: true; label: "播放"
                onClicked: { root.petEnabled = true; companion.play(demo.index); options.close() } }
            Tool { id: stopBtn; y: 24; height: 28; selected: true; label: "停止"; onClicked: companion.play(-1) }
        }
        Grid {
            columns: 3; spacing: 6
            Repeater {
                model: ["显示宠物","开场动画","跟随 AI 状态","桌面悬浮","置顶","自由走动"]
                Tool {
                    width: 129
                    readonly property string key: ["petEnabled","petOpening","petFollow","petDesktop","petTopmost","petRoam"][index]
                    enabled: index < 4 || root.petDesktop
                    opacity: enabled ? 1 : 0.45
                    selected: root[key]
                    label: (selected ? "✓ " : "")+modelData
                    onClicked: root[key] = !root[key]
                }
            }
        }
    }
    Tool { anchors.bottom: parent.bottom; anchors.left: parent.left; selected: true; label: "重置位置"
        onClicked: petWindow.place(root.x+32,root.y+root.height-364) }
    Tool { anchors.bottom: parent.bottom; anchors.right: parent.right; label: "完成"; primary: true
        onClicked: options.close() }
}
