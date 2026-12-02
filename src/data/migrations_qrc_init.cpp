// 静态库里的 .qrc 不会被自动注册 —— 这是 Qt 静态库的经典坑。
//
// 原因：资源初始化代码被编译进 migrations.qrc 生成的 .cpp 里，靠全局对象的
// 静态构造（Q_INIT_RESOURCE）注册。链接器在"没人引用该目标文件任何符号"时
// 会把整个 .obj 丢弃，于是资源表根本没进二进制。
//
// 解决：在 ip_data 里放一个显式引用函数，由使用方调用，强制链接器保留该目标文件。
// 注意 Q_INIT_RESOURCE 必须在全局命名空间调用（不能在 namespace 里）。

#include <QResource>

void ip_init_data_resources()
{
    Q_INIT_RESOURCE(migrations);
}
