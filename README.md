# IronPulse · 工业设备运维平台

QML 前端 + C++ 后端 + PostgreSQL 时序库的工业设备客户端（HMI / SCADA-lite）。
模拟 12 台设备 10Hz 上报，实时曲线、报警去抖、千万行历史降采样查询、
多人并发抢单与跨客户端实时同步，**无需真实硬件**。

约 14,300 行代码 / 7 个测试套件（62 个测试函数）/ 17 篇 ADR。

> 状态：**W8 完成（全部交付）** — W1 骨架 / W2 采集 / W3 落库优化 / W4 界面 / W5 报警 / W6 渲染优化 / W7 工单与跨客户端同步 / W8 打包与实测

---

## 1. 一分钟跑起来

```powershell
# 1) 建库（只需一次）
$env:PGPASSWORD='你的密码'
& 'D:\PostgreSQL\bin\psql.exe' -U postgres -h 127.0.0.1 -c "CREATE DATABASE ironpulse"

# 2) 构建
cd D:\ShiXiStudy\IronPulse
.\build.ps1 -Test

# 3) 验证数据层
$env:IP_DB_PASSWORD='你的密码'
.\build\debug\ip_dbcheck.exe

# 4) 启动模拟器与界面
.\build\debug\ip_simulator.exe --devices 12 --port 5020
.\build\debug\ip_app.exe

# 想直接看工单页（演示/截图用）
.\build\debug\ip_app.exe --page workorders
```

数据库配置优先级：`IP_DB_*` 环境变量 > exe 同级 `config.ini` > 内置默认值。

> **产物路径**：项目统一用 Ninja 生成器（单配置），产物直接落在 `build\debug\` 或
> `build\release\`，**没有** `Debug\` / `Release\` 这一层子目录。
> 如果改用 Visual Studio 生成器，路径会变成 `build\debug\Debug\`。

### 用 Qt Creator 打开

Qt Creator 直接 `文件 → 打开文件或项目 → CMakeLists.txt` 即可，它会自动读取
`CMakePresets.json`，在 **Projects → Build Settings** 里选 `debug` 或 `release` preset。

**Kit 必须选 MSVC**（Qt 5.15.2 MSVC2019 64-bit），不能选 MinGW：
本项目用 `libpq.lib`（MSVC 导入库），MinGW 会去找 `libpq.a` 并链接失败。
`find_package(LibPQ)` 内置了 `D:/PostgreSQL` 作为查找路径，所以**不需要手动填 `LibPQ_ROOT`**。

### 打包分发

```powershell
.\package.ps1 -Rebuild        # 构建 Release 并生成 dist\IronPulse-0.2.0\ 与 .zip
```

产物是绿色目录：解压、填 `config.ini`、双击 `ip_app.exe` 即可，
不需要安装 Qt、PostgreSQL 客户端或 VC++ 运行库。
打包脚本会自动用 `dumpbin` 检查依赖完整性，缺 DLL 时直接报错而不是产出坏包。

---

## 2. 当前进度

| 周 | 目标 | 状态 |
|---|---|---|
| **W1** | 工程骨架 + libpq 封装 + 连接池 + 迁移 + schema v1 | ✅ **完成** |
| **W2** | QModbusTcpServer 模拟器 + 采集线程 + 环形缓冲 + 设备列表 | ✅ **完成** |
| **W3** | COPY 批量写入 + 分区管理 + 降采样查询优化 + 基准工具 | ✅ **完成** |
| **W4** | QML 组件库 + 实时曲线 v1 + 历史查询 + 可拖拽仪表盘 | ✅ **完成** |
| **W5** | 报警引擎（4 类规则 + 五态状态机 + 回差去抖 + 乐观锁确认） | ✅ **完成** |
| **W6** | 曲线 v2（QSGGeometryNode）+ 渲染基准 + 演示脚本 + MVP 收口 | ✅ **完成** |
| **W7** | 工单（SKIP LOCKED 抢单）+ LISTEN/NOTIFY 跨客户端同步 + 崩溃转储 | ✅ **完成** |
| **W8** | Release 打包（绿色包 + zip）+ 干净环境验证 + 简历数字实测 | ✅ **完成** |

### W1 验收结果

```
migrations     : 1 embedded
applied        : 1 migration(s) in 105 ms
schema version : 1
tables         : app=4 audit=1 ref=2 ts=3
partitions     : ts.sample_202611 ts.sample_202612
seed data      : devices=1 tags=10 samples=0

