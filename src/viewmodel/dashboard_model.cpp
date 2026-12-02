#include "viewmodel/dashboard_model.h"

#include "core/logging.h"
#include "data/pg_connection.h"
#include "data/pg_pool.h"
#include "data/pg_result.h"

#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>

DashboardModel::DashboardModel(QObject *parent)
    : QAbstractListModel(parent)
{
    resetToDefault();
}

int DashboardModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_widgets.size();
}

QVariant DashboardModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_widgets.size())
        return {};

    const Widget &w = m_widgets.at(index.row());
    switch (role) {
    case WidgetIdRole: return w.id;
    case TagIdRole:    return w.tagId;
    case KindRole:     return w.kind;
    case TitleRole:    return w.title;
    case ColRole:      return w.col;
    case RowRole:      return w.row;
    case ColSpanRole:  return w.colSpan;
    case RowSpanRole:  return w.rowSpan;
    default:           return {};
    }
}

QHash<int, QByteArray> DashboardModel::roleNames() const
{
    return {
        {WidgetIdRole, "widgetId"},
        {TagIdRole,    "tagId"},
        {KindRole,     "kind"},
        {TitleRole,    "title"},
        {ColRole,      "col"},
        {RowRole,      "row"},
        {ColSpanRole,  "colSpan"},
        {RowSpanRole,  "rowSpan"},
    };
}

bool DashboardModel::setData(const QModelIndex &index, const QVariant &value, int role)
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_widgets.size())
        return false;

    Widget &w = m_widgets[index.row()];
    switch (role) {
    case TitleRole:
        if (w.title == value.toString())
            return false;
        w.title = value.toString();
        break;
    case ColRole:
        w.col = value.toInt();
        break;
    case RowRole:
        w.row = value.toInt();
        break;
    case ColSpanRole:
        w.colSpan = std::max(1, std::min(columns(), value.toInt()));
        break;
    case RowSpanRole:
        w.rowSpan = std::max(1, value.toInt());
        break;
    default:
        return false;
    }

    emit dataChanged(index, index, {role});
    markDirty();
    return true;
}

Qt::ItemFlags DashboardModel::flags(const QModelIndex &index) const
{
    if (!index.isValid())
        return Qt::NoItemFlags;
    return Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable;
}

void DashboardModel::addWidget(qint64 tagId, const QString &title, int kind)
{
    // 找一个空位：简单做法是放在当前行数之后
    int maxRow = 0;
    for (const Widget &w : m_widgets)
        maxRow = std::max(maxRow, w.row + w.rowSpan);

    const int row = m_widgets.size();
    beginInsertRows(QModelIndex(), row, row);

    Widget w;
    w.id = nextWidgetId();
    w.tagId = tagId;
    w.title = title;
    w.kind = (kind == Gauge) ? QStringLiteral("gauge")
                             : (kind == ValueCard) ? QStringLiteral("value")
                                                   : QStringLiteral("trend");
    w.col = (m_widgets.size() % 3) * 4;   // 每行 3 个，每个 4 列宽
    w.row = maxRow;
    w.colSpan = 4;
    w.rowSpan = 1;
    m_widgets.append(w);

    endInsertRows();
    emit countChanged();
    markDirty();
}

void DashboardModel::removeWidget(int row)
{
    if (row < 0 || row >= m_widgets.size())
        return;

    beginRemoveRows(QModelIndex(), row, row);
    m_widgets.remove(row);
    endRemoveRows();
    emit countChanged();
    markDirty();
}

void DashboardModel::moveWidget(int row, int col, int rowIdx, int colSpan, int rowSpan)
{
    if (row < 0 || row >= m_widgets.size())
        return;

    Widget &w = m_widgets[row];
    // 网格吸附：col 限制在 [0, columns - colSpan]
    const int span = std::max(1, std::min(columns(), colSpan > 0 ? colSpan : w.colSpan));
    w.colSpan = span;
    w.rowSpan = std::max(1, rowSpan > 0 ? rowSpan : w.rowSpan);
    w.col = std::max(0, std::min(columns() - w.colSpan, col));
    w.row = std::max(0, rowIdx);

    const QModelIndex idx = index(row, 0);
    emit dataChanged(idx, idx, {ColRole, RowRole, ColSpanRole, RowSpanRole});
    markDirty();
}

