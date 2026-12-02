#pragma once

// DashboardModel —— 可拖拽仪表盘的布局模型
//
// 这是 W4 里最能体现 QML 能力的一块（不是 C++）：
//   * 每个 widget 有 {tagId, x, y, w, h, kind} —— 网格坐标，不是像素
//   * QML 侧用 Drag/DropArea 拖动，松手时调用 moveWidget(id, col, row)
//   * 布局整体存 JSONB（app.dashboard.spec），带 version 乐观锁
//
// 为什么用网格坐标而不是像素：
//   窗口大小会变。存像素意味着换台机器就全乱。网格（12 列 × 自适应行高）
//   是响应式布局的标准做法，也是 Grafana / Tableau 的做法。
//
// 持久化：
//   saveLayout() → UPDATE app.dashboard SET spec = $1, version = version + 1
//                  WHERE id = $2 AND version = $3
//   影响行数 0 → 冲突（别人改过），返回 Conflict 让界面提示"重新加载"。

#include "core/result.h"

#include <QAbstractListModel>
#include <QDateTime>
#include <QJsonObject>
#include <QVariantList>

#include <QtQml>

namespace ip {
class PgPool;
}

class DashboardModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int columns READ columns CONSTANT)
    Q_PROPERTY(bool dirty READ dirty NOTIFY dirtyChanged)
    Q_PROPERTY(QString dashboardName READ dashboardName NOTIFY dashboardNameChanged)

public:
    enum Roles {
        WidgetIdRole = Qt::UserRole + 1,
        TagIdRole,
        KindRole,       // "trend" | "gauge" | "value"
        TitleRole,
        ColRole,
        RowRole,
        ColSpanRole,
        RowSpanRole,
    };
    Q_ENUM(Roles)

    enum WidgetKind { Trend = 0, Gauge = 1, ValueCard = 2 };
    Q_ENUM(WidgetKind)

    explicit DashboardModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    bool setData(const QModelIndex &index, const QVariant &value, int role) override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;

    int count() const { return m_widgets.size(); }
    static constexpr int columns() { return 12; }
    bool dirty() const { return m_dirty; }
    QString dashboardName() const { return m_name; }

    void setPool(ip::PgPool *pool) { m_pool = pool; }

    // QML 命令
    Q_INVOKABLE void addWidget(qint64 tagId, const QString &title, int kind);
    Q_INVOKABLE void removeWidget(int row);
    // 拖动结束：更新网格坐标并吸附
    Q_INVOKABLE void moveWidget(int row, int col, int rowIdx, int colSpan, int rowSpan);
    Q_INVOKABLE void setWidgetSpan(int row, int colSpan, int rowSpan);

    // 持久化
    Q_INVOKABLE bool load(int dashboardId = 1);
    Q_INVOKABLE bool save();
    Q_INVOKABLE void resetToDefault();

signals:
    void countChanged();
    void dirtyChanged();
    void dashboardNameChanged();
    void saveSucceeded();
    void saveFailed(const QString &message);

private:
    struct Widget {
        int id = 0;
        qint64 tagId = 0;
        QString kind;
        QString title;
        int col = 0;
        int row = 0;
        int colSpan = 4;
        int rowSpan = 1;
    };

    int indexOfId(int widgetId) const;
    QJsonObject toJson() const;
    bool fromJson(const QJsonObject &obj);
    void markDirty();
    int nextWidgetId() const;

    QVector<Widget> m_widgets;
    int m_dashboardId = 1;
    QString m_name = QStringLiteral("默认看板");
    int m_version = 0;
    bool m_dirty = false;
    ip::PgPool *m_pool = nullptr;
};
