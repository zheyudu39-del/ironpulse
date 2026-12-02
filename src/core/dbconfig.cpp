#include "core/dbconfig.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>

namespace ip {

QString DbConfig::conninfo() const
{
    // 用 key=value 形式，libpq 会正确处理空格与特殊字符
    // 注意：密码用单引号包裹并转义内部的单引号
    QString escaped = password;
    escaped.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    escaped.replace(QLatin1Char('\''), QStringLiteral("\\'"));

    return QStringLiteral("host='%1' port=%2 dbname='%3' user='%4' password='%5' "
                          "connect_timeout=%6 application_name='%7'")
        .arg(host, QString::number(port), dbname, user, escaped,
             QString::number(connectTimeoutSec), applicationName);
}//拼连接串

QString DbConfig::describe() const
{
    return QStringLiteral("postgresql://%1@%2:%3/%4")
        .arg(user, host, QString::number(port), dbname);
}

namespace {
QString defaultIniPath()
{
    if (QCoreApplication::instance())
        return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("config.ini"));
    return QStringLiteral("config.ini");
}
} // namespace

DbConfig DbConfig::load(const QString &iniPath)//配置读取
{
    DbConfig cfg;
    const QString path = iniPath.isEmpty() ? defaultIniPath() : iniPath;

    if (QFileInfo::exists(path)) {
        QSettings ini(path, QSettings::IniFormat);
        ini.beginGroup(QStringLiteral("database"));
        if (ini.contains(QStringLiteral("host")))     cfg.host = ini.value(QStringLiteral("host")).toString();
        if (ini.contains(QStringLiteral("port")))     cfg.port = ini.value(QStringLiteral("port")).toInt();
        if (ini.contains(QStringLiteral("dbname")))   cfg.dbname = ini.value(QStringLiteral("dbname")).toString();
        if (ini.contains(QStringLiteral("user")))     cfg.user = ini.value(QStringLiteral("user")).toString();
        if (ini.contains(QStringLiteral("password"))) cfg.password = ini.value(QStringLiteral("password")).toString();
        if (ini.contains(QStringLiteral("pool_size"))) cfg.poolSize = ini.value(QStringLiteral("pool_size")).toInt();
        ini.endGroup();
    }

    // 环境变量覆盖
    const struct { const char *env; const char *key; } envs[] = {
        {"IP_DB_HOST", "host"},
        {"IP_DB_PORT", "port"},
        {"IP_DB_NAME", "dbname"},
        {"IP_DB_USER", "user"},
        {"IP_DB_PASSWORD", "password"},
    };
    for (const auto &e : envs) {
        const QByteArray v = qgetenv(e.env);
        if (v.isEmpty())
            continue;
        const QString key = QString::fromLatin1(e.key);
        if (key == QStringLiteral("host"))          cfg.host = QString::fromLocal8Bit(v);
        else if (key == QStringLiteral("port"))     cfg.port = QString::fromLocal8Bit(v).toInt();
        else if (key == QStringLiteral("dbname"))   cfg.dbname = QString::fromLocal8Bit(v);
        else if (key == QStringLiteral("user"))     cfg.user = QString::fromLocal8Bit(v);
        else if (key == QStringLiteral("password")) cfg.password = QString::fromLocal8Bit(v);
    }

    return cfg;
}

bool DbConfig::save(const QString &iniPath) const
{
    const QString path = iniPath.isEmpty() ? defaultIniPath() : iniPath;
    QDir().mkpath(QFileInfo(path).absolutePath());

    QSettings ini(path, QSettings::IniFormat);
    ini.beginGroup(QStringLiteral("database"));
    ini.setValue(QStringLiteral("host"), host);
    ini.setValue(QStringLiteral("port"), port);
    ini.setValue(QStringLiteral("dbname"), dbname);
    ini.setValue(QStringLiteral("user"), user);
    ini.setValue(QStringLiteral("password"), password);
    ini.setValue(QStringLiteral("pool_size"), poolSize);
    ini.endGroup();
    ini.sync();
    return ini.status() == QSettings::NoError;
}

} // namespace ip
