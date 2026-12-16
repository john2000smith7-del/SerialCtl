#include "TerminalView.h"
#include "RegisterCard.h"
#include "TerminalViewportController.h"
#include <QClipboard>
#include <QDesktopServices>
#include <QFileDialog>
#include <QSettings>
#include <QStandardPaths>
#include <QMessageBox>
#include <QPointer>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QPainter>
#include <algorithm>

namespace serialctl::qt {

static QColor ink(const TerminalColor& color, QColor fallback, bool dark, bool bold = false) {
    if (color.kind == TerminalColor::Kind::Default) return fallback;
    if (color.kind == TerminalColor::Kind::Rgb) return {color.red, color.green, color.blue};
    static const QRgb lightPalette[] = {
        0x1d1d1f,0xc62828,0x188038,0x977000,0x0066cc,0x8931b2,0x007d8c,0xcdcdd2,
        0x636366,0xd73636,0x239646,0xb08000,0x007aff,0xaf52de,0x0091a5,0xffffff
    };
    static const QRgb darkPalette[] = {
        0x141416,0xff5f56,0x30d158,0xffd60a,0x409cff,0xbf5af2,0x64d2ff,0xe5e5ea,
        0x636366,0xff6961,0x4ee66f,0xffe045,0x5eb0ff,0xda8fff,0x70d7ff,0xffffff
    };
    int i = color.index;
    if (bold && i < 8) i += 8;
    if (i < 16) return QColor::fromRgb((dark ? darkPalette : lightPalette)[i]);
    if (i >= 232) {
        const int gray = 8 + (i - 232) * 10;
        return {gray, gray, gray};
    }
    const auto channel = [](int n) { return n ? 55 + n * 40 : 0; };
    i -= 16;
    return {channel(i / 36), channel(i / 6 % 6), channel(i % 6)};
}

TerminalView::TerminalView() {
    setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton);
    setFlag(ItemAcceptsInputMethod);
    setClip(true);
    searchTimer_.setSingleShot(true);
    connect(&searchTimer_, &QTimer::timeout, this, &TerminalView::refreshSearch);
    connect(this, &QQuickItem::visibleChanged, this, [this] {
        if (isVisible()) { resizeTimer_.start(); update(); }
        else dismissCard();
    });
    connect(this, &QQuickItem::activeFocusChanged, this, [this] { if (!hasActiveFocus()) dismissCard(); update(); });
    // Keep the grid stable during the sidebar transition. Reflow only on settle.
    resizeTimer_.setSingleShot(true);
    resizeTimer_.setInterval(55);
    connect(&resizeTimer_, &QTimer::timeout, this, [this] {
        if (session_ && isVisible() && width()>0 && height()>0)
            session_->resize(std::max(1, (int(width()) - gutter() - 24) / CellWidth),
                             std::max(1, (int(height()) - 32) / Row));
    });
}

TerminalView::~TerminalView() {
    searchWorker_.Stop();
}

void TerminalView::setTimestamps(bool enabled) {
    if (timestamps_ == enabled) return;
    timestamps_ = enabled;
    resizeTimer_.start();
    update();
    emit timestampsChanged();
}

QString TerminalView::searchCount() const {
    if (query_.isEmpty()) return {};
    if (!matches_) return QStringLiteral("…");
    if (matches_->empty()) return tr("无匹配");
    return QStringLiteral("%1 / %2").arg(current_ + 1).arg(matches_->size());
}

void TerminalView::findText(const QString& query) {
    if (query == query_) return;
    searchTimer_.stop();
    searchWorker_.Cancel();
    query_ = query;
    matches_.reset();
    current_ = -1;
    ++generation_;
    if (!query_.isEmpty()) searchTimer_.start(90);
    emit searchChanged();
    update();
}

void TerminalView::refreshSearch() {
    if (!session_ || query_.isEmpty() || !isVisible()) return;
    searchWorker_.Start([this] {
        QMetaObject::invokeMethod(this, &TerminalView::acceptSearch, Qt::QueuedConnection);
    });
    searchWorker_.Submit(TerminalSearchEngine::CaptureSnapshot(
        session_->model(), session_, ++generation_, query_.toStdWString()));
}

