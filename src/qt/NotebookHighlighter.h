#pragma once
#include <QColor>
#include <QObject>
#include <QPointer>
#include <QQuickTextDocument>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>
#ifdef Q_OS_WIN
#include "../app/CommandDocument.h"
#endif

namespace serialctl::qt {

class NotebookSyntaxHighlighter : public QSyntaxHighlighter {
public:
    explicit NotebookSyntaxHighlighter(QTextDocument* doc, const QColor& commentColor)
        : QSyntaxHighlighter(doc), commentColor_(commentColor) {}

    void setCommentColor(const QColor& color) {
        if (commentColor_ == color) return;
        commentColor_ = color;
        rehighlight();
    }

protected:
    void highlightBlock(const QString& text) override {
        if (text.isEmpty() || !commentColor_.isValid()) return;
#ifdef Q_OS_WIN
        const std::wstring w = text.toStdWString();
        const size_t col = serialctl::FindCommandRemark(w);
        if (col == std::wstring_view::npos || col >= size_t(text.size())) return;
        QTextCharFormat fmt;
        fmt.setForeground(commentColor_);
        setFormat(int(col), text.size() - int(col), fmt);
#else
        Q_UNUSED(text);
#endif
    }

private:
    QColor commentColor_;
};

class NotebookHighlighter : public QObject {
    Q_OBJECT
    Q_PROPERTY(QQuickTextDocument* target READ target WRITE setTarget NOTIFY targetChanged)
    Q_PROPERTY(QColor commentColor READ commentColor WRITE setCommentColor NOTIFY commentColorChanged)
public:
    explicit NotebookHighlighter(QObject* parent = nullptr) : QObject(parent) {}

    QQuickTextDocument* target() const { return target_; }
    void setTarget(QQuickTextDocument* doc) {
        if (target_ == doc) return;
        if (highlighter_) {
            delete highlighter_;
            highlighter_ = nullptr;
        }
        target_ = doc;
        if (target_ && target_->textDocument()) {
            highlighter_ = new NotebookSyntaxHighlighter(target_->textDocument(), commentColor_);
        }
        emit targetChanged();
    }

    QColor commentColor() const { return commentColor_; }
    void setCommentColor(const QColor& color) {
        if (commentColor_ == color) return;
        commentColor_ = color;
        if (highlighter_) highlighter_->setCommentColor(color);
        emit commentColorChanged();
    }

signals:
    void targetChanged();
    void commentColorChanged();

private:
    QPointer<QQuickTextDocument> target_;
    QPointer<NotebookSyntaxHighlighter> highlighter_;
    QColor commentColor_{QStringLiteral("#6e6e73")};
};

} // namespace serialctl::qt