tst_core : 21 passed, 0 failed
tst_data : 10 passed, 0 failed
ctest    : 100% tests passed, 0 tests failed out of 2
```

### W7 / W8 验收结果

```
# 全部测试（7 个可执行 / 62 个测试函数）
ctest : 100% tests passed, 0 tests failed out of 7
        总耗时 4.86 秒

# 工单并发（tst_workorder，9 项）
claimReturnsDistinctOrders        PASS
concurrentClaimHasNoDuplicates    PASS   4 线程抢 40 单，0 重复 0 遗漏
claimFailsWhenEmpty               PASS
illegalTransitionRejected         PASS
legalTransitionSucceeds           PASS
staleVersionUpdateAffectsNoRows   PASS
notifyReceivedAcrossConnections   PASS   LISTEN/NOTIFY 跨连接送达

# 自检（真实数据库）
ip_app.exe --self-test
  当前待处理工单：5 条
  [ OK ] 领取到的工单不重复 ×3
  [ OK ] in_progress 不能直接跳到 closed
  [ OK ] in_progress → done 合法
  [ OK ] done → closed 合法
  结果：全部通过（0 项失败）

# 打包（Release，干净 PATH 验证）
dist\IronPulse-0.2.0\      92.5 MB / 426 个文件
dist\IronPulse-0.2.0.zip   46.6 MB
依赖检查                   通过（所有导入都已满足）
干净环境（PATH 无 Qt/PostgreSQL）
  --self-test   exit=0
  GUI 启动      正常，12 设备在线，工单页数据正确
```

**W8 的"干净环境"是怎么造的**：把 `dist\IronPulse-0.2.0` 拷到 `D:\CleanTest`，
把 `PATH` 重置为只剩 `C:\Windows\system32` 等系统目录（不含 `E:\Qt` 和 `D:\PostgreSQL`），
再运行 exe。这一步抓出了三个缺失的 DLL（见 ADR-016）。

---

## 3. 架构

```
┌─────────────────────────────────────────────┐
│  QML (ip_app)                                │
│  Main.qml / pages / components / theme       │
└──────────────┬──────────────────────────────┘
               │ Q_PROPERTY / Q_INVOKABLE / signal
┌──────────────▼──────────────────────────────┐
│  ip_core  领域值类型 + Result<T> + 日志 + 配置 │
│           不依赖 Qt GUI，可 100% 单测          │
└──────────────┬──────────────────────────────┘
┌──────────────▼──────────────────────────────┐
│  ip_data  PgConnection / PgResult / PgPool   │
│           MigrationRunner                     │
└──────────────┬──────────────────────────────┘
               │ libpq（不走 QSqlDatabase）
┌──────────────▼──────────────────────────────┐
│  PostgreSQL 18                               │
│  ref / ts / app / audit 四个 schema           │
└─────────────────────────────────────────────┘
```

### CMake target 划分

| target | 职责 | 依赖 |
|---|---|---|
| `ip_core` | 领域值类型、`Result<T>`、日志、配置、SPSC 环形缓冲 | 仅 Qt Core |
| `ip_data` | libpq RAII 封装、连接池、迁移 | `ip_core` + LibPQ |
| `ip_protocol` | `IProtocolDriver` 抽象 + Modbus TCP 驱动 + 驱动工厂 | `ip_core` + Qt SerialBus |
| `ip_service` | 采集调度、环形缓冲聚合、30Hz 快照、历史查询、报警引擎 | `ip_protocol` + `ip_data` |
| `ip_viewmodel` | QML 门面单例（`AppServices`）+ 三个模型（设备/点位/看板） | `ip_data` + `ip_service` + Qt Qml |
| `ip_quick` | 自定义 QML 组件（`TrendChartItem`） | Qt Quick |
| `ip_app` | QML 引擎 + Composition Root | `ip_viewmodel` + Qt Quick |
| `ip_simulator` | 独立 Modbus TCP 设备模拟器（12 台） | `ip_core` + Qt SerialBus |
| `ip_dbcheck` | 控制台验证工具 | `ip_data` |
| `tst_core` / `tst_data` / `tst_acquisition` | 单元 / 集成 / 采集链路测试 | 对应模块 + Qt Test |

### QML 模块结构

```
qml/
├── Main.qml                      应用外壳：侧边导航 + StackLayout 页面容器
├── pages/                        Overview / Devices / DeviceDetail /
│                                 History / Dashboard / Alarms / Settings
└── IronPulse/
    ├── Theme/       (qmldir)     Theme.qml —— 颜色/间距/字号 token 单例
    └── Components/  (qmldir)     StatusPill / MetricCard / SectionPanel /
                                  InfoRow / AppButton / EmptyState /
                                  Sparkline / DashboardTile
