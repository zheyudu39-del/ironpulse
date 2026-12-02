import QtQuick 2.15
import QtQuick.Layouts 1.15
import QtQuick.Controls 2.15
import IronPulse.Theme 1.0
import IronPulse.Components 1.0
import IronPulse.Core 1.0

// 设置页：数据库信息 + 重连 + 配置说明
ScrollView {
    id: root
    clip: true

    ColumnLayout {
        width: root.availableWidth
        spacing: Theme.spaceMd

        SectionPanel {
            Layout.fillWidth: true
            title: qsTr("数据库连接")
            subtitle: qsTr("配置优先级：IP_DB_* 环境变量 > config.ini > 默认值")

            headerExtra: AppButton {
                text: qsTr("重新连接")
                variant: AppButton.Variant.Primary
                onClicked: AppServices.reconnectDatabase()
            }

            InfoRow { label: qsTr("状态");     value: Theme.statusLabel(AppServices.dbStatus) }
            InfoRow { label: qsTr("目标");     value: AppServices.dbTarget }
            InfoRow { label: qsTr("详情");     value: AppServices.dbDetail }
            InfoRow { label: qsTr("Schema");   value: "v" + AppServices.schemaVersion }
        }

        SectionPanel {
            Layout.fillWidth: true
            title: qsTr("配置文件")
            subtitle: qsTr("与 exe 同级的 config.ini")

            Text {
                Layout.fillWidth: true
                text: "[database]\n"
                      + "host=127.0.0.1\n"
                      + "port=5432\n"
                      + "dbname=ironpulse\n"
                      + "user=postgres\n"
                      + "password=***\n"
                      + "pool_size=4"
                color: Theme.cTextDim
                font.pixelSize: Theme.fontXs
                font.family: "Consolas"
                wrapMode: Text.NoWrap
            }

            Text {
                Layout.fillWidth: true
                Layout.topMargin: Theme.spaceXs
                text: qsTr("密码不提交到仓库：config.ini 已在 .gitignore 中，"
                           + "仓库只保留 config.ini.example。")
                color: Theme.cTextMuted
                font.pixelSize: Theme.fontXs
                wrapMode: Text.WordWrap
            }
        }
    }
}
