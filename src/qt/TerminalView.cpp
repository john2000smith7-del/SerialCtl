#include "TerminalView.h"
#include <QClipboard>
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
    connect(this, &QQuickItem::visibleChanged, this, [this] { if (isVisible()) update(); });
    connect(this, &QQuickItem::activeFocusChanged, this, [this] { update(); });
    // Keep the grid stable during the sidebar transition. Reflow only on settle.
    resizeTimer_.setSingleShot(true);
    resizeTimer_.setInterval(55);
    connect(&resizeTimer_, &QTimer::timeout, this, [this] {
        if (session_)
            session_->resize(std::max(1, (int(width()) - Gutter - 24) / CellWidth),
                             std::max(1, (int(height()) - 32) / Row));
    });
}

void TerminalView::setSession(TerminalSession* session) {
    if (session_ == session) return;
    if (session_) disconnect(session_, nullptr, this, nullptr);
    session_ = session;
    if (session_) {
        connect(session_, &TerminalSession::modelChanged, this, [this] { if (isVisible()) update(); });
        connect(session_, &TerminalSession::stateChanged, this, [this] {
            if (session_->connecting()) {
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
    update();
}

TerminalView::Anchor TerminalView::hit(QPointF point) const {
    const auto& model = session_->model();
    int row = std::clamp((int(point.y()) - 16) / Row, 0, model.Rows() - 1);
    int col = std::clamp((int(point.x()) - Gutter) / CellWidth, 0, model.Columns() - 1);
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
    for (int row = 0; row < model.Rows(); ++row) {
        const size_t index = top + row;
        if (index >= model.DisplayLineCount()) break;
        const auto& line = model.DisplayLine(index);
        const int y = 16 + row * Row;
        p->setFont(stamp);
        p->setPen(dark_ ? QColor("#98989d") : QColor("#74877e"));
        if (!model.AlternateScreen())
            p->drawText(QRect(6, y, Gutter - 18, Row), Qt::AlignVCenter | Qt::AlignRight,
                        QString::fromStdWString(line.timestamp));
        for (int col = 0; col < int(line.cells.size()); ++col) {
            const auto& cell = line.cells[col];
            if (cell.continuation) continue;
            const auto& style = cell.attributes;
            const bool selected = start_ && end_ && first <= Cell(index,col) && Cell(index,col) <= last;
            const bool wide = col + 1 < int(line.cells.size()) && line.cells[col+1].continuation;
            QRect rect(Gutter + col * CellWidth, y, wide ? CellWidth * 2 : CellWidth, Row);
            auto fg = ink(style.foreground, text, dark_, style.bold);
            auto bg = ink(style.background, base, dark_);
            if (style.inverse) std::swap(fg, bg);
            if (selected) {
                bg = QColor("#235a47");
                fg = Qt::white;
            }
            if (selected || style.inverse || style.background.kind != TerminalColor::Kind::Default)
                p->fillRect(rect, bg);
            if (cell.character == L' ') continue;
            font.setBold(style.bold);
            font.setUnderline(style.underline);
            p->setFont(font);
            p->setPen(fg);
            p->drawText(rect, Qt::AlignCenter | Qt::TextDontClip, QString::fromWCharArray(&cell.character, 1));
        }
        if (hasActiveFocus() && session_->connected() && index == model.CursorDisplayLine() && model.CursorVisible())
            p->fillRect(Gutter + model.CursorColumn() * CellWidth, y + Row - 3, CellWidth, 2, text);
    }
    if (lastTop()) {
        const int track = int(height()) - 16;
        const int thumb = std::max(28, track * model.Rows() / int(model.DisplayLineCount()));
        p->fillRect(int(width()) - 12, 8 + (track - thumb) * top / lastTop(), 5, thumb,
                    dark_ ? QColor("#525259") : QColor("#ded9cc"));
    }
}

void TerminalView::copy() {
    if (!start_ || !end_) return;
    auto first = session_->model().LocateAnchor(*start_);
    auto last = session_->model().LocateAnchor(*end_);
    if (first > last) std::swap(first, last);
    const auto text = session_->model().SelectedText(first.first, first.second, last.first, last.second);
    if (!text.empty()) QGuiApplication::clipboard()->setText(QString::fromStdWString(text));
}

void TerminalView::paste() {
    auto data = QGuiApplication::clipboard()->text().toUtf8();
    if (data.isEmpty()) return;
    if (session_->cmd()) {
        start_.reset();
        end_.reset();
        scrollTo(lastTop());
        return session_->insertCmd(QString::fromUtf8(data));
    }
    if (session_->model().BracketedPaste()) data = "\033[200~" + data + "\033[201~";
    if (session_->serial() && data.size() > 4096) {
        QPointer<TerminalView> view(this);
        QPointer<TerminalSession> target(session_);
        const auto choice = QMessageBox::question(nullptr, tr("串口大文本粘贴确认"),
            tr("即将向串口粘贴 %1 字节，可能阻塞或冲击下位机缓冲区。是否继续？").arg(data.size()),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (choice != QMessageBox::Yes || !view || !target || !view->isVisible() ||
            view->session() != target || !target->connected()) return;
    }
    start_.reset();
    end_.reset();
    scrollTo(lastTop());
    session_->send(data);
}

void TerminalView::mousePressEvent(QMouseEvent* event) {
    forceActiveFocus();
    if (event->button() == Qt::RightButton) {
        paste();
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
    if (scrolling_) scrollTo(qRound(lastTop() * event->y() / height()));
    else if (start_ && event->buttons().testFlag(Qt::LeftButton)) {
        end_ = hit(event->localPos());
        update();
    }
}

void TerminalView::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && !scrolling_) copy();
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
    if (session_->cmd()) session_->insertCmd(event->commitString());
    else session_->send(event->commitString().toUtf8());
    event->accept();
}

void TerminalView::keyPressEvent(QKeyEvent* event) {
    const auto& model = session_->model();
    const auto flags = event->modifiers();
    const int key = event->key();
    if (event->matches(QKeySequence::Copy) && end_) return copy();
    if ((key == Qt::Key_V && flags == (Qt::ControlModifier | Qt::ShiftModifier)) ||
        (key == Qt::Key_Insert && flags == Qt::ShiftModifier)) return paste();
    if (flags == Qt::ShiftModifier && !model.AlternateScreen()) {
        if (key == Qt::Key_PageUp) return scrollTo(topLine() - model.Rows());
        if (key == Qt::Key_PageDown) return scrollTo(topLine() + model.Rows());
        if (key == Qt::Key_Home) return scrollTo(0);
        if (key == Qt::Key_End) return scrollTo(lastTop());
    }
    if (session_->cmd()) {
        start_.reset();
        end_.reset();
        scrollTo(lastTop());
        return session_->cmdKey(key, event->text(), flags);
    }
    const int modifiers = (flags & Qt::ShiftModifier ? 1 : 0) |
                          (flags & Qt::AltModifier ? 2 : 0) |
                          (flags & Qt::ControlModifier ? 4 : 0);
    static const QHash<int, QByteArray> names{
        {Qt::Key_Return,"Enter"}, {Qt::Key_Enter,"Enter"}, {Qt::Key_Tab,"Tab"},
        {Qt::Key_Backspace,"Backspace"}, {Qt::Key_Escape,"Escape"}, {Qt::Key_Insert,"Insert"},
        {Qt::Key_Delete,"Delete"}, {Qt::Key_PageUp,"PageUp"}, {Qt::Key_PageDown,"PageDown"}
    };
    const auto name = names.value(key, QKeySequence(key).toString().toLatin1());
    QByteArray data = event->text().toUtf8();
    if (data.isEmpty() || (modifiers & 6) || names.contains(key))
        data = QByteArray::fromStdString(model.KeySequence(name.toStdString(), modifiers));
    if (!data.isEmpty()) {
        start_.reset();
        end_.reset();
        scrollTo(lastTop());
        session_->send(data);
    }
}

} // namespace serialctl::qt
