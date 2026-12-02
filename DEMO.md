# IronPulse 演示脚本

> 8–10 分钟，全部本地可跑，不依赖外部网络。
> **建议提前录一份屏作为兜底**，现场出问题时直接播。

## 准备（演示前 5 分钟）

**从源码构建**（推荐在 Qt Creator 里演示，体现工程完整度）：

```powershell
cd D:\ShiXiStudy\IronPulse
.\build.ps1 -Test
```

> Qt Creator 演示要点：`文件 → 打开文件或项目 → CMakeLists.txt`，
> Kit 选 **Qt 5.15.2 MSVC2019 64-bit**（不能选 MinGW），
> Build Settings 里选 `debug` preset，然后直接 Ctrl+B。
> 产物在 `build\debug\`，**没有** `Debug\` 子目录。

**运行**：

```powershell
# 终端 1：模拟器（12 台设备，第 1 台注入过热）
.\build\debug\ip_simulator.exe --devices 12 --port 5020 --overheat 1

# 终端 2：客户端
.\build\debug\ip_app.exe
```

确认左下角显示 `● PostgreSQL · 已连接`。

---

## 第 1 段：架构与数据链路（1.5 分钟）

**打开 README 的架构图，一句话定位：**

> 这是一个工业设备运维客户端。QML 做界面，C++ 做采集与业务，PostgreSQL 存时序数据。
> 数据链路是：模拟器 → Modbus TCP → 采集 → 30Hz 聚合 → COPY 落库。

**点「设备」页**，指出：
- 12 台设备全部在线，**1200 点/秒**（12 × 10 点位 × 10Hz）
- 落库速率 1200 行/秒，队列深度只有几十（消费得过来）
- 丢弃 0

**关键话术：**
> 采样是 10Hz，但界面刷新是 30Hz —— 不是逐点推给 UI。
> 每台设备有自己的无锁环形缓冲，聚合器批量取走。
> 如果逐点发信号，1200 次/秒的信号会把 GUI 事件循环打爆。

---

## 第 2 段：实时曲线与渲染优化（2 分钟）

**点「实时」页**：
- 10 个点位卡实时跳动，每个带 Sparkline
- 下方曲线滚动

**切到「历史」页**，选「30 天」：
- 25 万行原始数据 → 1000 个点，**112ms**
- 右上角显示实测耗时

**点右上角「v2 顶点缓冲」按钮切换渲染后端**：
> 曲线有两个实现。v1 用 QPainter 光栅化，v2 直接写顶点缓冲。
> Release 构建下，1 万点时 v1 要 40ms 一帧（25fps，已掉帧），
> v2 只要 0.033ms（3 万 fps）—— **1200 倍差距**。
> 10 万点时 v1 是 813ms 一帧，完全不可用。
>
> 注意这是 Release 的数字。Debug 下只有 74 倍 ——
> 因为 v2 的顶点循环能吃满编译器优化，v1 的时间主要花在库内部。

---

## 第 3 段：报警引擎（2.5 分钟）—— **重点**

**点「报警」页**：
- 活跃报警 1（温度过高，130°C，红色）
- 待确认 1（黄色，Pending 状态）

**讲去抖：**
> 温度阈值是 100°C。但模拟器刚启动时温度在 95–105 之间抖动，
> 如果直接触发，一分钟能产生几十条报警 —— 运维会直接关掉告警系统。
>
> 所以规则配了 **10 秒持续 + 5°C 回差**：
> 条件满足先进 Pending（黄色），持续 10 秒才变 Active（红色）。
> 回差的意思是恢复到 95°C 以下才清除，而不是 100°C —— 否则在阈值附近会反复触发。

**演示确认的乐观锁：**
- 点「确认」→ 状态变「已确认」，显示操作人
- 再点一次 → 提示「确认失败：可能已被他人确认」

> 确认走的是 `UPDATE ... WHERE id = $1 AND state = Active`，
> 影响行数 0 就说明已被别人确认。两个客户端同时点只有一个成功。

**演示清除：**
```powershell
# 终端 3：停掉模拟器的过热注入（重启模拟器不带 --overheat）
```
> 温度回落后报警自动变「已清除」。

---

## 第 4 段：可拖拽仪表盘（1.5 分钟）

**点「看板」页**：
- 9 个卡片按 12 列网格排布
- **拖动「温度趋势」到别的格子** → 吸附对齐，「未保存」提示出现
- 点「保存布局」→ 提示消失
- **关掉程序重开** → 布局还原

> 布局存的是 JSONB + version 乐观锁，不是像素坐标。
> 存像素的话换台机器分辨率不同就全乱了。
>
> 保存用 `ON CONFLICT ... WHERE version = $4`，
> 影响行数 0 就是冲突 —— 比 `SELECT FOR UPDATE` 更适合"多人偶尔同时编辑"。

---

## 第 4.5 段：工单与跨客户端同步（2 分钟）—— **W7 重点**

**先造两条工单**（或者用刚才报警页的「转工单」按钮）：

```powershell
.\ip_app.exe --seed-orders 5
```

**点「工单」页**：
- 左栏「待处理」列出 5 条，右栏「我负责的」是空的
- 点「领取工单」→ 提示「已领取 WO-xxxx」，条目从左边跳到右边

**讲 SKIP LOCKED：**
> 多个运维同时点「领取」时，朴素写法 `WHERE assignee IS NULL` 会让两人
> 都读到 NULL、都更新成功，工单被后者覆盖。
> 换成 `FOR UPDATE` 又会让第二个人阻塞，界面表现为「点了没反应」。
>
> 正确做法是 `FOR UPDATE SKIP LOCKED` —— 跳过别人锁住的行，直接给我一行可用的。
> 这是 PostgreSQL 9.5+ 做任务队列的标准做法。
>
> 测试里用 4 个线程抢 40 条工单，结果是 0 重复 0 遗漏，而且没有一次阻塞。

**演示跨客户端同步**（开两个窗口）：
```powershell
.\ip_app.exe --page workorders
```
> 两个窗口都开着工单页。在 A 里领取一条，B 的列表会在 200ms 内自动刷新。
>
> 走的是 PostgreSQL 的 LISTEN/NOTIFY，数据库触发器在写入时发通知。
> 不用轮询是因为 1Hz 轮询在 10 个客户端时就是 600 次/分钟的无效查询。
>
> 两个坑：监听连接不能进连接池（LISTEN 是会话级状态），
> payload 上限 8000 字节（所以只推 id，客户端自己查最新状态）。

**演示状态机拒绝非法转移**：
```powershell
.\ip_app.exe --self-test
```
> 自检会尝试把「进行中」直接跳到「已关闭」，被拒绝；
> 再按 进行中 → 完成 → 关闭 走一遍，全部通过。

---

## 第 5 段：异常路径（1.5 分钟）—— **最有说服力**

**杀掉模拟器：**
```powershell
Get-Process ip_simulator | Stop-Process
```
- 12 台设备全部变「离线」（红色）
- 程序不崩、不卡

**重启模拟器：**
```powershell
.\ip_simulator.exe --devices 12 --port 5020
```
- 自动重连，状态恢复「在线」

> 连接状态机是 Disconnected → Connecting → Online → Reconnecting → Fault。
> 连续 3 次请求失败才降级到 Reconnecting，单次丢包只记日志 ——
> 否则网络抖动一下界面就全红。

---

## 第 6 段：数据库深度（1 分钟）

**切到终端，跑 EXPLAIN：**
```powershell
$env:PGPASSWORD='你的密码'
& 'D:\PostgreSQL\bin\psql.exe' -U postgres -h 127.0.0.1 -d ironpulse
```

```sql
EXPLAIN (ANALYZE, BUFFERS)
SELECT ... -- 贴 HistoryPage 那条分桶查询
```

**指出：**
- `Subplans Removed: 8` —— 分区裁剪，30 天窗口只扫 2 个分区
- `Index Only Scan using sample_202611_tag_id_ts_value_idx` —— 覆盖索引，零回表
- `Buffers: shared hit=1244` —— 对比优化前的 117,647

**讲优化历程：**
> 这条查询最初要 3270ms。三步优化到 112ms（约 29 倍）：
> 1. 每桶 LATERAL 扫描改成一次 GROUP BY（4.1 倍）
> 2. 参数不要包进 CTE，否则被重复求值（多扫 919MB）
> 3. 覆盖索引 `INCLUDE (value)`，让聚合完全在索引里完成（7.2 倍）

---

## 收尾（30 秒）

**展示测试结果：**
```powershell
ctest -C Debug
```
> 7 个测试套件，覆盖报警状态机、并发乐观锁、COPY 约束冲突恢复、
> 分区幂等性、环形缓冲满载丢弃，以及工单的 SKIP LOCKED 抢单与 LISTEN/NOTIFY。

**展示打包产物：**
```powershell
.\package.ps1 -Rebuild
```
> 产出 92MB 的绿色目录和 46MB 的 zip。解压、填 config.ini、双击就能跑，
> 不需要装 Qt、PostgreSQL 客户端或 VC++ 运行库。
>
> 打包脚本会自动用 dumpbin 扫一遍所有 DLL 的导入表 ——
> 因为手工维护清单必然漏。我们就是这么发现 libpq 还依赖 libintl、
> 而 libintl 又依赖 libwinpthread 的。

**展示踩坑文档：**
> README 里有 17 篇 ADR，记录了每个技术选型的取舍和踩过的坑。
> 比如 `QThread::started` 的 lambda 如果捕获了 GUI 线程的 this，
> 会被排队到主线程执行 —— 我们那个写线程的死循环直接把 UI 冻结了两小时。

---

## 面试追问预案

| 问题 | 回答要点 |
|---|---|
| 为什么不用 QSqlDatabase | 连接线程亲和性、不暴露 COPY/LISTEN-NOTIFY、SQLSTATE 控制粒度 |
| 为什么 Modbus 留在主线程 | Qt5 的 QModbusTcpClient 在非主线程 connectDevice 会永久阻塞 |
| 10 万点怎么保证 60fps | QSGGeometry 复用顶点缓冲 + markDirty(DirtyGeometry) + 不可变快照跨线程 |
| 报警误报怎么办 | 回差 + for-duration + 变化率规则也要去抖（我们踩过 26 条刷屏） |
| 数据量再大 10 倍 | 分区裁剪已就绪；再加：按月归档、物化视图、预聚合表 |
| 崩溃了怎么办 | `SetUnhandledExceptionFilter` + `MiniDumpWriteDump` 写 dump 到日志目录，配 PDB 可直接看调用栈 |
| 两个客户端同时改一条工单 | 版本号乐观锁：`UPDATE ... WHERE version = $n`，影响 0 行就是冲突，提示用户刷新 |
| 通知丢了怎么办 | NOTIFY 是至多一次。所以只把它当"刷新提示"，真正的状态以数据库为准，收到通知后重新查版本 |
