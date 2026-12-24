#pragma once
#include <QColor>
#include <QPainter>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGRenderNode>
#include <QSGRendererInterface>
#include <cmath>

namespace serialctl::qt {

class RoundedBoxNode final : public QSGRenderNode {
public:
    QQuickWindow* window = nullptr;
    QRectF bounds;
    QColor color{Qt::transparent};
    QColor borderColor{Qt::transparent};
    qreal borderWidth = 1.0;
    qreal radius = 0.0;

    RenderingFlags flags() const override {
        return BoundedRectRendering;
    }

    QRectF rect() const override {
        return bounds.isEmpty() ? bounds : bounds.adjusted(-1.0, -1.0, 1.0, 1.0);
    }

    void render(const RenderState* state) override {
        if (!window || bounds.width() <= 0.0 || bounds.height() <= 0.0) return;
        if (state && state->clipRegion() && state->clipRegion()->isEmpty()) return;
        auto* iface = window->rendererInterface();
        if (!iface) return;
        auto* painter = static_cast<QPainter*>(iface->getResource(window, QSGRendererInterface::PainterResource));
        if (!painter || !painter->device()) return;

        painter->setOpacity(inheritedOpacity());
        painter->setCompositionMode(QPainter::CompositionMode_SourceOver);
        if (state && state->clipRegion() && !state->clipRegion()->isEmpty()) {
            painter->setClipRegion(*state->clipRegion(), Qt::ReplaceClip);
        }

        const qreal dpr = painter->device()->devicePixelRatioF() > 0.0
            ? painter->device()->devicePixelRatioF() : 1.0;
        const QTransform world = matrix() ? matrix()->toTransform() : QTransform();
        const bool drawBorder = borderWidth > 0.0 && borderColor.alpha() > 0;
        const bool drawFill = color.alpha() > 0;
        if (!drawBorder && !drawFill) return;

        painter->setRenderHint(QPainter::Antialiasing, true);

        if (world.type() <= QTransform::TxScale) {
            const QPointF p0 = world.map(bounds.topLeft()) * dpr;
            const QPointF p1 = world.map(bounds.bottomRight()) * dpr;
            const int x0 = qRound(qMin(p0.x(), p1.x()));
            const int y0 = qRound(qMin(p0.y(), p1.y()));
            const int x1 = qRound(qMax(p0.x(), p1.x()));
            const int y1 = qRound(qMax(p0.y(), p1.y()));
            if (x1 <= x0 || y1 <= y0) return;

            painter->setTransform(QTransform::fromScale(1.0 / dpr, 1.0 / dpr));
            const qreal w = qreal(x1 - x0);
            const qreal h = qreal(y1 - y0);
            const qreal scale = qMin(std::abs(world.m11()), std::abs(world.m22()));
            const qreal r = qBound(0.0, radius * scale * dpr, qMin(w, h) * 0.5);
            const qreal bw = drawBorder ? qMax(1.0, qreal(qRound(borderWidth * scale * dpr))) : 0.0;

            if (bw > 0.0) {
                const qreal half = bw * 0.5;
                const QRectF strokeRect(x0 + half, y0 + half, qMax(0.0, w - bw), qMax(0.0, h - bw));
                const qreal sr = qMax(0.0, r - half);
                painter->setBrush(drawFill ? QBrush(color) : Qt::NoBrush);
                painter->setPen(QPen(borderColor, bw, Qt::SolidLine, Qt::FlatCap, Qt::RoundJoin));
                if (sr > 0.0) painter->drawRoundedRect(strokeRect, sr, sr);
                else painter->drawRect(strokeRect);
            } else {
                painter->setPen(Qt::NoPen);
                painter->setBrush(color);
                const QRectF fillRect(x0, y0, w, h);
                if (r > 0.0) painter->drawRoundedRect(fillRect, r, r);
                else painter->drawRect(fillRect);
            }
        } else {
            painter->setTransform(world, false);
            const qreal r = qBound(0.0, radius, qMin(bounds.width(), bounds.height()) * 0.5);
            if (drawBorder) {
                const qreal half = borderWidth * 0.5;
                const QRectF strokeRect = bounds.adjusted(half, half, -half, -half);
                const qreal sr = qMax(0.0, r - half);
                painter->setBrush(drawFill ? QBrush(color) : Qt::NoBrush);
                painter->setPen(QPen(borderColor, borderWidth, Qt::SolidLine, Qt::FlatCap, Qt::RoundJoin));
                if (sr > 0.0) painter->drawRoundedRect(strokeRect, sr, sr);
                else painter->drawRect(strokeRect);
            } else {
                painter->setPen(Qt::NoPen);
                painter->setBrush(color);
                if (r > 0.0) painter->drawRoundedRect(bounds, r, r);
                else painter->drawRect(bounds);
            }
        }
    }
};

class RoundedBox : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(QColor color READ color WRITE setColor NOTIFY colorChanged)
    Q_PROPERTY(QColor borderColor READ borderColor WRITE setBorderColor NOTIFY borderColorChanged)
    Q_PROPERTY(qreal borderWidth READ borderWidth WRITE setBorderWidth NOTIFY borderWidthChanged)
    Q_PROPERTY(qreal radius READ radius WRITE setRadius NOTIFY radiusChanged)

    QColor color_{Qt::transparent};
    QColor borderColor_{Qt::transparent};
    qreal borderWidth_ = 1.0;
    qreal radius_ = 0.0;

public:
    explicit RoundedBox(QQuickItem* parent = nullptr) : QQuickItem(parent) {
        setFlag(ItemHasContents, true);
    }

    QColor color() const { return color_; }
    void setColor(const QColor& c) {
        if (color_ == c) return;
        color_ = c;
        emit colorChanged();
        update();
    }

    QColor borderColor() const { return borderColor_; }
    void setBorderColor(const QColor& c) {
        if (borderColor_ == c) return;
        borderColor_ = c;
        emit borderColorChanged();
        update();
    }

    qreal borderWidth() const { return borderWidth_; }
    void setBorderWidth(qreal w) {
        if (qFuzzyCompare(borderWidth_ + 1.0, w + 1.0)) return;
        borderWidth_ = w;
        emit borderWidthChanged();
        update();
    }

    qreal radius() const { return radius_; }
    void setRadius(qreal r) {
        if (qFuzzyCompare(radius_ + 1.0, r + 1.0)) return;
        radius_ = r;
        emit radiusChanged();
        update();
    }

protected:
    void geometryChanged(const QRectF& newGeometry, const QRectF& oldGeometry) override {
        QQuickItem::geometryChanged(newGeometry, oldGeometry);
        update();
    }

    QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData*) override {
        if (width() <= 0.0 || height() <= 0.0) {
            delete oldNode;
            return nullptr;
        }
        auto* node = static_cast<RoundedBoxNode*>(oldNode);
        if (!node) node = new RoundedBoxNode;
        node->window = window();
        node->bounds = QRectF(0.0, 0.0, width(), height());
        node->color = color_;
        node->borderColor = borderColor_;
        node->borderWidth = borderWidth_;
        node->radius = radius_;
        node->markDirty(QSGNode::DirtyForceUpdate | QSGNode::DirtyGeometry | QSGNode::DirtyMaterial);
        return node;
    }

signals:
    void colorChanged();
    void borderColorChanged();
    void borderWidthChanged();
    void radiusChanged();
};

} // namespace serialctl::qt