```

### W4 的四个 QML 页面

| 页面 | 关键技术点 |
|---|---|
| **实时** `DeviceDetailPage` | `GridView` + `required property` 取 role；Sparkline 用 Canvas 画 60 点；曲线数据由 C++ 环形缓冲维护 |
| **历史** `HistoryPage` | 异步查询 + `requestId` 丢弃过期响应；显示后端实测耗时 |
| **看板** `DashboardPage` | 12 列网格 + `DragHandler` 拖拽 + 松手吸附；布局存 JSONB |
| **设备** `DevicesPage` | `ListView` + `cacheBuffer` + 固定行高 |

QML 侧统一 `import IronPulse.Core 1.0`（C++ 单例）、`import IronPulse.Theme 1.0`、
`import IronPulse.Components 1.0`。

---

## 4. 关键设计决策（ADR）

### ADR-001：用 libpq 直连，不用 QSqlDatabase

| 维度 | QSqlDatabase (QPSQL) | libpq 直连 |
|---|---|---|
| 线程安全 | 连接有线程亲和性，跨线程用会崩 | 明确契约：一连接一线程，debug 断言 |
| COPY 批量写 | ❌ 不暴露 | ✅ `PQputCopyData` |
| LISTEN/NOTIFY | ❌ 需轮询 | ✅ `PQconsumeInput` + `PQnotifies` |
| SQLSTATE | 需解析 error 字符串 | ✅ `PQresultErrorField` 直接拿 |
| 代价 | 少写代码 | 要自己管生命周期、重连、DLL 部署 |

选 libpq 的收益是**能精确控制重试策略**（40001/40P01 退避重试）、**批量写入快一个数量级**、**能实现多客户端实时推送**。代价正是这个项目想展示的能力。

### ADR-002：`Result<T>` 不用异常

Qt 的信号槽与事件循环不保证栈展开，异常穿过 Qt 边界是 UB 风险。工业客户端的"失败"（断线、超时、约束冲突）是正常控制流，用返回值表达更贴合状态机，且编译器强制调用方处理。

**踩坑记录**：`Result::error()` 最初对成功结果解引用空 `optional`。Qt 的 `QVERIFY2(cond, desc)` 在 `cond` 为真时**也会求值 desc**，于是 `QVERIFY2(r.isOk(), qPrintable(r.error().message))` 触发 MSVC `__fastfail`（0xC0000409）。修复：成功时返回默认 `AppError`（`code = Ok`），并加了回归测试。

### ADR-003：QML 用类型化单例，不用 setContextProperty

| 维度 | `setContextProperty` | `QML_SINGLETON` + `create()` |
|---|---|---|
| 类型检查 | ❌ 字符串键，QML 侧是 `var` | ✅ 真实类型，有补全 |
| 工具链 | ❌ qmllint / qmlcachegen 看不见 | ✅ 可静态分析、可预编译 |
| 拼写错误 | 运行时才崩 | 加载即报错 |
| 单测 | 难（要起 QML 引擎） | ✅ C++ 侧直接 `new AppServices()` |
| 依赖注入 | 全局污染 | ✅ Composition Root 一处装配 |

**Qt5 / Qt6 双路径**（这是本项目最值得讲的一处迁移设计）：

```cpp
// 头文件：两边共用
class AppServices : public QObject {
    Q_OBJECT
    QML_ELEMENT        // Qt6: qt_add_qml_module 扫描并自动注册
    QML_SINGLETON      // Qt5: 宏存在但不自动接线
    static AppServices *create(QQmlEngine *, QJSEngine *);
};

// appservices.cpp：只在这里分叉
bool AppServices::registerQmlTypes(const char *uri) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    Q_UNUSED(uri); return true;              // Qt6 由 CMake 处理
#else
    return qmlRegisterSingletonType<AppServices>(uri, 1, 0, "AppServices",
        [](QQmlEngine *e, QJSEngine *j) -> QObject * { return AppServices::create(e, j); }) >= 0;
#endif
}
```

迁移到 Qt6 时只需删掉 `registerQmlTypes()` 里的 `#else` 分支，**QML 文件一行不改**。

### ADR-004：QThread::started 的 lambda 不能捕获 this

**这是 W3 里最贵的一个坑**，代价是整整两小时的排查。

两处代码犯了同一个错误：

```cpp
// 错误写法
connect(thread, &QThread::started, this, [impl]() { impl->run(); });
//                                   ^^^^ 活在 GUI 线程
```

`QThread::started` 由**新线程**发出，但 receiver 是 GUI 线程的对象，
AutoConnection 判定为跨线程 → **lambda 被排队到 GUI 线程执行**。

后果分两种：