void DashboardModel::setWidgetSpan(int row, int colSpan, int rowSpan)
{
    moveWidget(row, m_widgets.value(row).col, m_widgets.value(row).row, colSpan, rowSpan);
}

int DashboardModel::indexOfId(int widgetId) const
{
    for (int i = 0; i < m_widgets.size(); ++i) {
        if (m_widgets.at(i).id == widgetId)
            return i;
    }
    return -1;
}

int DashboardModel::nextWidgetId() const
{
    int maxId = 0;
    for (const Widget &w : m_widgets)
        maxId = std::max(maxId, w.id);
    return maxId + 1;
}

void DashboardModel::markDirty()
{
    if (m_dirty)
        return;
    m_dirty = true;
    emit dirtyChanged();
}

void DashboardModel::resetToDefault()
{
    beginResetModel();
    m_widgets.clear();

    // 默认布局：3 个趋势图 + 3 个数值卡
    struct Def { qint64 tagId; const char *title; const char *kind; int col; int row; int span; };
    const Def defs[] = {
        {1,  "温度趋势",   "trend", 0, 0, 4},
        {2,  "压力趋势",   "trend", 4, 0, 4},
        {3,  "转速趋势",   "trend", 8, 0, 4},
        {4,  "电流",       "value", 0, 1, 2},
        {5,  "电压",       "value", 2, 1, 2},
        {6,  "振动",       "value", 4, 1, 2},
        {7,  "流量",       "value", 6, 1, 2},
        {8,  "液位",       "value", 8, 1, 2},
        {9,  "功率",       "value", 10, 1, 2},
    };

    int id = 1;
    for (const Def &d : defs) {
        Widget w;
        w.id = id++;
        w.tagId = d.tagId;
        w.title = QString::fromUtf8(d.title);
        w.kind = QString::fromLatin1(d.kind);
        w.col = d.col;
        w.row = d.row;
        w.colSpan = d.span;
        w.rowSpan = 1;
        m_widgets.append(w);
    }
    endResetModel();

    m_name = QStringLiteral("默认看板");
    m_version = 0;
    m_dirty = false;
    emit countChanged();
    emit dashboardNameChanged();
    emit dirtyChanged();
}

QJsonObject DashboardModel::toJson() const
{
    QJsonArray arr;
    for (const Widget &w : m_widgets) {
        QJsonObject o;
        o.insert(QStringLiteral("id"), w.id);
        o.insert(QStringLiteral("tagId"), static_cast<double>(w.tagId));
        o.insert(QStringLiteral("kind"), w.kind);
        o.insert(QStringLiteral("title"), w.title);
        o.insert(QStringLiteral("col"), w.col);
        o.insert(QStringLiteral("row"), w.row);
        o.insert(QStringLiteral("colSpan"), w.colSpan);
        o.insert(QStringLiteral("rowSpan"), w.rowSpan);
        arr.append(o);
    }

    QJsonObject root;
    root.insert(QStringLiteral("name"), m_name);
    root.insert(QStringLiteral("columns"), columns());
    root.insert(QStringLiteral("widgets"), arr);
    return root;
}

