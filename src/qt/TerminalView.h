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
    Q_INVOKABLE void saveLog();
    Q_INVOKABLE void toggleLogging();
    Q_INVOKABLE void toggleTrace();
    Q_INVOKABLE void openLogFolder();
    Q_INVOKABLE void paste();
    Q_INVOKABLE void copy();
    Q_INVOKABLE QString selectionText() const;
    Q_INVOKABLE QString monitorText() const;
    TerminalSession* session() const { return session_; }
    bool dark() const { return dark_; }
    void setSession(TerminalSession* session);
    void setDark(bool dark);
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

protected:
    void geometryChanged(const QRectF& current, const QRectF& old) override;
    void keyPressEvent(QKeyEvent* event) override;
    void inputMethodEvent(QInputMethodEvent* event) override;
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
    void scrollTo(int line);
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
    bool scrolling_ = false, wordSelected_ = false;
    bool timestamps_ = true, rightPaste_ = true;
    int gutter() const { return timestamps_ ? 134 : 14; }
    static constexpr int Row = 26;
    static constexpr int CellWidth = 9;
};

} // namespace serialctl::qt