1. `AcquisitionService::addDevice` 里：驱动被创建在 GUI 线程，
   `QModbusTcpClient` 的网络 IO 也在 GUI 线程排队，工作线程里空转。
2. `SampleWriter::start` 里：`impl->run()` 是**死循环 + 条件变量阻塞**，
   直接在主线程里永久阻塞 → **窗口能显示，但整个 UI 冻结、所有定时器失效**。

正确写法：

```cpp
// 让 receiver 也在新线程，并显式 DirectConnection
connect(thread, &QThread::started, thread,
        [impl]() { impl->run(); }, Qt::DirectConnection);
```

或者用 `QTimer::singleShot(0, workerObject, ...)` 推迟到目标线程的事件循环。

### ADR-005：QModbusTcpClient 必须留在主线程

Qt 5.15 的 `QModbusTcpClient` 内部依赖 `QTcpSocket`，而 `connectDevice()`
在非主线程会**永久阻塞**（实测：不返回、不报错、不超时）。

所以最终架构是：

| 职责 | 线程 | 理由 |
|---|---|---|
| Modbus 网络 IO | **主线程** | Qt5 限制；网络 IO 本身非阻塞，不卡 UI |
| 样本聚合（30Hz） | 主线程 | 一次数组遍历，微秒级 |
| COPY 落库 | **独立写线程** | 真正的重活（磁盘 IO + 事务） |
| 历史查询（W4+） | 线程池 | 慢查询不能卡 UI |

这不是妥协：真正需要独立线程的是磁盘写入，不是网络轮询。

### ADR-006：曲线 v1 → v2，实测 74 倍提速

**两个实现都保留，可以现场切换对比。**

| | v1 `QQuickPaintedItem` | v2 `QQuickItem + QSGGeometryNode` |
|---|---|---|
| 绘制 | QPainter 在 CPU 光栅化整条曲线 | 构造顶点数组交给 GPU |
| 数据传递 | 整张 QImage 上传成纹理 | 复用 `QSGGeometry` 顶点缓冲 |
| 每帧成本 | O(像素数) + 纹理带宽 | O(点数) 连续内存写 |

**实测（800×300 画布，30 帧平均）：**

| 点数 | v1 | v2 | 提速 |
|---|---|---|---|
| 10,000 | 63.87 ms（15.7 fps） | 0.867 ms（1153 fps） | **74x** |
| 100,000 | 1148.50 ms（0.87 fps） | 9.900 ms（101 fps） | **116x** |

复现：`bench_chart.exe`

**v2 的三个关键点：**

1. **复用顶点缓冲**：`geometry->vertexCount() != n` 时才 `allocate()`，
   否则只写数据。`allocate()` 是 O(n)，能省则省。
2. **`markDirty(DirtyGeometry)`** 而不是重建节点 —— 场景图只需重新上传顶点。
3. **不可变快照跨线程**：`updatePaintNode()` 在渲染线程执行，
   数据用 `shared_ptr<const ChartSnapshot>` 传递，GUI 线程改数据时不加锁也不会撕裂。

没有 v1 就没有"优化了多少"的说服力。保留两个实现、能现场切换，
比说"我做了性能优化"有力得多。

### ADR-007：看板用网格坐标 + JSONB，不用像素 + 关系表

**为什么是网格坐标：**
窗口尺寸会变。存像素意味着换台机器就全乱。12 列网格是响应式布局的标准做法
（Grafana / Tableau 都这么做），拖动后吸附到最近的格子。

**为什么是 JSONB：**
看板布局是"整体读写"的文档型数据 —— 保存时整份提交，加载时整份取回，
没有"只查某个 widget"的需求。为它建 widgets 表只会引入不必要的 join。

反过来，需要按字段过滤/排序的数据（报警状态、设备编号）都在 `app`/`ref`
schema 里是独立列 —— 这个边界要能讲清楚。

**乐观锁：**
```sql
INSERT INTO app.dashboard (id, name, spec, version) VALUES (...)
ON CONFLICT (id) DO UPDATE SET spec = EXCLUDED.spec, version = version + 1
 WHERE app.dashboard.version = $4
RETURNING version
```
影响行数 0 即冲突。比 `SELECT FOR UPDATE` 更适合"多人偶尔同时编辑"的场景 ——
不需要持有锁等待用户操作。

### ADR-008：报警用五态状态机，Pending 是去抖的核心

```
Normal ──条件满足──► Pending ──持续 N 秒──► Active ──确认──► Acked
  ▲                    │                      │                │
  │                 条件消失               条件恢复          条件恢复
  │                    ▼                      ▼                ▼
  └──────────────── Normal ◄──────────── Cleared ◄─────────── Cleared
```

