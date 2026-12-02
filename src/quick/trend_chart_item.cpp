#include "quick/trend_chart_item.h"

#include <QPainter>
#include <QPainterPath>
#include <QVariantList>

#include <algorithm>

namespace ip {

TrendChartItem::TrendChartItem(QQuickItem *parent)
    : QQuickPaintedItem(parent)
{
    // 抗锯齿 + 不做离屏缓存（数据每帧都变，缓存反而浪费）
    setAntialiasing(true);
    setRenderTarget(QQuickPaintedItem::FramebufferObject);
    setOpaquePainting(false);
    setFlag(QQuickItem::ItemHasContents, true);
}

void TrendChartItem::setMaxPoints(int n)
{
    n = std::max(2, std::min(100000, n));
    if (m_maxPoints == n)
        return;
    m_maxPoints = n;
    trimToMax();
    emit maxPointsChanged();
}

void TrendChartItem::setYMin(qreal v)
{
    if (qFuzzyCompare(m_yMin, v))
        return;
    m_yMin = v;
    emit yMinChanged();
    update();
}

void TrendChartItem::setYMax(qreal v)
{
    if (qFuzzyCompare(m_yMax, v))
        return;
    m_yMax = v;
    emit yMaxChanged();
    update();
}

void TrendChartItem::setAutoScale(bool on)
{
    if (m_autoScale == on)
        return;
    m_autoScale = on;
    emit autoScaleChanged();
    if (on)
        recomputeRange();
}

void TrendChartItem::setLineColor(const QColor &c)
{
    if (m_lineColor == c)
        return;
    m_lineColor = c;
    emit lineColorChanged();
    update();
}

void TrendChartItem::setFillColor(const QColor &c)
{
    if (m_fillColor == c)
        return;
    m_fillColor = c;
    emit fillColorChanged();
    update();
}

void TrendChartItem::setUnit(const QString &u)
{
    if (m_unit == u)
        return;
    m_unit = u;
    emit unitChanged();
    update();
}

void TrendChartItem::appendValues(const QVariantList &values)
{
    if (values.isEmpty())
        return;

    const int before = m_points.size();
    m_points.reserve(m_points.size() + values.size());
    for (const QVariant &v : values)
        m_points.append(v.toReal());

    trimToMax();

    const qreal last = m_points.isEmpty() ? 0.0 : m_points.last();
    if (!qFuzzyCompare(m_currentValue, last)) {
        m_currentValue = last;
        emit currentValueChanged();
    }

    if (m_autoScale)
        recomputeRange();

    if (m_points.size() != before)
        emit pointCountChanged();

    // 只触发一次重绘。注意：这是 v1 的成本所在 ——
    // 30Hz 调用意味着每秒 30 次 QPainter 光栅化 + 纹理上传。
    update();
}

void TrendChartItem::setValues(const QVariantList &v)
{
    // 数据没变就不重建（QML 绑定可能因其他属性变化重复求值）
    if (v == m_valuesCache)
        return;
    m_valuesCache = v;
    setSeries(v);
    emit valuesChanged();
}

void TrendChartItem::setSeries(const QVariantList &values)
{
    m_points.clear();
    m_points.reserve(values.size());
    for (const QVariant &v : values)
        m_points.append(v.toReal());

    const qreal last = m_points.isEmpty() ? 0.0 : m_points.last();
    if (!qFuzzyCompare(m_currentValue, last)) {
        m_currentValue = last;
        emit currentValueChanged();
    }

    if (m_autoScale)
        recomputeRange();

    emit pointCountChanged();
    update();
}

void TrendChartItem::clear()
{
    if (m_points.isEmpty())
        return;
    m_points.clear();
    m_currentValue = 0.0;
    emit currentValueChanged();
    emit pointCountChanged();
    update();
}

void TrendChartItem::trimToMax()
{
    const int excess = m_points.size() - m_maxPoints;
    if (excess > 0)
        m_points.remove(0, excess);
}

void TrendChartItem::recomputeRange()
{
    if (m_points.isEmpty()) {
        m_yMin = 0.0;
        m_yMax = 1.0;
        emit yMinChanged();
        emit yMaxChanged();
        return;
    }

    auto mm = std::minmax_element(m_points.constBegin(), m_points.constEnd());
    qreal lo = *mm.first;
    qreal hi = *mm.second;

    // 全平的数据（如开关量）也要有可视高度
    if (qFuzzyCompare(lo, hi)) {
        lo -= 1.0;
        hi += 1.0;
    }

    // 上下留 8% 边距，避免曲线贴边
    const qreal pad = (hi - lo) * 0.08;
    lo -= pad;
    hi += pad;

    if (!qFuzzyCompare(m_yMin, lo)) {
        m_yMin = lo;
        emit yMinChanged();
    }
    if (!qFuzzyCompare(m_yMax, hi)) {
        m_yMax = hi;
        emit yMaxChanged();
    }
}

void TrendChartItem::paint(QPainter *painter)
{
    painter->setRenderHint(QPainter::Antialiasing, true);

    const QRectF r = contentsBoundingRect();
    if (r.width() < 4 || r.height() < 4)
        return;

    // ---- 网格 ----
    QPen gridPen(QColor(0x30, 0x36, 0x3d, 0x80));
    gridPen.setWidthF(1.0);
    painter->setPen(gridPen);

    const int hLines = 4;
    for (int i = 1; i < hLines; ++i) {
        const qreal y = r.top() + r.height() * i / hLines;
        painter->drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
    }

    if (m_points.size() < 2)
        return;

    // ---- 坐标映射 ----
    const qreal range = m_yMax - m_yMin;
    const qreal safeRange = qFuzzyIsNull(range) ? 1.0 : range;
    const qreal stepX = r.width() / static_cast<qreal>(m_maxPoints - 1);
    // 数据从右往左排（最新的在右边），这样滚动时视觉上是从右向左推进
    const int n = m_points.size();
    const qreal xStart = r.right() - (n - 1) * stepX;

    auto toY = [&](qreal v) {
        const qreal t = (v - m_yMin) / safeRange;
        return r.bottom() - t * r.height();
    };

    // ---- 构造路径 ----
    QPainterPath line;
    line.moveTo(xStart, toY(m_points.at(0)));
    for (int i = 1; i < n; ++i)
        line.lineTo(xStart + i * stepX, toY(m_points.at(i)));

    // ---- 填充区 ----
    QPainterPath fill = line;
    fill.lineTo(xStart + (n - 1) * stepX, r.bottom());
    fill.lineTo(xStart, r.bottom());
    fill.closeSubpath();
    painter->fillPath(fill, m_fillColor);

    // ---- 曲线 ----
    QPen linePen(m_lineColor);
    linePen.setWidthF(1.6);
    linePen.setJoinStyle(Qt::RoundJoin);
    linePen.setCapStyle(Qt::RoundCap);
    painter->setPen(linePen);
    painter->drawPath(line);

    // ---- 当前值端点 ----
    const QPointF head(xStart + (n - 1) * stepX, toY(m_points.last()));
    painter->setBrush(m_lineColor);
    painter->setPen(Qt::NoPen);
    painter->drawEllipse(head, 3.0, 3.0);

    // ---- Y 轴刻度（右对齐，小字）----
    QFont f = painter->font();
    f.setPixelSize(10);
    painter->setFont(f);
    painter->setPen(QColor(0x6e, 0x76, 0x81));
    painter->drawText(QRectF(r.left() + 2, r.top() + 2, 80, 14),
                      Qt::AlignLeft | Qt::AlignTop,
                      QString::number(m_yMax, 'f', 1));
    painter->drawText(QRectF(r.left() + 2, r.bottom() - 16, 80, 14),
                      Qt::AlignLeft | Qt::AlignBottom,
                      QString::number(m_yMin, 'f', 1));
}

} // namespace ip
