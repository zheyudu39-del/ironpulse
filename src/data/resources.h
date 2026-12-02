#pragma once

// 静态库资源初始化入口。
// 任何使用 MigrationRunner::loadEmbedded() 的可执行文件必须在 main() 里调用一次。
// （放在 ip_data 内部自动调用不可行：静态初始化顺序不确定，且链接器可能丢弃该 .obj）
void ip_init_data_resources();