**为什么需要 Pending：**
工业信号有噪声。温度在 119.8 / 120.2 之间抖动时，直接触发会在 10 分钟内
产生上百条报警 —— 运维会直接关掉告警系统，这比没有报警更危险。

Pending 的含义是"条件满足了，但还没持续够时间"，界面显示为黄色，
让操作员知道"快出事了"但不会被真正的红色报警淹没。

**回差（deadband）的作用：**
HighLimit 触发后，如果值回到 threshold 以下就清除，同样会抖动。
回差要求值降到 `threshold - deadband` 才清除，形成滞回区。

### ADR-009：报警规则参数必须用真实数据调

**这是 W5 里最真实的一个发现。**

规则初版配好后跑 30 秒，`app.alarm_event` 里堆了 **26 条「电流突变」**，
全部 state=4（已清除）—— 每帧触发、下一帧清除，疯狂刷屏。

根因两条：
1. **阈值 8 A/s 太低**。电流基准 22A、波动 ±3.5A、周期 33 秒，
   正常波动算出来的变化率就有 3~4 A/s；叠加 ±0.1 随机噪声后，
   在 10Hz 采样下相邻帧差值被放大 10 倍（dt = 0.1s），轻松越过 8 A/s。
2. **变化率规则没有 `for_seconds`**。阈值规则有 10 秒去抖，
   变化率规则却是"算出来就报"，一帧一个事件。

修正（`0006_alarm_rule_tuning.sql`）：阈值提到 25 A/s，加 `for_seconds = 2`，
回差 5 A/s。修正后同样跑 35 秒，只剩 1 条真正越限的「温度过高」。

**教训：引擎逻辑正确 ≠ 规则配得对。**
去抖、回差、状态机都工作正常，问题出在参数。
这类问题只能靠真实数据暴露，UI 自动化测不出来。

### ADR-010：未确认的报警也必须能被清除

`tst_alarm` 暴露的约束 bug：

```sql
-- v1 的约束（错的）
CHECK ((state < 3) OR (acked_at IS NOT NULL))   -- Acked(3) 及以后必须有 acked_at
```

但实际业务存在这条路径：**Active → 条件恢复 → Cleared**（操作员来不及确认）。
这条路径不经过 Acked，`acked_at` 是 NULL，直接违反约束。

后果很隐蔽：报警能触发、能显示，但**清除时写库失败** ——
内存里状态机正常，数据库却卡在 Active，**重启后"幽灵报警"复活**。

修正（`0005_alarm_constraint_fix.sql`）：
- `state = Acked(3)` → 必须有 `acked_at`
- `state = Cleared(4)` → 必须有 `cleared_at`，`acked_at` 可选
- 补充 `cleared_at >= acked_at` 的顺序约束

**这说明数据库约束确实是最后一道防线** —— 它挡住了一个我自己没预见到的状态路径。

### ADR-011：每台设备一个 SPSC 环，而不是共享一个

**这是 W2 里最有价值的一个 bug**，值得完整讲：

最初的设计是"所有采集线程共用一个 `SpscRingBuffer`"。跑起来表面正常，但杀掉模拟器后
界面上「丢弃」计数从 0 涨到 480 —— 而实际上一个样本都没丢。

根因：**SPSC 的前提是单生产者**。12 个采集线程并发推进同一个 `head` 指针，
`head - tail` 的读-改-写不是原子操作，计数直接错乱。这种 bug 在小流量下
可能一直不暴露，压测或掉线重连时才显形。

修复：**每设备一个环**，生产者与环一一对应，聚合器（唯一消费者）轮流排空。
既保住无锁，又不违反 SPSC 约束。

如果坚持共享，就必须换 MPSC 队列或加锁 —— 代价是采集线程可能被消费者阻塞，
这在工业场景里不可接受（采集延迟直接影响数据完整性）。

### ADR-012：覆盖索引是时序聚合查询的关键

1600 万行单分区 919MB 时，"最近 30 天"降采样要 2463ms。

`EXPLAIN (ANALYZE, BUFFERS)` 暴露真相：

```
Bitmap Heap Scan on sample_202611
  Rows Removed by Index Recheck: 2,941,882   ← 白读 294 万行
  Heap Blocks: exact=17454 lossy=21675       ← bitmap 装不下，退化成 lossy
  Buffers: shared read=118842                ← 读满整个分区
```

主键 `(tag_id, ts)` 不含 `value`，查聚合值必须回表；25 万行回表的随机 IO
远超 `work_mem` 能容纳的 bitmap 大小。

建覆盖索引后：

