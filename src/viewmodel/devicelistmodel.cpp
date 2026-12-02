#include "viewmodel/devicelistmodel.h"

#include "service/acquisition_service.h"

DeviceListModel::DeviceListModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int DeviceListModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid())
        return 0;
    return m_rows.size();
}

QVariant DeviceListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size())
        return {};

    const Row &row = m_rows.at(index.row());
    switch (role) {
    case IdRole:         return QVariant::fromValue(row.id.value);
    case CodeRole:       return row.code;
    case NameRole:       return row.name;
    case StateRole:      return static_cast<int>(row.state);
    case StateTextRole:  return QString::fromLatin1(ip::connStateName(row.state));
    case TagCountRole:   return row.tagCount;
    case LastUpdateRole: return row.lastUpdate;
    case SampleRateRole: return row.sampleRate;
    default:             return {};
    }
}

QHash<int, QByteArray> DeviceListModel::roleNames() const
{
    return {
        {IdRole,         "deviceId"},
        {CodeRole,       "code"},
        {NameRole,       "name"},
        {StateRole,      "state"},
        {StateTextRole,  "stateText"},
        {TagCountRole,   "tagCount"},
        {LastUpdateRole, "lastUpdate"},
        {SampleRateRole, "sampleRate"},
    };
}

int DeviceListModel::onlineCount() const
{
    int n = 0;
    for (const Row &r : m_rows) {
        if (r.state == ip::ConnState::Online)
            ++n;
    }
    return n;
}

void DeviceListModel::bindTo(ip::AcquisitionService *service)
{
    m_service = service;
    if (!m_service)
        return;

    // 跨线程信号：采集线程发 → 模型在 GUI 线程收（AutoConnection 自动转 Queued）
    connect(m_service, &ip::AcquisitionService::deviceStateChanged,
            this, &DeviceListModel::onDeviceStateChanged);
}

void DeviceListModel::appendDevice(ip::DeviceId id, const QString &code,
                                   const QString &name, int tagCount)
{
    const int row = m_rows.size();
    beginInsertRows(QModelIndex(), row, row);

    Row r;
    r.id = id;
    r.code = code;
    r.name = name;
    r.tagCount = tagCount;
    m_rows.append(r);

    endInsertRows();
    emit countChanged();
}

void DeviceListModel::clear()
{
    if (m_rows.isEmpty())
        return;
    beginResetModel();
    m_rows.clear();
    endResetModel();
    emit countChanged();
    emit statsChanged();
}

int DeviceListModel::indexOfId(ip::DeviceId id) const
{
    for (int i = 0; i < m_rows.size(); ++i) {
        if (m_rows.at(i).id == id)
            return i;
    }
    return -1;
}

void DeviceListModel::onDeviceStateChanged(ip::DeviceId id, ip::ConnState state,
                                           const QString &reason)
{
    Q_UNUSED(reason)

    const int row = indexOfId(id);
    if (row < 0)
        return;

    if (m_rows.at(row).state == state)
        return;

    m_rows[row].state = state;
    m_rows[row].lastUpdate = QDateTime::currentDateTime();

    // 只发变化的 role，不要发整个 range —— 这是 QML 列表性能的关键
    const QModelIndex idx = index(row, 0);
    emit dataChanged(idx, idx, {StateRole, StateTextRole, LastUpdateRole});
    emit statsChanged();
}