void TerminalView::acceptSearch() {
    const auto result = searchWorker_.ConsumeResult();
    if (!result || !session_ || result->owner != session_ || result->generation != generation_) return;
    if (result->modelRevision != session_->model().Revision()) {
        if (!searchTimer_.isActive()) searchTimer_.start(120);
        return;
    }
    const bool initial = current_ < 0 || !matches_ || matches_->empty();
    const auto previous = current_ >= 0 ? (*matches_)[current_].startLine : size_t(topLine());
    matches_ = result->matches;
    if (initial || current_ >= int(matches_->size()) || (*matches_)[current_].startLine != previous)
        current_ = TerminalSearchEngine::InitialMatchIndex(*matches_, previous);
    if (initial && current_ >= 0) revealMatch();
    else { emit searchChanged(); update(); }
}

void TerminalView::stepSearch(int delta) {
    if (!matches_ || matches_->empty()) return;
    current_ = TerminalSearchEngine::StepMatchIndex(current_, matches_->size(), delta);
    revealMatch();
}

void TerminalView::revealMatch() {
    const int row = int((*matches_)[current_].startLine);
    const int rows = session_->model().Rows();
    if (row < topLine() || row >= topLine() + rows) scrollTo(std::max(0, row - rows / 2));
    emit searchChanged();
    update();
}

bool TerminalView::matchAtTop() const {
    return session_ && current_ >= 0 && int((*matches_)[current_].startLine) < topLine() + 2;
}

void TerminalView::selectAll() {
    dismissCard();
    const auto& model = session_->model();
    if (!model.DisplayLineCount()) return;
    start_ = model.CaptureAnchor(0);
    end_ = model.CaptureAnchor(model.DisplayLineCount() - 1, model.Columns() - 1);
    update();
}

void TerminalView::clearScreen() {
    dismissCard();
    start_.reset();
    end_.reset();
    reading_.reset();
    session_->clearScreen();
}

static QString settingsPath() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/qt-ui.ini";
}

void TerminalView::saveLog() {
    if (session_ && session_->exporting()) {
        emit notice(tr("当前会话正在导出日志，可在设置中取消"));
        return;
    }
    QPointer<TerminalView> view(this);
    QPointer<TerminalSession> owner(session_);
    QSettings settings(settingsPath(), QSettings::IniFormat);
    QDir dir(settings.value("logDirectory", QDir::homePath()).toString());
    if (!dir.exists()) dir = QDir::home();
    const QString path = QFileDialog::getSaveFileName(nullptr, tr("保存终端日志"),
        dir.filePath(tr("SerialCtl-会话日志.log")), tr("日志文件 (*.log);;文本文件 (*.txt);;所有文件 (*)"));
    if (path.isEmpty() || !view || !owner || view->session() != owner || !view->isVisible()) return;
    if (!owner->exportLog(path, timestamps_)) {
        emit notice(tr("日志保存失败，请检查文件路径和写入权限"));
        return;
    }
    emit notice(tr("正在导出终端日志"));
}

void TerminalView::toggleLogging() {
    if (!session_) return;
    if (session_->logging()) return session_->stopLog();
    if (!session_->connected()) return;
    QPointer<TerminalView> view(this);
    QPointer<TerminalSession> owner(session_);
    const auto address = owner->address();
    QSettings settings(settingsPath(), QSettings::IniFormat);
    QDir folder(settings.value("logDirectory", QDir::homePath()).toString());
    if (!folder.exists()) folder = QDir::home();
    const auto path = QFileDialog::getSaveFileName(nullptr, tr("持续保存日志"),
        folder.filePath(tr("SerialCtl-持续日志.log")), tr("日志文件 (*.log);;所有文件 (*)"));
    if (path.isEmpty() || !view || !owner || view->session() != owner || !view->isVisible() ||
        !owner->connected() || address != owner->address()) return;
    owner->startLog(path);
}

void TerminalView::toggleTrace() {
    if (!session_) return;
    if (session_->tracing()) return session_->stopTrace();
    if (!session_->connected()) return;
    QPointer<TerminalView> view(this);
    QPointer<TerminalSession> owner(session_);
    const auto address = owner->address();
    QSettings settings(settingsPath(), QSettings::IniFormat);
    QDir folder(settings.value("logDirectory", QDir::homePath()).toString());
    const auto path = QFileDialog::getSaveFileName(nullptr, tr("记录 RX/TX 原始字节（可能包含密码）"),
        folder.filePath("SerialCtl-RX-TX.log"), tr("日志文件 (*.log);;所有文件 (*)"));
    if (path.isEmpty() || !view || !owner || view->session() != owner || !view->isVisible() ||
        !owner->connected() || address != owner->address()) return;
    if (!owner->startTrace(path)) emit notice(tr("无法开始诊断记录，请检查目标文件是否被占用"));
}

