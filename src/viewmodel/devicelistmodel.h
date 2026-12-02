#pragma once

// DeviceListModel —— 设备列表，暴露给 QML 的 ListView
//
// QAbstractListModel 的要点（面试必答）：
//   * roleNames() 定义 QML 里能访问的字段名
//   * beginInsertRows/endInsertRows 必须成对，否则视图会崩
//   * dataChanged 只发变化的 role 列表，不要发整个 range
//   * 跨线程不能直接改模型：本类只在 GUI 线程被修改，
//     采集线程的结果通过 signal → queued 连接回投

#include "core/domain.h"

#include <QAbstractListModel>

// QML_ELEMENT 定义在 QtQml/qqml.h
#include <QtQml>

namespace ip {
class AcquisitionService;
}

class DeviceListModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int onlineCount READ onlineCount NOTIFY statsChanged)
    Q_PROPERTY(int alarmCount READ alarmCount NOTIFY statsChanged)

public:
    enum Roles {
        IdRole = Qt::UserRole + 1,
        CodeRole,
        NameRole,
        StateRole,        // int，对应 ip::ConnState
        StateTextRole,    // "online" / "reconnecting" ...
        TagCountRole,
        LastUpdateRole,   // QDateTime
        SampleRateRole,   // 每秒样本数（估算）
    };
    Q_ENUM(Roles)

    explicit DeviceListModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return m_rows.size(); }
    int onlineCount() const;
    int alarmCount() const { return 0; }   // W5 接入报警后实现

    // 绑定采集服务：模型会订阅其 deviceStateChanged
    void bindTo(ip::AcquisitionService *service);

    // 由外部（main）在添加设备后调用
    void appendDevice(ip::DeviceId id, const QString &code, const QString &name, int tagCount);
    void clear();

signals:
    void countChanged();
    void statsChanged();

private slots:
    void onDeviceStateChanged(ip::DeviceId id, ip::ConnState state, const QString &reason);

private:
    struct Row {
        ip::DeviceId id;
        QString code;
        QString name;
        int tagCount = 0;
        ip::ConnState state = ip::ConnState::Disconnected;
        QDateTime lastUpdate;
        double sampleRate = 0.0;
    };

    int indexOfId(ip::DeviceId id) const;

    QVector<Row> m_rows;
    ip::AcquisitionService *m_service = nullptr;
};
