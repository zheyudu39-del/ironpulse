#include "protocol/protocol_driver.h"

#include "core/logging.h"

#include <QHash>
#include <QUrl>

namespace ip {
namespace {

QHash<QString, DriverFactory::Creator> &registry()
{
    static QHash<QString, DriverFactory::Creator> r;
    return r;
}

// 从 "modbus-tcp://192.168.1.10:502" 或 "sim://" 取 scheme
QString schemeOf(const QString &url)
{
    const int idx = url.indexOf(QStringLiteral("://"));
    if (idx <= 0)
        return {};
    return url.left(idx).toLower();
}

} // namespace

void DriverFactory::registerDriver(const QString &scheme, Creator creator)
{
    registry().insert(scheme.toLower(), std::move(creator));
}

std::unique_ptr<IProtocolDriver> DriverFactory::create(const QString &url)
{
    const QString scheme = schemeOf(url);
    const auto it = registry().constFind(scheme);
    if (it == registry().constEnd()) {
        qCWarning(lcAcq) << "no driver registered for scheme" << scheme
                         << "url =" << url;
        return nullptr;
    }
    return it.value()();
}

QStringList DriverFactory::supportedSchemes()
{
    return registry().keys();
}

} // namespace ip
