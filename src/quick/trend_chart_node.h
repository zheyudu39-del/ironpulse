#pragma once

// TrendChartNode —— 曲线 v2：直接操作 Qt Quick Scene Graph
//
// 与 v1（QQuickPaintedItem）的本质区别：
//
//   v1:  QPainter 在 CPU 上把整条曲线光栅化到 QImage
//        → 每帧一次 10000×300 像素的软件绘制
//        → 再把整张图上传成 OpenGL 纹理
//        → 带宽 = 宽×高×4 字节/帧
//
//   v2:  构造顶点数组（每个点一个顶点），直接交给 GPU
//        → 复用 QSGGeometry，只更新顶点缓冲
//        → 无光栅化、无纹理上传
//        → 带宽 = 点数 × 顶点大小
//
// 10 万点时的差距：v1 每帧要画 10 万个线段，v2 只是 10 万个顶点的 memcpy。
//
// 关键 API：
//   updatePaintNode() 在**渲染线程**执行，不能访问 GUI 线程正在改的数据。
//   所以数据用 shared_ptr<const> 不可变快照 + 原子交换传递。
//
// 顶点布局：
//   线：GL_LINE_STRIP，n 个顶点
//   填充：GL_TRIANGLE_STRIP，2n 个顶点（每个点上下两个）
//   为了简化，v2 只画线 + 用半透明粗线模拟填充效果。

#include <QAtomicPointer>
#include <QQuickItem>
#include <QVector>

class QSGNode;

namespace ip {

// 渲染线程读取的不可变快照
struct ChartSnapshot {
    QVector<float> xs;      // 归一化到 [0,1] 的 x 坐标
    QVector<float> ys;      // 归一化到 [0,1] 的 y 坐标（0 在底部）
    float yMin = 0.0f;
    float yMax = 1.0f;
};

class TrendChartNode : public QQuickItem
{
    Q_OBJECT
    Q_PROPERTY(int maxPoints READ maxPoints WRITE setMaxPoints NOTIFY maxPointsChanged)
    Q_PROPERTY(QColor lineColor READ lineColor WRITE setLineColor NOTIFY lineColorChanged)
    Q_PROPERTY(qreal currentValue READ currentValue NOTIFY currentValueChanged)
    Q_PROPERTY(QVariantList values READ values WRITE setValues NOTIFY valuesChanged)
    Q_PROPERTY(qreal yMin READ yMin NOTIFY yMinChanged)
    Q_PROPERTY(qreal yMax READ yMax NOTIFY yMaxChanged)
    Q_PROPERTY(int pointCount READ pointCount NOTIFY pointCountChanged)

public:
    explicit TrendChartNode(QQuickItem *parent = nullptr);
    ~TrendChartNode() override;

    int maxPoints() const { return m_maxPoints; }
    void setMaxPoints(int n);

    QColor lineColor() const { return m_lineColor; }
    void setLineColor(const QColor &c);

    qreal currentValue() const { return m_currentValue; }
    qreal yMin() const { return m_yMin; }
    qreal yMax() const { return m_yMax; }
    int pointCount() const { return m_valuesCache.size(); }

    QVariantList values() const { return m_valuesCache; }
    void setValues(const QVariantList &v);

    Q_INVOKABLE void clear();

signals:
    void maxPointsChanged();
    void lineColorChanged();
    void currentValueChanged();
    void valuesChanged();
    void yMinChanged();
    void yMaxChanged();
    void pointCountChanged();

protected:
    // 在渲染线程调用
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;

private:
    void rebuildSnapshot();

    QVector<qreal> m_points;
    QVariantList m_valuesCache;
    int m_maxPoints = 10000;
    QColor m_lineColor{0x3f, 0xb9, 0x50};
    qreal m_currentValue = 0.0;
    qreal m_yMin = 0.0;
    qreal m_yMax = 1.0;

    // 跨线程传递：GUI 线程写，渲染线程读。
    //
    // 踩过的坑（崩溃 0xc0000005，启动 11 秒后必现）：
    //   最初这里放的是 QSharedPointer<const ChartSnapshot>，两个线程直接
    //   copy-assign / copy-construct 同一个 QSharedPointer 对象。
    //   QSharedPointer 的引用计数是原子的，但**指针本身不是**：
    //   一边在赋值（写 m_snapshot.d），一边在拷贝（读 m_snapshot.d），
    //   就是标准的 data race —— 读到半个指针直接访问违例。
    //   当时注释里写"update() 已经建立了内存屏障"，这是错的：
    //   屏障保证的是可见性，不保证互斥。
    //
    // 现在改成 QAtomicPointer 存裸指针，手动管生命周期：
    //   * GUI 线程 createSnapshot() 时构造新对象，用 exchange 换出旧指针，
    //     然后把旧指针挂到 retire 列表（不能立刻 delete —— 渲染线程可能还在用）
    //   * 渲染线程 fetchAcquire 取指针，只读，不参与释放
    //   * 真正释放发生在下一次 GUI 线程调用时（此时上一帧的渲染早已结束）
    //
    // 这是 Qt 官方推荐的"场景图跨线程传数据"写法，比加锁快，
    // 也比 QSharedPointer 裸传安全。
    QAtomicPointer<const ChartSnapshot> m_snapshot{nullptr};
    // 上一帧被换下来的快照，延迟到下次 GUI 线程调用时释放
    QVector<const ChartSnapshot *> m_retiredSnapshots;
};

} // namespace ip
