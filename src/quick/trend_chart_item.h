#pragma once

// TrendChartItem —— 实时曲线（v1：QQuickPaintedItem）
//
// 这是刻意的"性能基线版本"：
//   v1 用 QPainter 逐帧画到 QImage，再整张上传成纹理。
//   优点是实现简单、API 友好；缺点是每次重绘都要 CPU 光栅化 + 纹理上传。
//
//   W6 会把它改写成 QQuickItem + QSGGeometryNode（直接写顶点缓冲，
//   零拷贝、GPU 绘制），并用 QML Profiler 给出 v1 → v2 的帧耗时对比。
//   保留 v1 的价值在于：没有基线就没有"优化了多少"的说服力。
//
// 数据通路：
//   采集 → AcquisitionService::snapshotReady → TagValueModel
//        → QML 调用 appendValues([...]) → 环形缓冲 → update() → paint()

#include <QQuickPaintedItem>
#include <QVector>

namespace ip {

class TrendChartItem : public QQuickPaintedItem
{
    Q_OBJECT
    Q_PROPERTY(int maxPoints READ maxPoints WRITE setMaxPoints NOTIFY maxPointsChanged)
    Q_PROPERTY(qreal yMin READ yMin WRITE setYMin NOTIFY yMinChanged)
    Q_PROPERTY(qreal yMax READ yMax WRITE setYMax NOTIFY yMaxChanged)
    Q_PROPERTY(bool autoScale READ autoScale WRITE setAutoScale NOTIFY autoScaleChanged)
    Q_PROPERTY(QColor lineColor READ lineColor WRITE setLineColor NOTIFY lineColorChanged)
    Q_PROPERTY(QColor fillColor READ fillColor WRITE setFillColor NOTIFY fillColorChanged)
    Q_PROPERTY(QString unit READ unit WRITE setUnit NOTIFY unitChanged)
    Q_PROPERTY(qreal currentValue READ currentValue NOTIFY currentValueChanged)
    Q_PROPERTY(int pointCount READ pointCount NOTIFY pointCountChanged)

    // 整体替换的数据源（历史模式）。QML 直接绑定数组，C++ 侧转成内部缓冲。
    Q_PROPERTY(QVariantList values READ values WRITE setValues NOTIFY valuesChanged)

public:
    explicit TrendChartItem(QQuickItem *parent = nullptr);

    void paint(QPainter *painter) override;

    int maxPoints() const { return m_maxPoints; }
    void setMaxPoints(int n);

    qreal yMin() const { return m_yMin; }
    void setYMin(qreal v);
    qreal yMax() const { return m_yMax; }
    void setYMax(qreal v);

    bool autoScale() const { return m_autoScale; }
    void setAutoScale(bool on);

    QColor lineColor() const { return m_lineColor; }
    void setLineColor(const QColor &c);
    QColor fillColor() const { return m_fillColor; }
    void setFillColor(const QColor &c);

    QString unit() const { return m_unit; }
    void setUnit(const QString &u);

    qreal currentValue() const { return m_currentValue; }
    int pointCount() const { return m_points.size(); }

    QVariantList values() const { return m_valuesCache; }
    void setValues(const QVariantList &v);

    // QML 调用：追加一批点（实时模式）
    Q_INVOKABLE void appendValues(const QVariantList &values);
    // QML 调用：整体替换（历史模式，来自降采样查询）
    Q_INVOKABLE void setSeries(const QVariantList &values);
    Q_INVOKABLE void clear();

signals:
    void maxPointsChanged();
    void yMinChanged();
    void yMaxChanged();
    void autoScaleChanged();
    void lineColorChanged();
    void fillColorChanged();
    void unitChanged();
    void currentValueChanged();
    void pointCountChanged();
    void valuesChanged();

private:
    void recomputeRange();
    void trimToMax();

    QVector<qreal> m_points;
    QVariantList m_valuesCache;   // 绑定数据源的副本，避免每次读都重建
    int m_maxPoints = 300;
    qreal m_yMin = 0.0;
    qreal m_yMax = 100.0;
    bool m_autoScale = true;
    QColor m_lineColor{0x2f, 0x81, 0xf7};
    QColor m_fillColor{0x2f, 0x81, 0xf7, 0x22};
    QString m_unit;
    qreal m_currentValue = 0.0;
};

} // namespace ip
