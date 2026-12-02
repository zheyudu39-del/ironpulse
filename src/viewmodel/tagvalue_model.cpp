#include "viewmodel/tagvalue_model.h"

#include "service/acquisition_service.h"

TagValueModel::TagValueModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int TagValueModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_rows.size();
}

QVariant TagValueModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size())
        return {};

    const Row &r = m_rows.at(index.row());
    switch (role) {
    case TagIdRole:      return r.tagId;
    case CodeRole:       return r.code;
    case NameRole:       return r.name;
    case UnitRole:       return r.unit;
    case ValueRole:      return r.value;
    case QualityRole:    return static_cast<int>(r.quality);
    case QualityTextRole: return QString::fromLatin1(ip::qualityName(r.quality));
    case RangeLowRole:   return r.rangeLow;
    case RangeHighRole:  return r.rangeHigh;
    case InRangeRole:    return r.value >= r.rangeLow && r.value <= r.rangeHigh;
    default:             return {};
    }
}

QHash<int, QByteArray> TagValueModel::roleNames() const
{
    return {
        {TagIdRole,       "tagId"},
        {CodeRole,        "code"},
        {NameRole,        "name"},
        {UnitRole,        "unit"},
        {ValueRole,       "value"},
        {QualityRole,     "quality"},
        {QualityTextRole, "qualityText"},
        {RangeLowRole,    "rangeLow"},
        {RangeHighRole,   "rangeHigh"},
        {InRangeRole,     "inRange"},
    };
}

void TagValueModel::setDeviceIndex(qint64 idx)
{
    if (m_deviceIndex == idx)
        return;
    m_deviceIndex = idx;
    emit deviceIndexChanged();
}

void TagValueModel::setSelectedTagId(int id)
{
    if (m_selectedTagId == id)
        return;
    m_selectedTagId = id;

    // 切换点位时，把已缓存的历史立即转成 QVariantList，
    // 曲线不用等下一次采样就能显示出来
    const auto it = m_history.constFind(id);
    QVariantList list;
    if (it != m_history.constEnd()) {
        list.reserve(it.value().size());
        for (qreal v : it.value())
            list.append(v);
    }
    m_selectedHistory = list;

    emit selectedTagIdChanged();
    emit selectedHistoryChanged();
}

void TagValueModel::bindTo(ip::AcquisitionService *service)
{
    m_service = service;
    if (!m_service)
        return;

    connect(m_service, &ip::AcquisitionService::snapshotReady,
            this, &TagValueModel::onSnapshot);
}

void TagValueModel::configure(const QVariantList &tagIds,
                              const QVariantList &codes,
                              const QVariantList &names,
                              const QVariantList &units,
                              const QVariantList &ranges)
{
    beginResetModel();
    m_rows.clear();
    m_tagToRow.clear();

    // 不要写 std::min({a,b,c,d,e})。
    // MSVC 19.40+ 的初始化列表重载会走 std::_Min_element_vectorized，
    // 那是 STL 内部的向量化实现，没有导出符号 —— 一旦这个 .obj 被链进
    // 静态库再被别的 target 引用，就报 LNK2019 __std_min_element_4i。
    // 二元重载是 inline 的，不经过那条路径。
    const int n = std::min(std::min(tagIds.size(), codes.size()),
                           std::min(std::min(names.size(), units.size()),
                                    ranges.size()));
    m_rows.reserve(n);
    for (int i = 0; i < n; ++i) {
        Row r;
        r.tagId = tagIds.at(i).toLongLong();
        r.code = codes.at(i).toString();
        r.name = names.at(i).toString();
        r.unit = units.at(i).toString();

        // ranges 是 QML 里的 [[lo,hi], ...]，元素是 QVariantList 或 JS 数组
        const QVariantList range = ranges.at(i).toList();
        if (range.size() >= 2) {
            r.rangeLow = range.at(0).toDouble();
            r.rangeHigh = range.at(1).toDouble();
        } else {
            r.rangeLow = 0.0;
            r.rangeHigh = 1.0;
        }

        m_tagToRow.insert(r.tagId, m_rows.size());
        m_rows.append(r);
    }
    endResetModel();
    emit countChanged();
}

int TagValueModel::indexOfTag(qint64 tagId) const
{
    return m_tagToRow.value(tagId, -1);
}

void TagValueModel::onSnapshot(const QVector<ip::SnapshotEntry> &entries)
{
    // 一次快照包含所有设备的所有点位，这里只挑出属于自己的
    for (const ip::SnapshotEntry &e : entries) {
        const int row = indexOfTag(e.tagId.value);
        if (row < 0)
            continue;

        Row &r = m_rows[row];
        const bool valueChanged = !qFuzzyCompare(r.value, e.value);
        const bool qualityChanged = r.quality != e.quality;

        if (!valueChanged && !qualityChanged)
            continue;

        r.value = e.value;
        r.quality = e.quality;

        // 维护历史缓冲（曲线数据源）
        if (valueChanged) {
            auto &hist = m_history[r.tagId];
            hist.append(e.value);
            if (hist.size() > kHistorySize)
                hist.remove(0, hist.size() - kHistorySize);

            auto &spark = m_spark[r.tagId];
            spark.append(e.value);
            if (spark.size() > kSparkSize)
                spark.remove(0, spark.size() - kSparkSize);

            if (r.tagId == m_selectedTagId) {
                QVariantList list;
                list.reserve(hist.size());
                for (qreal v : hist)
                    list.append(v);
                m_selectedHistory = list;
            }
        }

        // 只发变化的 role —— 这是 QML 列表性能的关键
        const QModelIndex idx = index(row, 0);
        QVector<int> roles;
        if (valueChanged) {
            roles << ValueRole << InRangeRole;
        }
        if (qualityChanged) {
            roles << QualityRole << QualityTextRole;
        }
        emit dataChanged(idx, idx, roles);
    }

    // 每帧最多发一次信号（不是每个点位一次）
    if (!m_history.isEmpty()) {
        if (!m_selectedHistory.isEmpty())
            emit selectedHistoryChanged();

        QVariantMap sparkMap;
        for (auto it = m_spark.constBegin(); it != m_spark.constEnd(); ++it) {
            QVariantList vals;
            vals.reserve(it.value().size());
            for (qreal v : it.value())
                vals.append(v);
            sparkMap.insert(QString::number(it.key()), vals);
        }
        m_sparkHistory = sparkMap;
        emit sparkHistoryChanged();
    }
}
