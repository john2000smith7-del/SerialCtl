#pragma once
#include "TerminalSession.h"
#include <QQuickPaintedItem>
#include <QTimer>
#include <optional>

namespace serialctl::qt {

class TerminalView : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(TerminalSession* session READ session WRITE setSession NOTIFY sessionChanged)
    Q_PROPERTY(bool dark READ dark WRITE setDark NOTIFY darkChanged)

public:
    TerminalView();
    TerminalSession* session() const { return session_; }
    bool dark() const { return dark_; }
    void setSession(TerminalSession* session);
    void setDark(bool dark);
    void paint(QPainter* painter) override;

signals:
    void sessionChanged();
    void darkChanged();

protected:
    void geometryChanged(const QRectF& current, const QRectF& old) override;
    void keyPressEvent(QKeyEvent* event) override;
    void inputMethodEvent(QInputMethodEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    using Cell = std::pair<size_t, int>;
    using Anchor = TerminalModel::Anchor;
    int topLine() const;
    int lastTop() const;
    void scrollTo(int line);
    Anchor hit(QPointF point) const;
    void paste();
    void copy();
    TerminalSession* session_ = nullptr;
    QTimer resizeTimer_;
    std::optional<Anchor> reading_, start_, end_;
    bool dark_ = false;
    bool scrolling_ = false;
    static constexpr int Gutter = 134;
    static constexpr int Row = 26;
    static constexpr int CellWidth = 9;
};

} // namespace serialctl::qt
