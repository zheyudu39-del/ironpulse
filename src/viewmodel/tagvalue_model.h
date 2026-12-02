#pragma once

// TagValueModel —— 单台设备的 10 个点位实时值
//
// 数据来源：AcquisitionService::snapshotReady（30Hz）
// 模型只在 GUI 线程被修改，符合 QAbstractListModel 的线程约束。
//
// 性能要点：
//   * dataChanged 只发变化的 role，不发整个 range
//   * 值变化用 qFuzzyCompare 过滤，避免无意义的重绘
//   * 30Hz 下 10 行 × 每行 1 次 dataChanged = 300 次/秒，可接受；
//     若点位上百则应改为"批量刷新"（每 100ms 合并一次）

#include "core/domain.h"
// SnapshotEntry 定义在这里，槽签名需要完整类型
#include "service/acquisition_service.h"

#include <QAbstractListModel>
#include <QHash>

#include <QtQml>

class TagValueModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(qint64 deviceIndex READ deviceIndex WRITE setDeviceIndex NOTIFY deviceIndexChanged)
    // 选中点位的最近 N 个采样值（供 QML 曲线直接绑定）
    Q_PROPERTY(int selectedTagId READ selectedTagId WRITE setSelectedTagId
               NOTIFY selectedTagIdChanged)
    Q_PROPERTY(QVariantList selectedHistory READ selectedHistory NOTIFY selectedHistoryChanged)
    // 每个点位最近 60 个值，键是 tagId 字符串（供 Sparkline）
    Q_PROPERTY(QVariantMap sparkHistory READ sparkHistory NOTIFY sparkHistoryChanged)

public:
    enum Roles {
        TagIdRole = Qt::UserRole + 1,
        CodeRole,
        NameRole,
        UnitRole,
        ValueRole,
        QualityRole,
        QualityTextRole,
        RangeLowRole,
        RangeHighRole,
        InRangeRole,
    };
    Q_ENUM(Roles)

    explicit TagValueModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return m_rows.size(); }
    qint64 deviceIndex() const { return m_deviceIndex; }
    void setDeviceIndex(qint64 idx);

    int selectedTagId() const { return m_selectedTagId; }
    void setSelectedTagId(int id);
    QVariantList selectedHistory() const { return m_selectedHistory; }
    QVariantMap sparkHistory() const { return m_sparkHistory; }

    // 由 main() 注入
    void bindTo(ip::AcquisitionService *service);

    // 声明本设备包含哪些点位（tagId 的编码规则：deviceIndex * 100 + slot + 1）
    //
    // 两个必须注意的点：
    //   1. Q_INVOKABLE 不能漏。漏掉的症状不是"静默失败"，而是 QML 抛 TypeError
    //      并中断同一函数里后续语句，表现为整页空白 —— 这个坑踩过两次。
    //   2. 参数必须是 QML 能转换的类型。ip::TagId 是强类型结构体，
    //      QML 传 [1,2,3] 这样的数字数组不会自动转换，调用直接失败。
    //      所以对外用 QVariantList，在 .cpp 里显式转成 TagId。
    Q_INVOKABLE void configure(const QVariantList &tagIds,
                   const QVariantList &codes,
                   const QVariantList &names,
                   const QVariantList &units,
                   const QVariantList &ranges);

signals:
    void countChanged();
    void deviceIndexChanged();
    void selectedTagIdChanged();
    void selectedHistoryChanged();
    void sparkHistoryChanged();

private slots:
    void onSnapshot(const QVector<ip::SnapshotEntry> &entries);

private:
    struct Row {
        qint64 tagId = 0;
        QString code;
        QString name;
        QString unit;
        double value = 0.0;
        ip::Quality quality = ip::Quality::Bad;
        double rangeLow = 0.0;
        double rangeHigh = 0.0;
    };

    int indexOfTag(qint64 tagId) const;

    QVector<Row> m_rows;
    QHash<qint64, int> m_tagToRow;
    qint64 m_deviceIndex = 0;
    ip::AcquisitionService *m_service = nullptr;

    // 曲线数据：每个点位保留最近 kHistorySize 个值
    static constexpr int kHistorySize = 120;
    static constexpr int kSparkSize = 60;
    QHash<qint64, QVector<qreal>> m_history;
    QHash<qint64, QVector<qreal>> m_spark;
    int m_selectedTagId = 0;
    QVariantList m_selectedHistory;
    QVariantMap m_sparkHistory;
};