bool DashboardModel::fromJson(const QJsonObject &obj)
{
    const QJsonArray arr = obj.value(QStringLiteral("widgets")).toArray();
    if (arr.isEmpty())
        return false;

    beginResetModel();
    m_widgets.clear();
    for (const QJsonValue &v : arr) {
        const QJsonObject o = v.toObject();
        Widget w;
        w.id = o.value(QStringLiteral("id")).toInt();
        w.tagId = static_cast<qint64>(o.value(QStringLiteral("tagId")).toDouble());
        w.kind = o.value(QStringLiteral("kind")).toString();
        w.title = o.value(QStringLiteral("title")).toString();
        w.col = o.value(QStringLiteral("col")).toInt();
        w.row = o.value(QStringLiteral("row")).toInt();
        w.colSpan = std::max(1, std::min(columns(), o.value(QStringLiteral("colSpan")).toInt(4)));
        w.rowSpan = std::max(1, o.value(QStringLiteral("rowSpan")).toInt(1));
        m_widgets.append(w);
    }
    endResetModel();

    m_name = obj.value(QStringLiteral("name")).toString(QStringLiteral("默认看板"));
    emit countChanged();
    emit dashboardNameChanged();
    return true;
}

bool DashboardModel::load(int dashboardId)
{
    if (!m_pool) {
        emit saveFailed(QStringLiteral("数据库未连接"));
        return false;
    }

    auto leaseResult = m_pool->acquire();
    if (!leaseResult) {
        emit saveFailed(leaseResult.error().message);
        return false;
    }
    auto lease = leaseResult.take();

    auto r = lease->exec(
        QStringLiteral("SELECT spec::text, version FROM app.dashboard WHERE id = $1"),
        {dashboardId});
    if (!r) {
        emit saveFailed(r.error().message);
        return false;
    }

    if (r.value().rowCount() == 0) {
        // 没有记录：用默认布局，首次 save 时 INSERT
        resetToDefault();
        m_dashboardId = dashboardId;
        return true;
    }

    const QJsonDocument doc = QJsonDocument::fromJson(r.value().text(0, 0).toUtf8());
    if (!doc.isObject()) {
        emit saveFailed(QStringLiteral("看板 JSON 解析失败"));
        return false;
    }

    if (!fromJson(doc.object())) {
        resetToDefault();
    }

    m_dashboardId = dashboardId;
    m_version = r.value().toInt(0, 1);
    m_dirty = false;
    emit dirtyChanged();
    qCInfo(ip::lcUi) << "dashboard loaded, version" << m_version;
    return true;
}

bool DashboardModel::save()
{
    if (!m_pool) {
        emit saveFailed(QStringLiteral("数据库未连接"));
        return false;
    }

    auto leaseResult = m_pool->acquire();
    if (!leaseResult) {
        emit saveFailed(leaseResult.error().message);
        return false;
    }
    auto lease = leaseResult.take();

    const QByteArray spec = QJsonDocument(toJson()).toJson(QJsonDocument::Compact);

    // UPSERT + 乐观锁：
    //   首次插入（version=0），之后每次要求 version 匹配。
    //   ON CONFLICT 里用 WHERE 条件判断版本，不匹配则什么也不做 → 影响行数 0。
    auto r = lease->exec(
        QStringLiteral(R"SQL(
INSERT INTO app.dashboard (id, name, spec, version)
VALUES ($1, $2, $3::jsonb, 1)
ON CONFLICT (id) DO UPDATE
   SET spec = EXCLUDED.spec,
       name = EXCLUDED.name,
       version = app.dashboard.version + 1,
       updated_at = now()
 WHERE app.dashboard.version = $4
RETURNING version
)SQL"),
        {m_dashboardId, m_name, spec, m_version});

    if (!r) {
        emit saveFailed(r.error().message);
        return false;
    }

    if (r.value().rowCount() == 0) {
        // 冲突：别人改过
        emit saveFailed(QStringLiteral("看板已被其他会话修改，请重新加载后再保存"));
        qCWarning(ip::lcUi) << "dashboard save conflict, local version" << m_version;
        return false;
    }

    m_version = r.value().toInt(0, 0);
    m_dirty = false;
    emit dirtyChanged();
    emit saveSucceeded();
    qCInfo(ip::lcUi) << "dashboard saved, new version" << m_version;
    return true;
}
