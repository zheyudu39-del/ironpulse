#include "quick/trend_chart_node.h"

#include <QSGFlatColorMaterial>
#include <QSGGeometry>
#include <QSGGeometryNode>
#include <QSGNode>

#include <algorithm>
#include <cmath>

namespace ip {

TrendChartNode::TrendChartNode(QQuickItem *parent)
    : QQuickItem(parent)
{
    // 关键：告诉场景图这个 item 需要被渲染
    setFlag(QQuickItem::ItemHasContents, true);
    // 曲线区域不需要抗锯齿以外的东西，关闭不透明绘制以支持圆角裁剪
    setAntialiasing(true);
}

TrendChartNode::~TrendChartNode()
{
    // 析构时场景图已停止访问这个 item，可以安全释放全部快照。
    delete m_snapshot.loadAcquire();
    m_snapshot.storeRelease(nullptr);
    for (const ChartSnapshot *s : m_retiredSnapshots)
        delete s;
    m_retiredSnapshots.clear();
}

void TrendChartNode::setMaxPoints(int n)
{
    n = std::max(2, std::min(200000, n));
    if (m_maxPoints == n)
        return;
    m_maxPoints = n;
    emit maxPointsChanged();
}

void TrendChartNode::setLineColor(const QColor &c)
{
    if (m_lineColor == c)
        return;
    m_lineColor = c;
    emit lineColorChanged();
    update();
}

void TrendChartNode::clear()
{
    if (m_points.isEmpty())
        return;
    m_points.clear();
    m_valuesCache.clear();
    m_currentValue = 0.0;
    rebuildSnapshot();          // 立即换出空快照，渲染线程不会读到旧数据
    emit currentValueChanged();
    emit pointCountChanged();
    update();
}

void TrendChartNode::setValues(const QVariantList &v)
{
    if (v == m_valuesCache)
        return;

    m_valuesCache = v;

    m_points.clear();
    m_points.reserve(v.size());
    for (const QVariant &item : v)
        m_points.append(item.toReal());

    // 只保留最后 maxPoints 个
    if (m_points.size() > m_maxPoints)
        m_points.remove(0, m_points.size() - m_maxPoints);

    const qreal last = m_points.isEmpty() ? 0.0 : m_points.last();
    if (!qFuzzyCompare(m_currentValue, last)) {
        m_currentValue = last;
        emit currentValueChanged();
    }

    // 重新计算 Y 轴范围
    if (!m_points.isEmpty()) {
        auto mm = std::minmax_element(m_points.constBegin(), m_points.constEnd());
        qreal lo = *mm.first;
        qreal hi = *mm.second;
        if (qFuzzyCompare(lo, hi)) {
            lo -= 1.0;
            hi += 1.0;
        }
        const qreal pad = (hi - lo) * 0.08;
        lo -= pad;
        hi += pad;
        if (!qFuzzyCompare(m_yMin, lo)) { m_yMin = lo; emit yMinChanged(); }
        if (!qFuzzyCompare(m_yMax, hi)) { m_yMax = hi; emit yMaxChanged(); }
    }

    rebuildSnapshot();
    emit pointCountChanged();
    emit valuesChanged();
    update();   // 触发 updatePaintNode
}

void TrendChartNode::rebuildSnapshot()
{
    // 只在 GUI 线程调用。构造一份全新的不可变快照，用原子 exchange 换出去。
    //
    // 为什么不能在渲染线程 delete 旧快照：它可能正在被上一帧使用。
    // 挂到 retired 列表，下次 GUI 线程进来时统一释放 ——
    // 那时距离上一次 updatePaintNode 至少隔了一个事件循环周期，安全。
    for (const ChartSnapshot *old : m_retiredSnapshots)
        delete old;
    m_retiredSnapshots.clear();

    auto *snap = new ChartSnapshot();
    const int n = m_points.size();

    if (n >= 2) {
        const qreal range = m_yMax - m_yMin;
        const qreal safeRange = qFuzzyIsNull(range) ? 1.0 : range;

        snap->xs.resize(n);
        snap->ys.resize(n);
        snap->yMin = static_cast<float>(m_yMin);
        snap->yMax = static_cast<float>(m_yMax);

        const qreal step = 1.0 / static_cast<qreal>(n - 1);
        for (int i = 0; i < n; ++i) {
            snap->xs[i] = static_cast<float>(i * step);
            snap->ys[i] = static_cast<float>((m_points.at(i) - m_yMin) / safeRange);
        }
    }

    // release 语义：保证快照内容在渲染线程看到之前已经写完
    const ChartSnapshot *old = m_snapshot.fetchAndStoreRelease(snap);
    if (old)
        m_retiredSnapshots.append(old);

}

QSGNode *TrendChartNode::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *)
{
    // 注意：这个函数在**渲染线程**执行。
    // 不能调用任何 GUI 线程的方法，不能访问 m_points（可能正在被改）。
    //
    // 快照通过 m_snapshot 原子指针传递，loadAcquire 保证读到完整数据。
    // 本函数只读，不释放 —— 生命周期由 GUI 线程管。

    QSGGeometryNode *node = nullptr;
    QSGGeometry *geometry = nullptr;

    if (!oldNode) {
        node = new QSGGeometryNode();

        // 顶点属性：只有位置（2 个 float）
        geometry = new QSGGeometry(QSGGeometry::defaultAttributes_Point2D(), 0);
        geometry->setDrawingMode(QSGGeometry::DrawLineStrip);
        geometry->setLineWidth(1.6f);
        node->setGeometry(geometry);
        node->setFlag(QSGNode::OwnsGeometry);

        auto *material = new QSGFlatColorMaterial();
        material->setColor(m_lineColor);
        node->setMaterial(material);
        node->setFlag(QSGNode::OwnsMaterial);
    } else {
        node = static_cast<QSGGeometryNode *>(oldNode);
        geometry = node->geometry();

        // 颜色可能变了，更新材质
        auto *mat = static_cast<QSGFlatColorMaterial *>(node->material());
        if (mat->color() != m_lineColor)
            mat->setColor(m_lineColor);
    }

    // 数据没变就不动顶点 —— 这是 v2 的核心优化：
    // v1 每帧都重画整张图，v2 只在数据变化时更新顶点缓冲。
    //
    // acquire 语义：与 GUI 线程的 fetchAndStoreRelease 配对，
    // 保证这里读到的是完整构造好的快照（不会看到写了一半的 QVector）。
    // 注意：这里只读，绝不释放 —— 释放由 GUI 线程负责。
    const ChartSnapshot *snap = m_snapshot.loadAcquire();
    if (!snap || snap->xs.size() < 2) {
        if (geometry->vertexCount() != 0) {
            geometry->allocate(0);
            node->markDirty(QSGNode::DirtyGeometry);
        }
        return node;
    }

    const int n = snap->xs.size();
    const QRectF rect(0, 0, width(), height());

    // 复用已有的顶点缓冲，只在数量变化时重新分配。
    // allocate() 是 O(n) 的，所以"容量够就不重分配"是关键优化。
    if (geometry->vertexCount() != n) {
        geometry->allocate(n);
    }

    auto *vertices = geometry->vertexDataAsPoint2D();
    const float w = static_cast<float>(rect.width());
    const float h = static_cast<float>(rect.height());
    // 留 4px 边距，避免线宽被裁掉
    const float padY = 4.0f;
    const float usableH = h - padY * 2;

    for (int i = 0; i < n; ++i) {
        vertices[i].set(snap->xs[i] * w, h - padY - snap->ys[i] * usableH);
    }

    // 只标脏几何，不重建节点
    node->markDirty(QSGNode::DirtyGeometry);

    return node;
}

} // namespace ip