```sql
CREATE INDEX idx_sample_tag_ts_value ON ts.sample (tag_id, ts) INCLUDE (value);
```

| 指标 | 前 | 后 |
|---|---|---|
| 扫描方式 | Bitmap Heap Scan (lossy) | **Index Only Scan** |
| Buffers read | 117,647 | **1,244**（94x 减少） |
| 回表重检 | 2,941,882 行 | **0** |
| 30 天查询 | 2463 ms | **109 ms** |

### ADR-013：schema 分域

| schema | 内容 | 特性 |
|---|---|---|
| `ref` | 设备、点位 | 变更少，可缓存 |
| `ts` | 时序样本 | 体量最大，按月 RANGE 分区，可独立归档 |
| `app` | 报警、工单 | 保持小体积，便于备份 |
| `audit` | 操作日志 | 只追加 |

`ts.sample` 用 `BRIN(ts)` 而不是 B-tree：时序数据只追加、按时间范围查，BRIN 索引体积约为 B-tree 的 1/50。

---

### ADR-014：抢单用 `FOR UPDATE SKIP LOCKED`，不用普通 UPDATE

**问题**：多个运维同时打开「待领取」列表，都点「领取」。

| 方案 | 并发时的行为 |
|---|---|
| `WHERE assignee IS NULL` + UPDATE | 两人都读到 NULL，都更新成功 → 工单被后者覆盖 |
| `SELECT ... FOR UPDATE` | 第二人阻塞等待，界面"点了没反应"，用户重复点击 |
| **`FOR UPDATE SKIP LOCKED`** | 跳过已被锁的行，各拿各的，零阻塞零重复 |

```sql
UPDATE app.work_order
   SET assignee = $1, state = 2, version = version + 1
 WHERE id = (
     SELECT id FROM app.work_order
      WHERE assignee IS NULL AND state = 1
      ORDER BY created_at LIMIT 1
      FOR UPDATE SKIP LOCKED)
RETURNING id, code
```

这是 PostgreSQL 9.5+ 做任务队列的标准做法。验证见 BENCHMARKS.md 第 7 节：
4 线程抢 40 单，0 重复 0 遗漏。

**工单编号**不用额外 sequence：先插入拿 identity id，再更新成 `WO-YYYYMMDD-NNNN`。
identity 本身就是序列，再加一个会产生两个真相源。

---

### ADR-015：跨客户端同步用 LISTEN/NOTIFY，不用轮询

**问题**：两个客户端同时开着报警页，A 确认了报警，B 要能看到。

| 方案 | 成本 |
|---|---|
| 1Hz 轮询 | 每分钟 60 次查询；10 个客户端 = 600 次/分钟 |
| **LISTEN/NOTIFY** | 变更时才有一次推送 |

三个必须处理的坑：

1. **监听连接不能进连接池。** `LISTEN` 是会话级状态，连接被借走/归还后监听就丢了。
   必须独占一条，生命周期与程序一致。
2. **payload 上限 8000 字节。** 所以只推 id，客户端收到后自己查最新状态。
3. **通知是"至多一次"，可能丢。** 连接重连期间的通知全部丢失，
   因此必须配合版本号补偿：收到通知 → 查最新 version → 比自己新才刷新。

**为什么用触发器而不是应用层发 NOTIFY**：应用层发需要每条写路径都记得调用，
漏一处同步就静默失效。触发器在数据库层，连 `psql` 手工改都会触发。

实现上用 `PQconsumeInput` + `PQnotifies` 每 200ms 轮询，
没有用 `QSocketNotifier`：libpq 的 socket 在 Windows 上是 Winsock，
与 Qt 事件循环集成要额外适配，定时器更简单可靠。

---

### ADR-016：绿色包 + zip，不做安装程序

