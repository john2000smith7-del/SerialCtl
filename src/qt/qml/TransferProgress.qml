import QtQuick 2.15
import QtQuick.Controls 2.15

Tool {
    id: progress
    property var jobs: []
    property bool queueMode: false
    property int cursor: 0
    readonly property var job: jobs.length ? jobs[cursor % jobs.length] : null
    readonly property real fraction: job && job.total > 0 ? Math.max(0, Math.min(1, job.done/job.total)) : 0
    readonly property string caption: job ? (job.total > 0 ? Math.floor(fraction*100)+"% · " : "") + job.title : "传输进度"
    signal queueRequested()
    height: 36
    selected: true
    enabled: queueMode || jobs.length>1
    hint: queueMode ? "切换 SFTP 文件与传输队列" : caption
    onClicked: {
        if (queueMode) queueRequested()
        else if (jobs.length>1) cursor=(cursor+1)%jobs.length
    }
    Text {
        x: 9; y: 3; width: parent.width-18; height: 22
        text: (progress.jobs.length>1 ? (progress.cursor%progress.jobs.length+1)+" / "+progress.jobs.length+" · " : "") + progress.caption
        textFormat: Text.PlainText; elide: Text.ElideRight; verticalAlignment: Text.AlignVCenter
        color: progress.job && progress.job.failed ? theme.danger : theme.ink
        font.family: uiFontFamily; font.pixelSize: 13
    }
    Rectangle {
        x: 9; y: 26; width: parent.width-18; height: 4; radius: 2; color: theme.border
        Rectangle {
            height: parent.height; width: parent.width*progress.fraction; radius: 2
            color: progress.job && progress.job.failed ? theme.danger : theme.accent
        }
    }
    ToolTip.visible: hover.hovered
    ToolTip.text: progress.hint
    HoverHandler { id: hover }
}