void TerminalView::openLogFolder() {
    const auto path = QSettings(settingsPath(), QSettings::IniFormat).value("logDirectory").toString();
    if (path.isEmpty() || !QFileInfo(path).isDir() || !QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
        emit notice(tr("上次保存位置不可用，请先保存日志"));
}

void TerminalView::setSession(TerminalSession* session) {
    if (session_ == session) return;
    if (session_) disconnect(session_, nullptr, this, nullptr);
    findText({});
    dismissCard();
    reading_.reset();
    start_.reset();
    end_.reset();
    session_ = session;
    if (session_) {
        connect(session_, &TerminalSession::logOpened, this, [](const QString& directory) {
            QSettings(settingsPath(), QSettings::IniFormat).setValue("logDirectory", directory);
        });
        connect(session_, &TerminalSession::logMessage, this, [this](const QString& text) {
            if (isVisible()) emit notice(text);
        });
        connect(session_, &TerminalSession::modelChanged, this, [this] {
            if (!inspected_.isEmpty() && inspected_!=selectionText()) dismissCard();
            if (!query_.isEmpty() && !searchTimer_.isActive()) searchTimer_.start(160);
            if (isVisible()) update();
        });
        connect(session_, &TerminalSession::stateChanged, this, [this] {
            if (session_->connecting()) {
                dismissCard();
                reading_.reset();
                start_.reset();
                end_.reset();
            }
            update();
        });
    }
    resizeTimer_.start();
    emit sessionChanged();
}

void TerminalView::setDark(bool dark) {
    if (dark_ == dark) return;
    dark_ = dark;
    update();
    emit darkChanged();
}

QString TerminalView::monitorText() const {
    if (!session_) return {};
    const auto& grid=session_->model();
    const size_t end=grid.DisplayLineCount();
    if (!end) return {};
    return QString::fromStdWString(grid.SelectedText(end>200 ? end-200 : 0,0,end-1,grid.Columns()-1)).right(65536);
}

void TerminalView::geometryChanged(const QRectF& current, const QRectF& old) {
    QQuickPaintedItem::geometryChanged(current, old);
    if (current.size() != old.size()) resizeTimer_.start();
}

int TerminalView::lastTop() const {
    const auto& model = session_->model();
    return std::max(0, int(model.DisplayLineCount()) - model.Rows());
}

int TerminalView::topLine() const {
    if (!reading_ || session_->model().AlternateScreen()) return lastTop();
    return std::min(lastTop(), int(session_->model().LocateAnchor(*reading_).first));
}

void TerminalView::scrollTo(int line) {
    if (line >= lastTop()) reading_.reset();
    else reading_ = session_->model().CaptureAnchor(std::max(0, line));
    if (current_ >= 0) emit searchChanged();
    update();
}

TerminalView::Anchor TerminalView::hit(QPointF point) const {
    const auto& model = session_->model();
    int row = std::clamp((int(point.y()) - 16) / Row, 0, model.Rows() - 1);
    int col = std::clamp((int(point.x()) - gutter()) / CellWidth, 0, model.Columns() - 1);
    return model.CaptureAnchor(topLine() + row, col);
}

void TerminalView::paint(QPainter* p) {
    if (!session_) return;
    std::optional<TerminalModel> preview;
    if (session_->cmd() && session_->connected() && !reading_ && !session_->draft().Text().empty())
        preview = session_->model().PreviewInput(session_->draft().Text(), session_->draft().Cursor());
    const auto& model = preview ? *preview : session_->model();
    const int top = preview ? std::max(0, int(model.DisplayLineCount()) - model.Rows()) : topLine();
    QColor text(dark_ ? "#f5f5f7" : "#25352e");
    QColor base(dark_ ? "#141416" : "#ffffff");
    QFont font("Consolas");
    font.setStretch(90);
    font.setStyleHint(QFont::Monospace);
    font.setPixelSize(16);
    QFont stamp = font;
    stamp.setPixelSize(13);
    Cell first{}, last{};
    if (start_ && end_) {
        first = model.LocateAnchor(*start_);
        last = model.LocateAnchor(*end_);
        if (first > last) std::swap(first, last);
    }
    const auto spans = matches_ ? TerminalSearchEngine::CollectVisibleHighlights(
        *matches_, current_, top, top + model.Rows()) : std::vector<TerminalSearchHighlightSpan>{};
    auto span = spans.begin();
    for (int row = 0; row < model.Rows(); ++row) {
        const size_t index = top + row;
        if (index >= model.DisplayLineCount()) break;
        const auto& line = model.DisplayLine(index);
        const int y = 16 + row * Row;
        p->setFont(stamp);
        p->setPen(dark_ ? QColor("#98989d") : QColor("#74877e"));
        if (timestamps_ && !model.AlternateScreen())
            p->drawText(QRect(6, y, gutter() - 18, Row), Qt::AlignVCenter | Qt::AlignRight,
                        QString::fromStdWString(line.timestamp));
        for (int col = 0; col < int(line.cells.size()); ++col) {
            const auto& cell = line.cells[col];
            if (cell.continuation) continue;
            const auto& style = cell.attributes;
            const bool selected = start_ && end_ && first <= Cell(index,col) && Cell(index,col) <= last;
            const bool wide = col + 1 < int(line.cells.size()) && line.cells[col+1].continuation;
            QRect rect(gutter() + col * CellWidth, y, wide ? CellWidth * 2 : CellWidth, Row);
            auto fg = ink(style.foreground, text, dark_, style.bold);
            auto bg = ink(style.background, base, dark_);
            if (style.inverse) std::swap(fg, bg);
            while (span != spans.end() && (span->line < index ||
                   (span->line == index && span->endColumn <= col))) ++span;
            const bool match = span != spans.end() && span->line == index && span->startColumn <= col;
            if (match) {
                bg = QColor(span->current ? "#ffb357" : "#ffed9a");
                fg = QColor("#252014");
            } else if (selected) {
                bg = QColor("#235a47");
                fg = Qt::white;
            }
            if (match || selected || style.inverse || style.background.kind != TerminalColor::Kind::Default)
                p->fillRect(rect, bg);
            if (cell.character == L' ') continue;
            font.setBold(style.bold);
            font.setUnderline(style.underline);
            p->setFont(font);
            p->setPen(fg);
            p->drawText(rect, Qt::AlignCenter | Qt::TextDontClip, QString::fromWCharArray(&cell.character, 1));
        }
        if (hasActiveFocus() && session_->connected() && index == model.CursorDisplayLine() && model.CursorVisible())
            p->fillRect(gutter() + model.CursorColumn() * CellWidth, y + Row - 3, CellWidth, 2, text);
    }
    if (!inspected_.isEmpty()) registerCard().paint(*p,registerValue_,dark_);
    if (lastTop()) {
        const int track = int(height()) - 16;
        const int thumb = std::max(28, track * model.Rows() / int(model.DisplayLineCount()));
        p->fillRect(int(width()) - 12, 8 + (track - thumb) * top / lastTop(), 5, thumb,
                    dark_ ? QColor("#525259") : QColor("#ded9cc"));
    }
}

QString TerminalView::selectionText() const {
    if (!session_ || !start_ || !end_) return {};
    auto first = session_->model().LocateAnchor(*start_);
    auto last = session_->model().LocateAnchor(*end_);
    if (first > last) std::swap(first, last);
    const auto text = session_->model().SelectedText(first.first, first.second, last.first, last.second);
    return QString::fromStdWString(text);
}

void TerminalView::copy() {
    const auto text = selectionText();
    if (!text.isEmpty()) QGuiApplication::clipboard()->setText(text);
}

void TerminalView::paste() {
    dismissCard();
    if (!session_ || !session_->connected()) return;
    auto data = QGuiApplication::clipboard()->text().toUtf8();
    if (data.isEmpty()) return;
    if (session_->cmd()) {
        start_.reset();
        end_.reset();
        scrollTo(lastTop());
        return session_->insertCmd(QString::fromUtf8(data));
    }
    const bool bracketed = session_->model().BracketedPaste();
    const auto size = data.size() + (bracketed ? 12 : 0);
    if (session_->serial() && size > 4096) {
        QPointer<TerminalView> view(this);
        QPointer<TerminalSession> target(session_);
        const auto choice = QMessageBox::question(nullptr, tr("串口大文本粘贴确认"),
            tr("串口粘贴内容按 UTF-8 计为 %1 字节，可能阻塞或冲击下位机缓冲区。是否继续？").arg(size),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (choice != QMessageBox::Yes || !view || !target || !view->isVisible() ||
            view->session() != target || !target->connected()) return;
    }
    start_.reset();
    end_.reset();
    scrollTo(lastTop());
    session_->sendText(data, bracketed);
}

void TerminalView::inspectSelection() {
    const auto text=selectionText();
    const auto value=TerminalViewportController::ParseRegisterValue(text.toStdWString());
    if (!value) return dismissCard();
    inspected_=text;
    registerValue_=*value;
    update();
}

void TerminalView::dismissCard() {
    cardPressed_=false;
    if (inspected_.isEmpty()) return;
    inspected_.clear();
    update();
}

RegisterCard TerminalView::registerCard() const {
    if (inspected_.isEmpty() || !hasActiveFocus() || !session_ || !start_ || !end_) return {};
    const auto& model=session_->model();
    auto first=model.LocateAnchor(*start_), last=model.LocateAnchor(*end_);
    if (first>last) std::swap(first,last);
    const auto top=topLine();
    if (int(first.first)>=top+model.Rows() || int(last.first)<top) return {};
    const bool single=first.first==last.first;
    const int x=gutter()+(single ? first.second*CellWidth : 0);
    const int y=16+(int(first.first)-top)*Row;
    return RegisterCard::place({int(width()),int(height())},
        {x,y,(single ? last.second-first.second+1 : model.Columns())*CellWidth,int(last.first-first.first+1)*Row});
}

bool TerminalView::clickCard(QPoint pos) {
    const auto card=registerCard();
    if (!card.bounds.contains(pos)) return false;
    cardPressed_=true;
    const int bit=card.bitAt(pos);
    if (bit>=0) {
        registerValue_^=std::uint32_t{1}<<bit;
        update();
    }
    return true;
}

void TerminalView::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return mousePressEvent(event);
    if (clickCard(event->pos())) return;
    dismissCard();
    if (event->x() < gutter() || event->y() < 16 || (lastTop() && event->x() >= width() - 16)) return;
    const auto& model = session_->model();
    const auto cell = model.LocateAnchor(hit(event->localPos()));
    const auto& cells = model.DisplayLine(cell.first).cells;
    const int count = int(cells.size());
    int first = cell.second;
    if (first < 0 || first >= count) return;
    if (cells[first].continuation && first) --first;
    int last = first;
    const auto word = [&](int column) {
        const auto ch = cells[column].character;
        return QChar::isLetterOrNumber(uint(ch)) || QStringLiteral("_./~:+-%@").contains(QChar(ushort(ch)));
    };
    if (word(first)) {
        while (first > 0) {
            int previous = first - 1;
            if (previous && cells[previous].continuation) --previous;
            if (!word(previous)) break;
            first = previous;
        }
        while (last + 1 < count && (cells[last + 1].continuation || word(last + 1))) ++last;
    }
    start_ = model.CaptureAnchor(cell.first, first);
    end_ = model.CaptureAnchor(cell.first, last);
    wordSelected_ = true;
    copy();
    inspectSelection();
    update();
}

void TerminalView::mousePressEvent(QMouseEvent* event) {
    wordSelected_ = false;
    forceActiveFocus();
    if (event->button()==Qt::LeftButton && clickCard(event->pos())) return;
    dismissCard();
    if (event->button() == Qt::RightButton) {
        if (!rightPaste_ || event->modifiers().testFlag(Qt::ShiftModifier))
            emit menuRequested(event->x(), event->y());
        else paste();
        return;
    }
    scrolling_ = lastTop() && event->x() >= width() - 16;
    if (scrolling_) {
        mouseMoveEvent(event);
        return;
    }
    start_ = hit(event->localPos());
    end_.reset();
    update();
}

void TerminalView::mouseMoveEvent(QMouseEvent* event) {
    if (cardPressed_) return;
    if (scrolling_) scrollTo(qRound(lastTop() * event->y() / height()));
    else if (!wordSelected_ && start_ && event->buttons().testFlag(Qt::LeftButton)) {
        end_ = hit(event->localPos());
        update();
    }
}

void TerminalView::mouseReleaseEvent(QMouseEvent* event) {
    if (cardPressed_) { cardPressed_=false; return; }
    if (event->button() == Qt::LeftButton && !scrolling_ && !wordSelected_) {
        copy();
        if (end_) inspectSelection();
    }
    wordSelected_ = false;
    scrolling_ = false;
}

void TerminalView::wheelEvent(QWheelEvent* event) {
    const int delta = event->angleDelta().y();
    if (session_->model().AlternateScreen()) {
        const auto sequence = session_->model().WheelSequence(delta > 0, 0, 0);
        session_->send(QByteArray::fromStdString(sequence));
    } else scrollTo(topLine() - delta / 40);
}

void TerminalView::inputMethodEvent(QInputMethodEvent* event) {
    dismissCard();
    if (session_->cmd()) session_->insertCmd(event->commitString());
    else session_->sendText(event->commitString().toUtf8());
    event->accept();
}

void TerminalView::keyPressEvent(QKeyEvent* event) {
    const auto& model = session_->model();
    const auto flags = event->modifiers();
    const int key = event->key();
    // Modifier presses precede the shortcut and must preserve the CMD selection.
    if (key==Qt::Key_Control || key==Qt::Key_Shift || key==Qt::Key_Alt || key==Qt::Key_Meta) return;
    dismissCard();
    if (key == Qt::Key_Menu || (key == Qt::Key_F10 && flags == Qt::ShiftModifier))
        return emit menuRequested(12,12);
    if (shortcuts_ && shortcuts_->serialF2() && session_->serial() && key == Qt::Key_F2 && !flags) {
        if (!event->isAutoRepeat()) session_->sendSerialShortcut();
        return;
    }
    const auto action = shortcuts_ ? shortcuts_->action(key, flags) : TerminalShortcuts::Native;
    if (action != TerminalShortcuts::Native && event->isAutoRepeat()) return;
    switch (action) {
    case TerminalShortcuts::Quote: return emit quoteRequested();
    case TerminalShortcuts::Find: return emit searchRequested();
    case TerminalShortcuts::Save: return saveLog();
    case TerminalShortcuts::Open: return openLogFolder();
    case TerminalShortcuts::Timestamp: return emit toggleTimestamps();
    case TerminalShortcuts::Clear: return clearScreen();
    case TerminalShortcuts::Copy:
        if (end_) return copy();
        if (session_->cmd()) return session_->cmdKey(Qt::Key_C, {}, Qt::ControlModifier);
        return session_->send(QByteArray(1, '\x03'));
    case TerminalShortcuts::Paste:
    case TerminalShortcuts::Alternate: return paste();
    case TerminalShortcuts::Suppress: return;
    default: break;
    }
    if (event->matches(QKeySequence::Copy) && end_) return copy();
    if (flags == Qt::ShiftModifier && !model.AlternateScreen()) {
        const int page=std::max(1,model.Rows()-1);
        if (key == Qt::Key_PageUp) return scrollTo(topLine() - page);
        if (key == Qt::Key_PageDown) return scrollTo(topLine() + page);
        if (key == Qt::Key_Home) return scrollTo(0);
        if (key == Qt::Key_End) return scrollTo(lastTop());
    }
    if (session_->cmd()) {
        start_.reset();
        end_.reset();
        scrollTo(lastTop());
        return session_->cmdKey(key, event->text(), flags);
    }
    if ((key == Qt::Key_Return || key == Qt::Key_Enter) &&
        !(flags & (Qt::ControlModifier | Qt::AltModifier))) {
        start_.reset();
        end_.reset();
        scrollTo(lastTop());
        return session_->sendEnter();
    }
    const int modifiers = ((flags & Qt::ShiftModifier) || key==Qt::Key_Backtab ? 1 : 0) |
                          (flags & Qt::AltModifier ? 2 : 0) |
                          (flags & Qt::ControlModifier ? 4 : 0);
    static const QHash<int, QByteArray> names{
        {Qt::Key_Return,"Enter"}, {Qt::Key_Enter,"Enter"}, {Qt::Key_Tab,"Tab"}, {Qt::Key_Backtab,"Tab"},
        {Qt::Key_Backspace,"Backspace"}, {Qt::Key_Escape,"Escape"}, {Qt::Key_Insert,"Insert"},
        {Qt::Key_Delete,"Delete"}, {Qt::Key_PageUp,"PageUp"}, {Qt::Key_PageDown,"PageDown"}
    };
    const auto name = names.value(key, QKeySequence(key).toString().toLatin1());
    QByteArray data = event->text().toUtf8();
    const bool raw = data.isEmpty() || (modifiers & 6) || names.contains(key);
    if (raw)
        data = QByteArray::fromStdString(model.KeySequence(name.toStdString(), modifiers));
    if (!data.isEmpty()) {
        start_.reset();
        end_.reset();
        scrollTo(lastTop());
        if (raw) session_->send(data);
        else session_->sendText(data);
    }
}

} // namespace serialctl::qt