**决定**：`package.ps1` 产出 `dist\IronPulse-<版本>\` 与同名 zip，不生成 `.msi`/`.exe` 安装包。

理由：安装包对这类项目没有额外价值，面试官更可能直接解压运行。
真正花时间的是**依赖完整性**，不是安装向导：

- `windeployqt` 不认识 `libpq.dll`，要手工补
- `libpq` 的依赖链比想象中长：`libintl-9` → `libwinpthread-1` + `libiconv-2`；
  只拷 `libpq.dll` 必然启动失败
- 只拷 `msvcp140/vcruntime140/vcruntime140_1` 会漏 `MSVCP140_1.dll`
  （Qt5Core 依赖它），症状是**双击闪退、没有任何提示**

**因此脚本里有一段自动依赖检查**：用 `dumpbin /dependents` 扫描 dist 里所有
PE 文件，凡是"既不在 dist 也不在系统白名单"的 DLL 直接报错终止打包。
手工维护 DLL 清单必然漏，机器检查不会。

---

### ADR-017：`/FI` 必须用 `SHELL:` 前缀，否则 Ninja 下编译失败

这个坑很隐蔽，值得单独记一条。

**现象**：Visual Studio 生成器下一切正常；换到 Ninja（也就是 Qt Creator 默认、
以及 `CMakePresets.json` 里声明的生成器）后，每个 .cpp 都报：

```
fatal error C1083: 无法打开包括文件: "D:/.../cmake/msvc_stdext_shim.h": No such file or directory
```

但文件确实存在。**更迷惑的是 `cmake --preset debug` 完全不报错** ——
因为 `/FI` 是编译期标志，CMake 在配置阶段不检查被包含的文件是否存在。

**根因**：原写法

```cmake
add_compile_options(/FI"${CMAKE_CURRENT_SOURCE_DIR}/cmake/msvc_stdext_shim.h")
```

CMake 把整个字符串当一个参数，Ninja 再对参数里的引号做转义，最终 cl 收到的是

```
/FI\"D:/.../msvc_stdext_shim.h\"
```

文件名里带了字面的 `"`，于是去找一个叫 `"D:/..."` 的文件。

**修法**：

```cmake
add_compile_options("SHELL:/FI${CMAKE_CURRENT_SOURCE_DIR}/cmake/msvc_stdext_shim.h")
```

`SHELL:` 前缀告诉 CMake "按命令行语义解析这一项"，
引号在需要时由 CMake 自己加，两种生成器都正确。

**教训**：`add_compile_options` / `add_definitions` 里不要手写引号。
带空格的路径用 `SHELL:` 或 `target_compile_options(... PRIVATE "-DX=\"${path}\"")` 这类明确形式。

**顺带修掉的第二个问题**：`CMakePresets.json` 里曾硬编码
`CMAKE_CXX_COMPILER: "cl"`。这在 vcvars 环境里能工作，
但 Qt Creator 的 kit 会自己指定编译器，硬编码的 `cl` 反而会和 kit 冲突，
而且掩盖了"当前 kit 到底是 MSVC 还是 MinGW"这个关键信息。已删除。

---

## 5. 踩过的坑（面试素材）

