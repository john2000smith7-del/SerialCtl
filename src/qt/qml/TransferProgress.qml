import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

RoundedBox {
    id: progress
    property var jobs: []
    property int cursor: 0
    readonly property var job: jobs.length ? jobs[cursor % jobs.length] : null
    readonly property real fraction: {
        if (!job) return 0
        if (job.fraction !== undefined && job.fraction !== null) return Math.max(0, Math.min(1, Number(job.fraction)))
        return job.total > 0 ? Math.max(0, Math.min(1, job.done / job.total)) : 0
    }
    readonly property bool active: !!job && !!job.active
    readonly property bool failed: !!job && !!job.failed
    readonly property bool hasCount: !!job && Number(job.totalFiles || 0) > 0
    readonly property string countText: hasCount ? (Number(job.doneFiles || 0) + "/" + Number(job.totalFiles || 0)) : ""
    readonly property bool waiting: active && fraction <= 0
    readonly property string detailText: {
        if (!job) return ""
        if (hasCount && !active) return job.title || ""
        const pct = job.total > 0 || (job.fraction !== undefined && job.fraction > 0) ? Math.floor(fraction * 100) + "% · " : ""
        const multi = !hasCount && jobs.length > 1 ? ((cursor % jobs.length) + 1) + "/" + jobs.length + " · " : ""
        return multi + pct + (job.title || "")
    }
    readonly property string summary: {
        if (!job) return "传输进度"
        return "传输进度" + (hasCount ? " " + countText : "") + (detailText ? " · " + detailText : "")
    }
    readonly property bool interactive: jobs.length > 1
    height: 46
    radius: theme.cardRadius
    color: interactive && hover.hovered ? theme.raised : theme.window
    borderWidth: theme.hairline
    borderColor: theme.border
    Accessible.role: Accessible.ProgressBar
    Accessible.name: summary
    Item {
        x: theme.cardPadding; y: 8; width: parent.width - theme.cardPadding * 2; height: 20
        Text {
            id: titleLabel
            height: parent.height; verticalAlignment: Text.AlignVCenter
            text: "传输进度"; textFormat: Text.PlainText
            color: theme.ink
            font.family: uiFontFamily; font.pixelSize: 13
        }
        Text {
            id: countLabel
            visible: progress.hasCount
            x: titleLabel.implicitWidth + 8
            height: parent.height; verticalAlignment: Text.AlignVCenter
            text: progress.countText; textFormat: Text.PlainText
            color: progress.failed ? theme.danger : progress.active ? theme.accent : theme.muted
            font.family: uiFontFamily; font.pixelSize: 13
        }
        Text {
            visible: progress.detailText.length > 0
            x: (countLabel.visible ? countLabel.x + countLabel.implicitWidth : titleLabel.implicitWidth) + 8
            width: Math.max(0, parent.width - x)
            height: parent.height; verticalAlignment: Text.AlignVCenter
            horizontalAlignment: Text.AlignRight
            text: progress.detailText; textFormat: Text.PlainText; elide: Text.ElideMiddle
            color: progress.failed ? theme.danger : theme.muted
            font.family: uiFontFamily; font.pixelSize: 12
        }
    }
    Rectangle {
        id: track
        x: theme.cardPadding; y: 33; width: parent.width - theme.cardPadding * 2; height: 4; radius: 2; color: theme.border; clip: true
        Rectangle {
            id: fill
            height: parent.height
            width: progress.waiting ? Math.max(24, parent.width * 0.24) : parent.width * progress.fraction
            radius: 2
            color: progress.failed ? theme.danger : theme.accent
            SequentialAnimation on x {
                running: progress.visible && progress.waiting
                loops: Animation.Infinite
                NumberAnimation { to: Math.max(0, track.width - fill.width); duration: 850; easing.type: Easing.InOutQuad }
                NumberAnimation { to: 0; duration: 850; easing.type: Easing.InOutQuad }
                onStopped: fill.x = 0
            }
        }
    }
    MouseArea {
        anchors.fill: parent
        enabled: progress.interactive
        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        onClicked: if (progress.jobs.length > 1) progress.cursor = (progress.cursor + 1) % progress.jobs.length
    }
    HoverHandler { id: hover }
    AppToolTip {
        visible: hover.hovered && !!progress.job
        text: progress.summary
    }
}
