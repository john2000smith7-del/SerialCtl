#include "TerminalView.h"
#include "AppData.h"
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
#include <cmath>

namespace serialctl::qt {

static double linearChannel(int v) {
    const double s = std::clamp(v, 0, 255) / 255.0;
    return s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
}

static double relativeLuminance(const QColor& c) {
    return 0.2126 * linearChannel(c.red())
         + 0.7152 * linearChannel(c.green())
         + 0.0722 * linearChannel(c.blue());
}

static double contrastRatio(const QColor& a, const QColor& b) {
    const double la = relativeLuminance(a);
    const double lb = relativeLuminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

static QColor blendColor(const QColor& a, const QColor& b, double t) {
    return QColor(
        qRound(a.red() + (b.red() - a.red()) * t),
        qRound(a.green() + (b.green() - a.green()) * t),
        qRound(a.blue() + (b.blue() - a.blue()) * t));
}

QColor TerminalView::resolveContrastForeground(const QColor& fg, const QColor& bg, double minRatio) {
    if (contrastRatio(fg, bg) >= minRatio) return fg;
    const QColor darkTarget(12, 16, 20);
    const QColor lightTarget(248, 250, 252);
    const double darkRatio = contrastRatio(darkTarget, bg);
    const double lightRatio = contrastRatio(lightTarget, bg);
    const bool preferLight = relativeLuminance(fg) >= 0.55 && relativeLuminance(bg) < 0.30 && lightRatio >= 4.0;
    const bool darken = !preferLight && darkRatio >= lightRatio;
    int h = 0, s = 0, l = 0;
    fg.getHsl(&h, &s, &l);
    if (h >= 0 && s > 20) {
        const int sat = std::min(s, darken ? 200 : 210);
        const int extremeL = darken ? 8 : 246;
        const QColor extreme = QColor::fromHsl(h, sat, extremeL);
        if (contrastRatio(extreme, bg) >= minRatio) {
            int lo = darken ? extremeL : l;
            int hi = darken ? l : extremeL;
            int bestL = extremeL;
            for (int iter = 0; iter < 10; ++iter) {
                const int mid = (lo + hi) / 2;
                const QColor cand = QColor::fromHsl(h, sat, mid);
                if (contrastRatio(cand, bg) >= minRatio) {
                    bestL = mid;
                    if (darken) lo = mid + 1;
                    else hi = mid - 1;
                } else {
                    if (darken) hi = mid - 1;
                    else lo = mid + 1;
                }
            }
            return QColor::fromHsl(h, sat, bestL);
        }
    }
    const QColor target = darken ? darkTarget : lightTarget;
    double lo = 0.0, hi = 1.0;
    for (int iter = 0; iter < 10; ++iter) {
        const double mid = (lo + hi) * 0.5;
        if (contrastRatio(blendColor(fg, target, mid), bg) >= minRatio) hi = mid;
        else lo = mid;
    }
    return blendColor(fg, target, hi);
}

QColor TerminalView::resolveAnsiColor(const TerminalColor& color, const QColor& fallback,
                                      bool dark, bool bold, bool isBackground) {
    if (color.kind == TerminalColor::Kind::Default) return fallback;
    if (color.kind == TerminalColor::Kind::Rgb) return {color.red, color.green, color.blue};
    static const QRgb lightFgPalette[] = {
        0x1d1d1f,0xc62828,0x157a34,0x8f5e00,0x005ec4,0x8931b2,0x007482,0x5a6066,
        0x55585e,0xd73636,0x1b8a3c,0xa16b00,0x006ee6,0x9e3fd0,0x008394,0x252a30
    };
    static const QRgb lightBgPalette[] = {
        0x1d1d1f,0xc62828,0x1f9d52,0xd8a61c,0x1b5ec2,0x8931b2,0x0e7c8c,0xd4d8de,
        0x636366,0xe55353,0x34cc72,0xe8bc38,0x4c96f5,0xb86ee0,0x3ab9ca,0xffffff
    };
    static const QRgb darkFgPalette[] = {
        0x141416,0xff5f56,0x30d158,0xffd60a,0x409cff,0xbf5af2,0x64d2ff,0xe5e5ea,
        0x7a7a80,0xff6961,0x4ee66f,0xffe045,0x5eb0ff,0xda8fff,0x70d7ff,0xffffff
    };
    static const QRgb darkBgPalette[] = {
        0x141416,0xd9433b,0x22ba62,0xd6a81c,0x2675d6,0x9a44cc,0x26a6c7,0xd8d8df,
        0x525258,0xe65c55,0x32cf74,0xe8be3c,0x4592ee,0xb66be0,0x42bddb,0xffffff
    };
    int i = color.index;
    if (!isBackground && bold && i < 8) i += 8;
    if (i < 16) {
        const QRgb* pal = dark ? (isBackground ? darkBgPalette : darkFgPalette)
                               : (isBackground ? lightBgPalette : lightFgPalette);
        return QColor::fromRgb(pal[i]);
    }
    if (i >= 232) {
        const int gray = 8 + (i - 232) * 10;
        return {gray, gray, gray};
    }
    const auto channel = [](int n) { return n ? 55 + n * 40 : 0; };
    i -= 16;
    return {channel(i / 36), channel(i / 6 % 6), channel(i % 6)};
}

bool TerminalView::rowHasNonBlackExplicitBg(const TerminalLine& line) {
    for (const auto& cell : line.cells) {
        if (cell.continuation) continue;
        const auto& bg = cell.attributes.background;
        if (bg.kind != TerminalColor::Kind::Default &&
            !(bg.kind == TerminalColor::Kind::Indexed && bg.index == 0))
            return true;
    }
    return false;
}

bool TerminalView::isLightBlackCanvasRow(const TerminalLine& line) {
    bool hasBlackBg = false;
    for (const auto& cell : line.cells) {
        if (cell.continuation) continue;
        const auto& style = cell.attributes;
        const bool isBlackBg = style.background.kind == TerminalColor::Kind::Indexed && style.background.index == 0;
        if (style.background.kind != TerminalColor::Kind::Default && !isBlackBg)
            return false; // Row has colored/light TUI backgrounds (e.g., UEFI 47m/44m borders) -> preserve 40m highlight
        if (!style.inverse && style.background.kind == TerminalColor::Kind::Default && cell.character != L' ')
            return false; // Row has plain default-canvas text alongside inline 40m badge -> preserve badge
        if (!style.inverse && isBlackBg)
            hasBlackBg = true;
    }
    return hasBlackBg;
}

std::pair<QColor, QColor> TerminalView::resolveCellColors(const TerminalAttributes& style,
                                                          const QColor& defaultFg, const QColor& defaultBg,
                                                          bool dark, bool blackCanvasRow, bool* explicitBg) {
    const bool isBlackBg = style.background.kind == TerminalColor::Kind::Indexed && style.background.index == 0;
    const bool normalizeBlackCanvas = !dark && blackCanvasRow && !style.inverse && isBlackBg;
    QColor bg = normalizeBlackCanvas
        ? defaultBg
        : resolveAnsiColor(style.background, defaultBg, dark, false, true);
    QColor fg;
    if (normalizeBlackCanvas) {
        const bool isAnsiWhite = style.foreground.kind == TerminalColor::Kind::Indexed &&
            (style.foreground.index == 7 || style.foreground.index == 15);
        fg = isAnsiWhite ? defaultFg : resolveAnsiColor(style.foreground, defaultFg, false, style.bold, false);
    } else if (style.inverse) {
        const bool bothDefault = style.foreground.kind == TerminalColor::Kind::Default &&
                                 style.background.kind == TerminalColor::Kind::Default;
        fg = bothDefault ? defaultFg : resolveAnsiColor(style.foreground, defaultFg, true, style.bold, false);
        std::swap(fg, bg);
    } else {
        const bool useDarkFgPalette = dark || (style.background.kind != TerminalColor::Kind::Default &&
                                               relativeLuminance(bg) < 0.35);
        fg = resolveAnsiColor(style.foreground, defaultFg, useDarkFgPalette, style.bold, false);
    }
    if (explicitBg)
        *explicitBg = style.inverse || (!normalizeBlackCanvas && style.background.kind != TerminalColor::Kind::Default);
    return {fg, bg};
}

TerminalView::TerminalView() {
    setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton);
    setAcceptHoverEvents(true);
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
    connect(&resizeTimer_, &QTimer::timeout, this, &TerminalView::applyGridResize);
}

void TerminalView::applyGridResize() {
    if (!session_ || !isVisible() || width() <= 0 || height() <= 0) return;
    const int rows = std::max(1, (int(height()) - 32) / rowHeight());
    const int fitCols = std::max(1, (int(width()) - gutter() - 24) / cellWidth());
    const int cols = longLines_ ? std::max(session_->model().Columns(), fitCols) : fitCols;
    session_->resize(cols, rows);
    leftCol_ = std::clamp(leftCol_, 0, maxLeftCol());
    syncScrollState();
    update();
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
    const size_t lastRow = model.DisplayLineCount() - 1;
    const int lastCol = std::max(model.Columns(), int(model.DisplayLine(lastRow).cells.size())) - 1;
    start_ = model.CaptureAnchor(0);
    end_ = model.CaptureAnchor(lastRow, std::max(0, lastCol));
    update();
}

void TerminalView::clearScreen() {
    dismissCard();
    start_.reset();
    end_.reset();
    reading_.reset();
    syncScrollState();
    session_->clearScreen();
}

bool TerminalView::scrolledUp() const {
    return session_ && !session_->model().AlternateScreen() && reading_.has_value() && topLine() < lastTop();
}

void TerminalView::scrollToBottom() {
    if (!session_) return;
    scrollTo(lastTop());
    forceActiveFocus();
}

void TerminalView::syncScrollState() {
    if (reading_ && (!session_ || session_->model().AlternateScreen() || topLine() >= lastTop()))
        reading_.reset();
    const bool now = scrolledUp();
    if (now != wasScrolledUp_) {
        wasScrolledUp_ = now;
        emit scrolledUpChanged();
    }
}

static QString settingsPath() {
    return appDataDirectory() + "/qt-ui.ini";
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
    if (session_->exporting()) {
        emit notice(tr("当前会话正在导出日志"));
        return;
    }
    QPointer<TerminalView> view(this);
    QPointer<TerminalSession> owner(session_);
    const auto address = owner->address();
    QSettings settings(settingsPath(), QSettings::IniFormat);
    QDir folder(settings.value("logDirectory", QDir::homePath()).toString());
    if (!folder.exists()) folder = QDir::home();
    const auto path = QFileDialog::getSaveFileName(nullptr, tr("保存日志"),
        folder.filePath(tr("SerialCtl-会话日志.log")), tr("日志文件 (*.log);;文本文件 (*.txt);;所有文件 (*)"));
    if (path.isEmpty() || !view || !owner || view->session() != owner || !view->isVisible() ||
        address != owner->address()) return;
    if (owner->connected()) {
        owner->startLog(path);
    } else if (!owner->exportLog(path, timestamps_)) {
        emit notice(tr("日志保存失败，请检查文件路径和写入权限"));
    } else {
        emit notice(tr("正在保存终端日志"));
    }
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
    leftCol_ = 0;
    session_ = session;
    if (session_) {
        session_->setLineWrapView(!longLines_);
        connect(session_, &TerminalSession::logOpened, this, [](const QString& directory) {
            QSettings(settingsPath(), QSettings::IniFormat).setValue("logDirectory", directory);
        });
        connect(session_, &TerminalSession::logMessage, this, [this](const QString& text) {
            if (isVisible()) emit notice(text);
        });
        connect(session_, &TerminalSession::modelChanged, this, [this] {
            if (!isVisible()) {
                dirtyWhileHidden_ = true;
                return;
            }
            if (!inspected_.isEmpty() && inspected_!=selectionText()) dismissCard();
            if (!query_.isEmpty() && !searchTimer_.isActive()) searchTimer_.start(160);
            syncScrollState();
            update();
        });
        connect(session_, &TerminalSession::stateChanged, this, [this] {
            if (session_->connecting()) {
                dismissCard();
                reading_.reset();
                start_.reset();
                end_.reset();
            }
            if (!isVisible()) {
                dirtyWhileHidden_ = true;
                return;
            }
            syncScrollState();
            update();
        });
    }
    dirtyWhileHidden_ = false;
    syncScrollState();
    resizeTimer_.start();
    emit sessionChanged();
}

void TerminalView::itemChange(ItemChange change, const ItemChangeData& value) {
    QQuickPaintedItem::itemChange(change, value);
    if (change == ItemVisibleHasChanged && value.boolValue && dirtyWhileHidden_) {
        dirtyWhileHidden_ = false;
        if (session_) {
            if (!inspected_.isEmpty() && inspected_ != selectionText()) dismissCard();
            if (!query_.isEmpty() && !searchTimer_.isActive()) searchTimer_.start(160);
            syncScrollState();
            update();
        }
    }
}

void TerminalView::setDark(bool dark) {
    if (dark_ == dark) return;
    dark_ = dark;
    update();
    emit darkChanged();
}

void TerminalView::setBackground(const QColor& color) {
    if (background_ == color) return;
    background_ = color;
    update();
    emit backgroundChanged();
}

void TerminalView::setScrollThumb(const QColor& color) {
    if (scrollThumb_ == color) return;
    scrollThumb_ = color;
    update();
    emit scrollPaletteChanged();
}

void TerminalView::setScrollThumbHover(const QColor& color) {
    if (scrollThumbHover_ == color) return;
    scrollThumbHover_ = color;
    update();
    emit scrollPaletteChanged();
}

void TerminalView::setScrollThumbPressed(const QColor& color) {
    if (scrollThumbPressed_ == color) return;
    scrollThumbPressed_ = color;
    update();
    emit scrollPaletteChanged();
}

void TerminalView::setLongLines(bool enabled) {
    if (longLines_ == enabled) return;
    longLines_ = enabled;
    if (!longLines_) leftCol_ = 0;
    if (session_) session_->setLineWrapView(!longLines_);
    leftCol_ = std::clamp(leftCol_, 0, maxLeftCol());
    resizeTimer_.start();
    update();
    emit longLinesChanged();
}

void TerminalView::setFontSize(int pixelSize) {
    const int clamped = std::clamp(pixelSize, MinFontSize, MaxFontSize);
    if (fontSize_ == clamped) return;
    fontSize_ = clamped;
    resizeTimer_.stop();
    applyGridResize();
    update();
    emit fontSizeChanged();
}

void TerminalView::setCursorStyle(int style) {
    const int normalized = style == 1 ? 1 : 0;
    if (cursorStyle_ == normalized) return;
    cursorStyle_ = normalized;
    update();
    emit cursorStyleChanged();
}

int TerminalView::visibleColumns() const {
    return std::max(1, (int(width()) - gutter() - (lastTop() ? 20 : 12)) / cellWidth());
}

int TerminalView::maxLeftCol() const {
    if (!longLines_ || !session_ || session_->model().AlternateScreen()) return 0;
    const int maxCols = int(session_->model().MaximumDisplayColumns());
    return std::max(0, maxCols - visibleColumns());
}

void TerminalView::scrollHorizontalTo(int column) {
    const int clamped = std::clamp(column, 0, maxLeftCol());
    if (clamped == leftCol_) return;
    leftCol_ = clamped;
    update();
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
    syncScrollState();
    if (current_ >= 0) emit searchChanged();
    update();
}

TerminalView::Anchor TerminalView::hit(QPointF point) const {
    const auto& model = session_->model();
    const int row = std::clamp((int(point.y()) - 16) / rowHeight(), 0, std::max(0, model.Rows() - 1));
    const size_t lineIdx = size_t(topLine() + row);
    const int maxCols = lineIdx < model.DisplayLineCount()
        ? std::max(model.Columns(), int(model.DisplayLine(lineIdx).cells.size()))
        : model.Columns();
    const int col = std::clamp(leftCol_ + (int(point.x()) - gutter()) / cellWidth(), 0, std::max(0, maxCols - 1));
    return model.CaptureAnchor(lineIdx, col);
}

void TerminalView::paint(QPainter* p) {
    if (!session_) return;
    const auto& baseModel = session_->model();
    std::optional<TerminalModel> preview;
    if (session_->usesLineEditor() && session_->connected() && !reading_ && !session_->draft().Text().empty())
        preview = baseModel.PreviewInput(session_->draft().Text(), session_->draft().Cursor());
    const bool wrapPreview = preview && baseModel.LineWrapView();
    const size_t totalLines = preview
        ? (wrapPreview ? baseModel.HistorySize() : size_t(0)) + preview->DisplayLineCount()
        : baseModel.DisplayLineCount();
    const auto displayLine = [&](size_t i) -> const TerminalLine& {
        if (preview) {
            if (!baseModel.LineWrapView()) return preview->DisplayLine(i);
            if (i >= baseModel.HistorySize()) return preview->DisplayLine(i - baseModel.HistorySize());
        }
        return baseModel.DisplayLine(i);
    };
    const int rows = baseModel.Rows();
    const bool altScreen = baseModel.AlternateScreen();
    const size_t cursorLine = preview
        ? (wrapPreview ? baseModel.HistorySize() : size_t(0)) + preview->CursorDisplayLine()
        : baseModel.CursorDisplayLine();
    const int cursorCol = preview ? preview->CursorColumn() : baseModel.CursorColumn();
    const bool cursorVisible = preview ? preview->CursorVisible() : baseModel.CursorVisible();
    const int maxTop = std::max(0, int(totalLines) - rows);
    const int top = preview ? maxTop : topLine();
    QColor text(dark_ ? "#f5f5f7" : "#25352e");
    QColor base(background_.isValid() ? background_ : QColor(dark_ ? "#141416" : "#ebedf0"));
    QFont font("Consolas");
    font.setStretch(90);
    font.setStyleHint(QFont::Monospace);
    font.setPixelSize(fontSize_);
    QFont stamp = font;
    stamp.setPixelSize(stampPixelSize());
    const int cw = cellWidth();
    const int rh = rowHeight();
    Cell first{}, last{};
    if (start_ && end_) {
        first = baseModel.LocateAnchor(*start_);
        last = baseModel.LocateAnchor(*end_);
        if (first > last) std::swap(first, last);
    }
    const auto spans = matches_ ? TerminalSearchEngine::CollectVisibleHighlights(
        *matches_, current_, top, top + rows) : std::vector<TerminalSearchHighlightSpan>{};
    auto span = spans.begin();
    const int visCols = visibleColumns();
    const size_t maxDisplayCols = preview ? preview->MaximumDisplayColumns() : baseModel.MaximumDisplayColumns();
    const int hMax = (!longLines_ || altScreen) ? 0 : std::max(0, int(maxDisplayCols) - visCols);
    if (preview && hMax > 0) {
        if (cursorCol < leftCol_) leftCol_ = cursorCol;
        else if (cursorCol >= leftCol_ + visCols) leftCol_ = cursorCol - visCols + 1;
    }
    leftCol_ = std::clamp(leftCol_, 0, hMax);
    const QRect contentClip(gutter(), 0, std::max(0, int(width()) - gutter() - (maxTop ? 16 : 4)),
                            std::max(0, int(height()) - (hMax ? 14 : 0)));
    QRgb cachedRawFg = 0, cachedRawBg = 0;
    double cachedRatio = 0.0;
    QColor cachedAdjFg;
    bool hasColorCache = false;
    for (int row = 0; row < rows; ++row) {
        const size_t index = top + row;
        if (index >= totalLines) break;
        const auto& line = displayLine(index);
        const int y = 16 + row * rh;
        if (hMax && y >= contentClip.bottom()) break;
        p->setFont(stamp);
        p->setPen(dark_ ? QColor("#98989d") : QColor("#5c6f66"));
        if (timestamps_ && !altScreen)
            p->drawText(QRect(12, y, gutter() - 20, rh), Qt::AlignVCenter | Qt::AlignLeft,
                        QString::fromStdWString(line.timestamp));
        p->save();
        p->setClipRect(contentClip);
        const bool nonBlackBgRow = !dark_ && !altScreen && rowHasNonBlackExplicitBg(line);
        const bool blackCanvasRow = !dark_ && !altScreen && !nonBlackBgRow && isLightBlackCanvasRow(line);
        const int colStart = std::max(0, leftCol_ - 1);
        const int colEnd = std::min(int(line.cells.size()), leftCol_ + visCols + 2);
        for (int col = colStart; col < colEnd; ++col) {
            const auto& cell = line.cells[col];
            if (cell.continuation) continue;
            const auto& style = cell.attributes;
            const bool selected = start_ && end_ && first <= Cell(index,col) && Cell(index,col) <= last;
            const bool wide = col + 1 < int(line.cells.size()) && line.cells[col+1].continuation;
            QRect rect(gutter() + (col - leftCol_) * cw, y, wide ? cw * 2 : cw, rh);
            const bool trailingErasedBlack = !dark_ && !altScreen && !nonBlackBgRow &&
                !style.inverse && cell.character == L' ' && col >= int(line.used) &&
                style.background.kind == TerminalColor::Kind::Indexed && style.background.index == 0;
            bool explicitBg = false;
            auto [fg, bg] = resolveCellColors(style, text, base, dark_, blackCanvasRow || trailingErasedBlack, &explicitBg);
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
            if (match || selected || explicitBg)
                p->fillRect(rect, bg);
            if (cell.character == L' ') continue;
            if (!match && !selected) {
                const bool concealed = style.foreground.kind != TerminalColor::Kind::Default &&
                                       style.background.kind != TerminalColor::Kind::Default &&
                                       style.foreground == style.background;
                if (!concealed && (style.foreground.kind != TerminalColor::Kind::Default || explicitBg)) {
                    const double minRatio = explicitBg ? 5.5 : 4.5;
                    if (hasColorCache && cachedRawFg == fg.rgba() && cachedRawBg == bg.rgba() && cachedRatio == minRatio) {
                        fg = cachedAdjFg;
                    } else {
                        cachedRawFg = fg.rgba();
                        cachedRawBg = bg.rgba();
                        cachedRatio = minRatio;
                        fg = cachedAdjFg = resolveContrastForeground(fg, bg, minRatio);
                        hasColorCache = true;
                    }
                }
            }
            font.setBold(style.bold);
            font.setUnderline(style.underline);
            p->setFont(font);
            p->setPen(fg);
            p->drawText(rect, Qt::AlignCenter | Qt::TextDontClip, QString::fromWCharArray(&cell.character, 1));
        }
        if (hasActiveFocus() && session_->connected() && index == cursorLine && cursorVisible) {
            const int cx = gutter() + (cursorCol - leftCol_) * cw;
            if (cursorStyle_ == 1)
                p->fillRect(cx, y + 3, 2, std::max(8, rh - 6), text);
            else
                p->fillRect(cx, y + rh - 3, cw, 2, text);
        }
        p->restore();
    }
    if (!inspected_.isEmpty()) {
        const bool warmKhaki = !dark_ && base.isValid() && (base.red() > base.blue() + 6);
        registerCard().paint(*p, registerValue_, dark_, warmKhaki);
    }
    const QColor baseThumb = scrollThumb_.isValid() ? scrollThumb_ : QColor(dark_ ? "#54545a" : "#bfb7a8");
    const QColor hoverThumb = scrollThumbHover_.isValid() ? scrollThumbHover_ : QColor(dark_ ? "#72727a" : "#968e7f");
    const QColor pressThumb = scrollThumbPressed_.isValid() ? scrollThumbPressed_ : QColor(dark_ ? "#8e8e96" : "#6d6659");
    auto paintThumb = [&](const QRectF& rect, bool hovered, bool pressed) {
        QColor c = pressed ? pressThumb : hovered ? hoverThumb : baseThumb;
        c.setAlphaF(pressed ? 1.0 : hovered ? 0.96 : 0.85);
        p->save();
        p->setRenderHint(QPainter::Antialiasing, true);
        p->setPen(Qt::NoPen);
        p->setBrush(c);
        p->drawRoundedRect(rect, 3.0, 3.0);
        p->restore();
    };
    if (maxTop) {
        const int track = std::max(28, int(height()) - (hMax ? 18 : 12));
        const int thumb = std::max(28, track * rows / std::max(1, int(totalLines)));
        const qreal ty = 6.0 + (track - thumb) * double(top) / maxTop;
        paintThumb(QRectF(width() - 9.0, ty, 6.0, thumb), vScrollHover_, scrolling_);
    }
    if (hMax) {
        const int trackLeft = gutter();
        const int trackW = std::max(28, int(width()) - trackLeft - (maxTop ? 16 : 6));
        const int maxCols = std::max(1, int(maxDisplayCols));
        const int thumbW = std::max(28, trackW * visCols / maxCols);
        const qreal tx = trackLeft + (trackW - thumbW) * double(leftCol_) / hMax;
        paintThumb(QRectF(tx, height() - 9.0, thumbW, 6.0), hScrollHover_, hScrolling_);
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
    const bool bracketed = !session_->lineEditorActive() && session_->model().BracketedPaste();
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
    if (session_->lineEditorActive()) session_->insertLineEditor(QString::fromUtf8(data));
    else session_->sendText(data, bracketed);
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
    const int cw = cellWidth();
    const int rh = rowHeight();
    const int x = gutter() + (single ? (first.second - leftCol_) * cw : 0);
    const int y=16+(int(first.first)-top)*rh;
    return RegisterCard::place({int(width()),int(height())},
        {x,y,(single ? last.second-first.second+1 : model.Columns())*cw,int(last.first-first.first+1)*rh});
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

void TerminalView::hoverMoveEvent(QHoverEvent* event) {
    if (!session_) return;
    const QPointF pos = event->posF();
    const bool hasV = lastTop() > 0;
    const bool hasH = maxLeftCol() > 0;
    const bool nextV = hasV && pos.x() >= width() - 14 && (!hasH || pos.y() < height() - 14);
    const bool nextH = !nextV && hasH && pos.y() >= height() - 14 && pos.x() >= gutter();
    if (nextV != vScrollHover_ || nextH != hScrollHover_) {
        vScrollHover_ = nextV;
        hScrollHover_ = nextH;
        update();
    }
}

void TerminalView::hoverLeaveEvent(QHoverEvent*) {
    if (vScrollHover_ || hScrollHover_) {
        vScrollHover_ = false;
        hScrollHover_ = false;
        update();
    }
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
    scrolling_ = lastTop() && event->x() >= width() - 14;
    hScrolling_ = !scrolling_ && maxLeftCol() > 0 && event->y() >= height() - 14 && event->x() >= gutter();
    if (scrolling_ || hScrolling_) {
        mouseMoveEvent(event);
        return;
    }
    start_ = hit(event->localPos());
    end_.reset();
    update();
}

void TerminalView::mouseMoveEvent(QMouseEvent* event) {
    if (cardPressed_) return;
    if (scrolling_) {
        const int hMax = maxLeftCol();
        const int track = std::max(1, int(height()) - (hMax ? 18 : 12));
        scrollTo(qRound(lastTop() * (event->y() - 6.0) / double(track)));
    } else if (hScrolling_) {
        const int trackW = std::max(1, int(width()) - gutter() - (lastTop() ? 16 : 6));
        scrollHorizontalTo(qRound(maxLeftCol() * (event->x() - gutter()) / double(trackW)));
    } else if (!wordSelected_ && start_ && event->buttons().testFlag(Qt::LeftButton)) {
        end_ = hit(event->localPos());
        update();
    }
}

void TerminalView::mouseReleaseEvent(QMouseEvent* event) {
    if (cardPressed_) { cardPressed_=false; return; }
    if (event->button() == Qt::LeftButton && !scrolling_ && !hScrolling_ && !wordSelected_) {
        copy();
        if (end_) inspectSelection();
    }
    wordSelected_ = false;
    const bool wasDragging = scrolling_ || hScrolling_;
    scrolling_ = false;
    hScrolling_ = false;
    if (wasDragging) update();
}

QByteArray TerminalView::wheelSequenceFor(QPointF pos, int angleDeltaY, Qt::KeyboardModifiers modifiers) const {
    if (!session_ || angleDeltaY == 0 || session_->cmd()) return {};
    const auto& model = session_->model();
    if (!model.MouseCaptured() && !model.AlternateScreen()) return {};
    const int col = std::clamp((int(pos.x()) - gutter()) / std::max(1, cellWidth()), 0, std::max(0, model.Columns() - 1));
    const int row = std::clamp((int(pos.y()) - 16) / std::max(1, rowHeight()), 0, std::max(0, model.Rows() - 1));
    const unsigned mods = (modifiers.testFlag(Qt::ShiftModifier) ? 1u : 0u) |
                          (modifiers.testFlag(Qt::AltModifier) ? 2u : 0u) |
                          (modifiers.testFlag(Qt::ControlModifier) ? 4u : 0u);
    auto sequence = model.WheelSequence(angleDeltaY > 0, col, row, mods);
    if (sequence.empty() && model.AlternateScreen())
        sequence = model.KeySequence(angleDeltaY > 0 ? "Up" : "Down", mods);
    return QByteArray::fromStdString(sequence);
}

void TerminalView::wheelEvent(QWheelEvent* event) {
    if (!session_) { event->accept(); return; }
    const int dx = event->angleDelta().x();
    const int dy = event->angleDelta().y();
    const bool ctrl = event->modifiers().testFlag(Qt::ControlModifier);
    const bool shift = event->modifiers().testFlag(Qt::ShiftModifier);
    if (ctrl && !shift) {
        if (dy != 0) {
            const int notches = dy / 120 != 0 ? dy / 120 : (dy > 0 ? 1 : -1);
            const int prev = fontSize_;
            setFontSize(fontSize_ + notches);
            if (fontSize_ != prev) emit fontSizeRequested(fontSize_);
        }
        event->accept();
        return;
    }
    if (dx != 0 && maxLeftCol() > 0) {
        const int step = dx / 24 != 0 ? dx / 24 : (dx > 0 ? 1 : -1);
        scrollHorizontalTo(leftCol_ - step);
        event->accept();
        return;
    }
    if (shift && !ctrl) {
        if (maxLeftCol() > 0 && dy != 0) {
            const int step = dy / 20 != 0 ? dy / 20 : (dy > 0 ? 1 : -1);
            scrollHorizontalTo(leftCol_ - step);
        }
        event->accept();
        return;
    }
    if (dy != 0) {
        const auto& model = session_->model();
        if (!session_->cmd() && (model.MouseCaptured() || model.AlternateScreen())) {
            const QByteArray seq = wheelSequenceFor(event->posF(), dy, event->modifiers());
            if (!seq.isEmpty() && session_->connected()) {
                if ((wheelRemainder_ > 0 && dy < 0) || (wheelRemainder_ < 0 && dy > 0)) wheelRemainder_ = 0;
                wheelRemainder_ += dy;
                int steps = wheelRemainder_ / 120;
                wheelRemainder_ %= 120;
                if (steps == 0 && std::abs(dy) >= 40) {
                    steps = dy > 0 ? 1 : -1;
                    wheelRemainder_ = 0;
                }
                const int repeat = model.MouseTracking() ? 1 : 3;
                for (int count = std::min(std::abs(steps), 8) * repeat; count > 0; --count)
                    session_->send(seq);
            }
            event->accept();
            return;
        }
        scrollTo(topLine() - dy / 40);
    }
    event->accept();
}

void TerminalView::inputMethodEvent(QInputMethodEvent* event) {
    dismissCard();
    if (session_->usesLineEditor()) session_->insertLineEditor(event->commitString());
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
    if (shortcuts_ && shortcuts_->serialF2() && session_->serial() && key == Qt::Key_F2 && !flags &&
        !model.AlternateScreen() && !session_->bootInterruptActive()) {
        if (!event->isAutoRepeat()) session_->sendSerialShortcut();
        return;
    }
    const auto action = shortcuts_ ? shortcuts_->action(key, flags) : TerminalShortcuts::Native;
    if (action != TerminalShortcuts::Native && event->isAutoRepeat()) return;
    switch (action) {
    case TerminalShortcuts::Quote: return emit quoteRequested();
    case TerminalShortcuts::Find: return emit searchRequested();
    case TerminalShortcuts::Save: return toggleLogging();
    case TerminalShortcuts::Open: return openLogFolder();
    case TerminalShortcuts::Timestamp: return emit toggleTimestamps();
    case TerminalShortcuts::Clear: return clearScreen();
    case TerminalShortcuts::Copy:
        if (end_) return copy();
        if (session_->usesLineEditor()) return session_->lineEditorKey(Qt::Key_C, {}, Qt::ControlModifier);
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
    if (session_->usesLineEditor()) {
        start_.reset();
        end_.reset();
        scrollTo(lastTop());
        return session_->lineEditorKey(key, event->text(), flags);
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
        {Qt::Key_Delete,"Delete"}, {Qt::Key_PageUp,"PageUp"}, {Qt::Key_PageDown,"PageDown"},
        {Qt::Key_Up,"Up"}, {Qt::Key_Down,"Down"}, {Qt::Key_Left,"Left"}, {Qt::Key_Right,"Right"},
        {Qt::Key_Home,"Home"}, {Qt::Key_End,"End"},
        {Qt::Key_F1,"F1"}, {Qt::Key_F2,"F2"}, {Qt::Key_F3,"F3"}, {Qt::Key_F4,"F4"},
        {Qt::Key_F5,"F5"}, {Qt::Key_F6,"F6"}, {Qt::Key_F7,"F7"}, {Qt::Key_F8,"F8"},
        {Qt::Key_F9,"F9"}, {Qt::Key_F10,"F10"}, {Qt::Key_F11,"F11"}, {Qt::Key_F12,"F12"}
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