| 现象 | 根因 | 解决 |
|---|---|---|
| `stdext` 未声明，Qt5 头文件全炸 | MSVC 14.51 (VS 2026) 移除了 `stdext` checked iterator，Qt 5.15 仍依赖 | `cmake/msvc_stdext_shim.h` + `/FI` 强制包含 |
| `qrc:/migrations` 是空的 | 静态库的 `.qrc` 靠全局静态构造注册，链接器会丢弃未被引用的 `.obj` | 加 `ip_init_data_resources()` 显式引用 |
| `syntax error at or near "offset"` | `offset` 是 PostgreSQL 保留字（`FETCH ... OFFSET`） | 列名改 `value_offset` |
| `无法将多个命令插入到一个准备好的语句` | `PQexecParams` 走扩展协议，一次只允许一条语句 | 迁移改用 `execScript()`（`PQexec` 简单协议） |
| `42P01 relation "app.schema_version" does not exist` | `to_regclass` 兜不住：PostgreSQL 解析阶段就要解析子查询里的表名 | 先查 `pg_class` 判断存在性 |
| `0xC0000409` 进程直接崩 | 见 ADR-002 | `error()` 成功时返回默认对象 |
| `QML_SINGLETON: 未知重写说明符` | 宏定义在 `QtQml/qqml.h`，没 include `<QtQml>` | 头文件加 `#include <QtQml>` |
| `ScrollView is not a type` | 页面只 import 了 Layouts，漏了 Controls | 补 `import QtQuick.Controls 2.15` |
| `qrc:/qml/Main.qml: No such file` | qrc 内相对路径以 qrc 文件所在目录为基准，我多写了一层 `qml/` | 路径改 `Main.qml`，加载 URL 改 `qrc:/Main.qml` |
| `AutoRcc: Cannot find file 'qml/Main.qml'` | 同上 | 同上 |
| 掉线后丢弃计数虚涨 480 | 12 个采集线程共享一个 SPSC 环，违反单生产者约束 | 每设备一个环（ADR-004） |
| 掉线后采样率/累计样本冻结 | `emitSnapshot()` 在 entries 为空时提前 return | 空快照也发信号 |
| `bindTo is not a function` | 成员函数未标 `Q_INVOKABLE`；且 QML 里 new 的模型是另一个实例 | 模型由 Composition Root 创建，经单例属性暴露 |
| `QVector<unique_ptr<T>>` 编译失败 | Qt5 的 QVector 要求元素可拷贝 | 改用 `std::vector` |
| `M_PI 未声明` | MSVC 的 `<cmath>` 默认不定义（POSIX 扩展） | 显式 `#define M_PI` |
| `QModbusClient 未定义类型` | 槽签名用到嵌套枚举 `QModbusClient::State`，前向声明不够 | 头文件 `#include <QModbusClient>` |
| 窗口能显示但 UI 完全冻结、定时器不触发 | `QThread::started` 的 lambda receiver 是 GUI 线程对象，`run()` 的死循环跑到了主线程 | 改 `Qt::DirectConnection` + receiver 为 thread（ADR-004） |
| Modbus 永远停在 ConnectingState | `QModbusTcpClient::connectDevice()` 在非主线程阻塞 | 驱动留在主线程（ADR-005） |
| 降采样查询 3270ms | 参数包进 CTE 导致重复求值，多扫 919MB | 改用直接 `$n` 参数 |
| 降采样查询仍 806ms | `Bitmap Heap Scan` 退化成 lossy，回表重检 294 万行 | 覆盖索引 `INCLUDE (value)`（ADR-012） |
| 报警清除写库失败 `23514` | 约束要求 Acked 及以后必须有 `acked_at`，但未确认直接清除是合法路径 | 拆分约束（ADR-010） |
| 30 秒产生 26 条重复报警 | 变化率规则阈值过低且无去抖 | 调参 + 加 `for_seconds`（ADR-009） |
| QML 里 `reloadCounts()` 报 TypeError | 成员函数漏了 `Q_INVOKABLE`。后果不是"静默失败"，而是**中断同一函数里后续所有语句** | 加 `Q_INVOKABLE` |
| 工单列表有数据但一行文字都看不见 | delegate 高 52，内边距 16 后只剩 36；两行文字需 22+2+22=46，被 ColumnLayout 压扁 | 行高改 64。**这类问题 UI 自动化也测不出，只能靠截图** |
| 两个面板宽度一边倒 | 只写 `Layout.fillWidth` 时初始宽度由 `implicitWidth` 决定，而 `ListView` 的 `implicitWidth` 取自 `contentWidth` | 两者都设 `Layout.preferredWidth: 1` |
| 打包后双击闪退，无任何提示 | 缺 `MSVCP140_1.dll` / `libintl-9.dll` / `libwinpthread-1.dll`。`0xC0000135` 不会告诉你是哪个 | 整目录拷 CRT + 自动依赖检查（ADR-016） |
| `build.ps1` 一运行就语法错 | 文件是无 BOM 的 UTF-8，PowerShell 5.1 按 GBK 解析中文注释 | 存成带 BOM 的 UTF-8 |
| **Ninja 下编译报 `C1083` 找不到 `msvc_stdext_shim.h`，但文件明明存在** | `add_compile_options(/FI"path")` 里的引号被 Ninja 转义成 `\"`，cl 收到的文件名带字面引号。**configure 阶段完全正常**，因为 `/FI` 是编译期标志，CMake 不检查文件存在 | 改成 `"SHELL:/FI${...}"`。见 ADR-017 |
| `build.ps1` 报 `generator : Ninja 与 Visual Studio 18 2026 不匹配` | `build/debug` 曾被 VS 生成器配置过，而 preset 声明的是 Ninja。CMake 拒绝复用不同生成器的构建目录 | 删掉 `build/debug` 与 `build/release` 重新配置（已修复 preset） |

---

## 6. 环境

| 项 | 版本 | 路径 |
|---|---|---|
| Qt | 5.15.2 (MSVC2019 64-bit) | `E:\Qt\5.15.2\msvc2019_64` |
| 编译器 | MSVC 19.51 (VS 2026 Community) | `C:\Program Files\Microsoft Visual Studio\18\Community` |
| CMake | 4.3.1 | VS 自带 |
| PostgreSQL | 18.6 | `D:\PostgreSQL` |

**Qt5 与 Qt6 双支持**：`CMakeLists.txt` 用 `find_package(QT NAMES Qt6 Qt5 ...)`，装好 Qt6.8 后切 `CMakePresets.json` 里的 `qt6-debug` 即可。Qt6 需要把 `qmlRegisterType` 换成 `QML_ELEMENT` + `qt_add_qml_module`。

---

## 7. 明确不做

多仓、波次拣选、AGV 调度、OPC UA/MQTT 全协议栈、多租户权限、Web 端、Docker/K8s 部署。

单机桌面客户端上堆这些是减分项，不是加分项。
