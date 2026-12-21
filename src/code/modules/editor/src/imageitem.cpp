
/*
 * SPDX-FileCopyrightText: (C) 2011 Marco Martin <mart@kde.org>
 * SPDX-FileCopyrightText: (C) 2020 Luca Beltrame <lbeltrame@kde.org>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "imageitem.h"

#include <QPainter>

ImageItem::ImageItem(QQuickItem *parent)
    : QQuickPaintedItem(parent)
    , m_smooth(false)
    , m_fillMode(ImageItem::Stretch)
{
    setFlag(ItemHasContents, true);
}

void ImageItem::setImage(const QImage &image)
{
    bool oldImageNull = m_image.isNull();
    m_image = image;
    updatePaintedRect();
    update();
    Q_EMIT nativeWidthChanged();
    Q_EMIT nativeHeightChanged();
    Q_EMIT imageChanged();
    if (oldImageNull != m_image.isNull()) {
        Q_EMIT nullChanged();
    }
}

QImage ImageItem::image() const
{
    return m_image;
}

void ImageItem::resetImage()
{
    setImage(QImage());
}

int ImageItem::nativeWidth() const
{
    return m_image.size().width() / m_image.devicePixelRatio();
}

int ImageItem::nativeHeight() const
{
    return m_image.size().height() / m_image.devicePixelRatio();
}

ImageItem::FillMode ImageItem::fillMode() const
{
    return m_fillMode;
}

void ImageItem::setFillMode(ImageItem::FillMode mode)
{
    if (mode == m_fillMode) {
        return;
    }

    m_fillMode = mode;
    updatePaintedRect();
    update();
    Q_EMIT fillModeChanged();
}

void ImageItem::beginAnnotation(Tool tool, QPointF point, QColor color)
{
    m_tool = tool;
    m_start = point;
    m_path = QPainterPath(point);
    const auto stroke = qMax(1.0, qMin(nativeWidth(), nativeHeight()) / 300.0);
    const bool highlight = tool == Highlight;
    if (highlight)
        color.setAlpha(110);
    m_pen = QPen(color, highlight ? stroke * 6 : stroke, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
}

void ImageItem::extendAnnotation(QPointF point)
{
    if (m_tool == Pen || m_tool == Highlight) {
        m_path.lineTo(point);
    } else {
        m_path = QPainterPath();
        const auto bounds = QRectF(m_start, point).normalized();
        if (m_tool == Rectangle)
            m_path.addRect(bounds);
        else if (m_tool == Ellipse)
            m_path.addEllipse(bounds);
        else if (m_tool == Arrow) {
            QLineF line(point, m_start);
            m_path.moveTo(m_start);
            m_path.lineTo(point);
            line.setLength(qMin(line.length() / 2, m_pen.widthF() * 6));
            line.setAngle(line.angle() + 30);
            m_path.lineTo(line.p2());
            line.setAngle(line.angle() - 60);
            m_path.moveTo(point);
            m_path.lineTo(line.p2());
        }
    }
    update();
}

QPainterPath ImageItem::annotationPath() const
{
    if (m_tool == Text)
        return m_path;
    if (m_path.isEmpty() && (m_tool == Pen || m_tool == Highlight)) {
        QPainterPath dot;
        dot.addEllipse(m_start, m_pen.widthF() / 2, m_pen.widthF() / 2);
        return dot;
    }
    return QPainterPathStroker(m_pen).createStroke(m_path);
}

void ImageItem::finishAnnotation(ImageDocument *document, const QString &text)
{
    if (m_tool == Text) {
        QFont font;
        font.setPixelSize(qRound(m_pen.widthF() * 8));
        m_path.addText(m_start, font, text);
    }
    if (document && m_tool != Off)
        document->annotate(annotationPath(), m_pen.color());
    cancelAnnotation();
}

void ImageItem::cancelAnnotation()
{
    m_tool = Off;
    m_path = QPainterPath();
    update();
}

void ImageItem::paint(QPainter *painter)
{
    if (m_image.isNull()) {
        return;
    }
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, smooth());
    painter->setRenderHint(QPainter::SmoothPixmapTransform, smooth());

    if (m_fillMode == TileVertically) {
        painter->scale(width() / (qreal)m_image.width(), 1);
    }

    if (m_fillMode == TileHorizontally) {
        painter->scale(1, height() / (qreal)m_image.height());
    }

    if (m_fillMode >= Tile) {
        painter->drawTiledPixmap(m_paintedRect, QPixmap::fromImage(m_image));
    } else {
        painter->drawImage(m_paintedRect, m_image, m_image.rect());
    }

    if (m_tool != Off) {
        painter->setClipRect(m_paintedRect);
        painter->translate(m_paintedRect.topLeft());
        painter->scale(qreal(paintedWidth()) / nativeWidth(), qreal(paintedHeight()) / nativeHeight());
        painter->setRenderHint(QPainter::Antialiasing);
        painter->fillPath(annotationPath(), m_pen.color());
    }
    painter->restore();
}

bool ImageItem::isNull() const
{
    return m_image.isNull();
}

int ImageItem::paintedWidth() const
{
    if (m_image.isNull()) {
        return 0;
    }

    return m_paintedRect.width();
}

int ImageItem::paintedHeight() const
{
    if (m_image.isNull()) {
        return 0;
    }

    return m_paintedRect.height();
}

int ImageItem::verticalPadding() const
{
    if (m_image.isNull()) {
        return 0;
    }

    return (height() - m_paintedRect.height()) / 2;
}

int ImageItem::horizontalPadding() const
{
    if (m_image.isNull()) {
        return 0;
    }

    return (width() - m_paintedRect.width()) / 2;
}

void ImageItem::updatePaintedRect()
{
    if (m_image.isNull()) {
        return;
    }

    QRect sourceRect = m_paintedRect;

    QRect destRect;

    switch (m_fillMode) {
    case PreserveAspectFit: {
        QSize scaled = m_image.size();

        scaled.scale(boundingRect().size().toSize(), Qt::KeepAspectRatio);
        destRect = QRect(QPoint(0, 0), scaled);
        destRect.moveCenter(boundingRect().center().toPoint());
        break;
    }
    case TileVertically: {
        destRect = boundingRect().toRect();
        destRect.setWidth(destRect.width() / (width() / (qreal)m_image.width()));
        break;
    }
    case TileHorizontally: {
        destRect = boundingRect().toRect();
        destRect.setHeight(destRect.height() / (height() / (qreal)m_image.height()));
        break;
    }
    case Stretch:
    case Tile:
    default:
        destRect = boundingRect().toRect();
    }

    if (destRect != sourceRect) {
        m_paintedRect = destRect;
        Q_EMIT paintedHeightChanged();
        Q_EMIT paintedWidthChanged();
        Q_EMIT verticalPaddingChanged();
        Q_EMIT horizontalPaddingChanged();
    }
}

void ImageItem::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry)
{
    QQuickPaintedItem::geometryChange(newGeometry, oldGeometry);
    updatePaintedRect();
}
