#pragma once
#include "TerminalSession.h"
#include "TerminalShortcuts.h"
#include "TerminalSearch.h"
#include <QQuickPaintedItem>
#include <QTimer>
#include <optional>

namespace serialctl::qt {

struct RegisterCard;

class TerminalView : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(TerminalSession* session READ session WRITE setSession NOTIFY sessionChanged)
    Q_PROPERTY(TerminalShortcuts* shortcuts MEMBER shortcuts_)
    Q_PROPERTY(bool rightPaste MEMBER rightPaste_)
    Q_PROPERTY(bool timestamps READ timestamps WRITE setTimestamps NOTIFY timestampsChanged)
    Q_PROPERTY(QString searchCount READ searchCount NOTIFY searchChanged)
    Q_PROPERTY(bool matchAtTop READ matchAtTop NOTIFY searchChanged)
    Q_PROPERTY(bool dark READ dark WRITE setDark NOTIFY darkChanged)
    Q_PROPERTY(QColor background READ background WRITE setBackground NOTIFY backgroundChanged)
    Q_PROPERTY(QColor scrollThumb READ scrollThumb WRITE setScrollThumb NOTIFY scrollPaletteChanged)
    Q_PROPERTY(QColor scrollThumbHover READ scrollThumbHover WRITE setScrollThumbHover NOTIFY scrollPaletteChanged)
    Q_PROPERTY(QColor scrollThumbPressed READ scrollThumbPressed WRITE setScrollThumbPressed NOTIFY scrollPaletteChanged)
    Q_PROPERTY(bool longLines READ longLines WRITE setLongLines NOTIFY longLinesChanged)
    Q_PROPERTY(int fontSize READ fontSize WRITE setFontSize NOTIFY fontSizeChanged)
    Q_PROPERTY(int cursorStyle READ cursorStyle WRITE setCursorStyle NOTIFY cursorStyleChanged)
    Q_PROPERTY(bool scrolledUp READ scrolledUp NOTIFY scrolledUpChanged)

public:
    TerminalView();
    ~TerminalView() override;
    bool timestamps() const { return timestamps_; }
    void setTimestamps(bool enabled);
    QString searchCount() const;
    bool matchAtTop() const;
    Q_INVOKABLE void findText(const QString& query);
    Q_INVOKABLE void stepSearch(int delta);
    Q_INVOKABLE void selectAll();
    Q_INVOKABLE void clearScreen();
    Q_INVOKABLE void scrollToBottom();
    Q_INVOKABLE void saveLog();
    Q_INVOKABLE void toggleLogging();
    Q_INVOKABLE void toggleTrace();
    Q_INVOKABLE void openLogFolder();
    Q_INVOKABLE void paste();
    Q_INVOKABLE void copy();
    Q_INVOKABLE QString selectionText() const;
    TerminalSession* session() const { return session_; }
    bool dark() const { return dark_; }
    QColor background() const { return background_; }
    QColor scrollThumb() const { return scrollThumb_; }
    QColor scrollThumbHover() const { return scrollThumbHover_; }
    QColor scrollThumbPressed() const { return scrollThumbPressed_; }
    bool longLines() const { return longLines_; }
    int fontSize() const { return fontSize_; }
    int cursorStyle() const { return cursorStyle_; }
    bool scrolledUp() const;
    void setSession(TerminalSession* session);
    void setDark(bool dark);
    void setBackground(const QColor& color);
    void setScrollThumb(const QColor& color);
    void setScrollThumbHover(const QColor& color);
    void setScrollThumbPressed(const QColor& color);
    void setLongLines(bool enabled);
    void setFontSize(int pixelSize);
    void setCursorStyle(int style);
    static QColor resolveContrastForeground(const QColor& fg, const QColor& bg, double minRatio);
    static QColor resolveAnsiColor(const TerminalColor& color, const QColor& fallback, bool dark, bool bold, bool isBackground);
    static bool isLightBlackCanvasRow(const TerminalLine& line);
    static bool rowHasNonBlackExplicitBg(const TerminalLine& line);
    static std::pair<QColor, QColor> resolveCellColors(const TerminalAttributes& style,
        const QColor& defaultFg, const QColor& defaultBg, bool dark, bool blackCanvasRow, bool* explicitBg = nullptr);
    QByteArray wheelSequenceFor(QPointF pos, int angleDeltaY, Qt::KeyboardModifiers modifiers) const;
    void scrollHorizontalTo(int column);
    int horizontalOffset() const { return leftCol_; }
    int maxHorizontalOffset() const { return maxLeftCol(); }
    void paint(QPainter* painter) override;

signals:
    void searchChanged();
    void searchRequested();
    void quoteRequested();
    void timestampsChanged();
    void toggleTimestamps();
    void menuRequested(qreal x, qreal y);
    void notice(const QString& message);
    void sessionChanged();
    void darkChanged();
    void backgroundChanged();
    void scrollPaletteChanged();
    void longLinesChanged();
    void fontSizeChanged();
    void fontSizeRequested(int pixelSize);
    void cursorStyleChanged();
    void scrolledUpChanged();

protected:
    void itemChange(ItemChange change, const ItemChangeData& value) override;
    void geometryChanged(const QRectF& current, const QRectF& old) override;
    void keyPressEvent(QKeyEvent* event) override;
    void inputMethodEvent(QInputMethodEvent* event) override;
    void hoverMoveEvent(QHoverEvent* event) override;
    void hoverLeaveEvent(QHoverEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    TerminalShortcuts* shortcuts_ = nullptr;
    using Cell = std::pair<size_t, int>;
    using Anchor = TerminalModel::Anchor;
    int topLine() const;
    int lastTop() const;
    int visibleColumns() const;
    int maxLeftCol() const;
    void applyGridResize();
    void scrollTo(int line);
    void syncScrollState();
    Anchor hit(QPointF point) const;
    void inspectSelection();
    void dismissCard();
    RegisterCard registerCard() const;
    bool clickCard(QPoint pos);
    QString inspected_;
    std::uint32_t registerValue_=0;
    bool cardPressed_=false;
    void refreshSearch();
    void acceptSearch();
    void revealMatch();
    QTimer searchTimer_;
    QString query_;
    std::uint64_t generation_ = 0;
    std::shared_ptr<const std::vector<TerminalSearchMatch>> matches_;
    int current_ = -1;
    TerminalSearchWorker searchWorker_;
    TerminalSession* session_ = nullptr;
    QTimer resizeTimer_;
    std::optional<Anchor> reading_, start_, end_;
    bool dark_ = false;
    QColor background_;
    QColor scrollThumb_;
    QColor scrollThumbHover_;
    QColor scrollThumbPressed_;
    bool longLines_ = false;
    int leftCol_ = 0;
    int wheelRemainder_ = 0;
    int fontSize_ = 16;
    int cursorStyle_ = 0;
    bool scrolling_ = false, hScrolling_ = false, wordSelected_ = false;
    bool vScrollHover_ = false, hScrollHover_ = false;
    bool wasScrolledUp_ = false;
    bool dirtyWhileHidden_ = false;
    bool timestamps_ = true, rightPaste_ = true;
    int cellWidth() const { return fontSize_ == 16 ? 9 : std::max(6, qRound(fontSize_ * 9.0 / 16.0)); }
    int rowHeight() const { return fontSize_ == 16 ? 26 : std::max(16, qRound(fontSize_ * 26.0 / 16.0)); }
    int stampPixelSize() const { return fontSize_ == 16 ? 13 : std::max(9, qRound(fontSize_ * 13.0 / 16.0)); }
    int gutter() const { return timestamps_ ? (fontSize_ == 16 ? 104 : std::max(72, qRound(fontSize_ * 104.0 / 16.0))) : 14; }
    static constexpr int MinFontSize = 10;
    static constexpr int MaxFontSize = 32;
};

} // namespace serialctl::qt
