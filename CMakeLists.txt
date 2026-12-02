# =============================================================================
# IronPulse — 工业设备运维平台
#   QML 前端 / C++20 后端 / PostgreSQL 时序库
#
# target 划分（面试可讲：为什么这么拆）
#   ip_core  纯领域 + 基础设施，不依赖 Qt GUI，可 100% 单测
#   ip_data  libpq 封装 / 连接池 / 迁移，只依赖 ip_core
#   ip_app   可执行：QML 引擎 + 依赖注入（Composition Root）
#   ip_dbcheck 控制台工具：验证连接、迁移、schema 版本
#   tst_*    QtTest
# =============================================================================
cmake_minimum_required(VERSION 3.16)

project(IronPulse
    VERSION 0.1.0
    DESCRIPTION "Industrial device operations platform: QML + C++ + PostgreSQL"
    LANGUAGES CXX)

# ---- 全局设置 ---------------------------------------------------------------
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)

if(MSVC)
    # 源码含中文注释，必须显式按 UTF-8 解析，否则在 GBK 代码页下报 C4819
    add_compile_options(/utf-8 /W4 /permissive-)
    # Qt5.15 的头文件在 /W4 下仍有大量 C4251 等噪声，屏蔽掉
    add_compile_options(/wd4251 /wd4100 /wd4127 /wd4244 /wd4267)
endif()

# ---- 依赖 -------------------------------------------------------------------
# Qt6 优先，回退 Qt5 —— 同一份 CMakeLists 支持两代，迁移时只改 kit
find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS
    Core Qml Quick Sql SerialBus Test QuickTest QuickControls2)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS
    Core Qml Quick Sql SerialBus Test QuickTest QuickControls2)

message(STATUS "IronPulse: building against Qt ${QT_VERSION}")

# Qt5.15 + MSVC 14.40+：STL 移除了 stdext checked iterator，Qt5 头文件会编译失败。
# 用强制包含注入一个兼容 shim（详见该文件头部的说明）。
#
# 关于 /FI 的写法（踩 过坑，别改回去）：
#   最初写的是 add_compile_options(/FI"${...}")，在 Visual Studio 生成器下没问题，
#   但 Ninja 生成器会把参数里的引号转义成 \"，cl 收到的文件名就成了带字面引号的
#   `"D:/.../shim.h"`，报 C1083 找不到文件 —— 而 configure 阶段完全正常，
#   因为 /FI 是编译期标志，CMake 不检查文件存在性。
#   用 SHELL: 前缀让 CMake 按命令行原样传递（引号在需要时自动加），两种生成器都对。
if(QT_VERSION_MAJOR EQUAL 5 AND MSVC AND MSVC_VERSION GREATER_EQUAL 1940)
    message(STATUS "IronPulse: applying Qt5 + MSVC>=19.40 stdext compatibility shim")
    add_compile_options("SHELL:/FI${CMAKE_CURRENT_SOURCE_DIR}/cmake/msvc_stdext_shim.h")
endif()

# libpq 用自带的 FindLibPQ，找不到就退回 Qt 的 QPSQL 驱动（见 README 的 ADR-001）
list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)
find_package(LibPQ REQUIRED)

# ---- ip_core：领域模型 + 基础设施（无 GUI 依赖） -----------------------------
add_library(ip_core STATIC
    src/core/result.h
    src/core/logging.h
    src/core/logging.cpp
    src/core/dbconfig.h
    src/core/dbconfig.cpp
    src/core/domain.h
    src/core/crash_handler.h
    src/core/crash_handler.cpp
)
target_include_directories(ip_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(ip_core PUBLIC Qt${QT_VERSION_MAJOR}::Core)

# ---- ip_data：libpq 封装 / 连接池 / 迁移 -------------------------------------
add_library(ip_data STATIC
    src/data/pg_result.h
    src/data/pg_result.cpp
    src/data/pg_connection.h
    src/data/pg_connection.cpp
    src/data/pg_pool.h
    src/data/pg_pool.cpp
    src/data/migration_runner.h
    src/data/migration_runner.cpp
    src/data/sample_repository.h
    src/data/sample_repository.cpp
    src/data/migrations.qrc
    src/data/migrations_qrc_init.cpp
    src/data/resources.h
)
target_link_libraries(ip_data
    PUBLIC  ip_core
    PRIVATE LibPQ::LibPQ)
# libpq 是 C API，必须按 C 链接；头文件里已用 extern "C" 包好

# ---- ip_dbcheck：控制台验证工具 ----------------------------------------------
add_executable(ip_dbcheck src/tools/db_check.cpp)
target_link_libraries(ip_dbcheck PRIVATE ip_data)

# 性能基准：简历数字的唯一来源
add_executable(ip_bench src/tools/bench.cpp)
target_link_libraries(ip_bench PRIVATE ip_data)

# 曲线渲染基准：v1 (QPainter) vs v2 (顶点缓冲)
add_executable(bench_chart tests/bench_chart.cpp)
target_link_libraries(bench_chart PRIVATE
    ip_quick
    Qt${QT_VERSION_MAJOR}::Gui)

# ---- ip_protocol：协议驱动抽象 + Modbus TCP --------------------------------
add_library(ip_protocol STATIC
    src/protocol/protocol_driver.h
    src/protocol/protocol_driver.cpp
    src/protocol/modbus_tcp_driver.h
    src/protocol/modbus_tcp_driver.cpp
)
target_link_libraries(ip_protocol
    PUBLIC  ip_core
            Qt${QT_VERSION_MAJOR}::Core
            Qt${QT_VERSION_MAJOR}::SerialBus)

# ---- ip_service：采集调度与聚合 ---------------------------------------------
add_library(ip_service STATIC
    src/service/acquisition_service.h
    src/service/acquisition_service.cpp
    src/service/sample_writer.h
    src/service/sample_writer.cpp
    src/service/history_service.h
    src/service/history_service.cpp
    src/service/alarm_engine.h
    src/service/alarm_engine.cpp
    src/service/work_order_service.h
    src/service/work_order_service.cpp
    src/service/pg_notifier.h
    src/service/pg_notifier.cpp
)
target_link_libraries(ip_service
    PUBLIC  ip_protocol
            ip_data
            Qt${QT_VERSION_MAJOR}::Core
    PRIVATE LibPQ::LibPQ)

# ---- ip_simulator：独立设备模拟器 -------------------------------------------
add_executable(ip_simulator
    src/simulator/main.cpp
    src/simulator/device_simulator.h
    src/simulator/device_simulator.cpp
)
target_link_libraries(ip_simulator PRIVATE
    ip_core
    Qt${QT_VERSION_MAJOR}::Core
    Qt${QT_VERSION_MAJOR}::SerialBus)

# ---- ip_viewmodel：暴露给 QML 的门面与服务 --------------------------------
# 单独成库的理由：ViewModel 需要 Qt Qml 但不该被 ip_core/ip_data 依赖，
# 同时它要能被 QtTest 直接实例化测试（不需要起 QML 引擎）。
add_library(ip_viewmodel STATIC
    src/viewmodel/appservices.h
    src/viewmodel/appservices.cpp
    src/viewmodel/devicelistmodel.h
    src/viewmodel/devicelistmodel.cpp
    src/viewmodel/tagvalue_model.h
    src/viewmodel/tagvalue_model.cpp
    src/viewmodel/dashboard_model.h
    src/viewmodel/dashboard_model.cpp
    src/viewmodel/alarm_list_model.h
    src/viewmodel/alarm_list_model.cpp
)
target_link_libraries(ip_viewmodel
    PUBLIC  ip_data
            ip_service
            Qt${QT_VERSION_MAJOR}::Core
            Qt${QT_VERSION_MAJOR}::Qml)

# ---- ip_quick：自定义 QML 组件（图表等） ------------------------------------
# 单独成库：这些类依赖 QtQuick 的渲染管线，与 ViewModel 的职责不同
add_library(ip_quick STATIC
    src/quick/trend_chart_item.h
    src/quick/trend_chart_item.cpp
    src/quick/trend_chart_node.h
    src/quick/trend_chart_node.cpp
)
target_include_directories(ip_quick PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(ip_quick
    PUBLIC  Qt${QT_VERSION_MAJOR}::Core
            Qt${QT_VERSION_MAJOR}::Quick)

# ---- ip_app：主程序 ------------------------------------------------------
add_executable(ip_app
    src/app/main.cpp
    qml/qml.qrc
)
target_link_libraries(ip_app PRIVATE
    ip_viewmodel
    ip_quick
    Qt${QT_VERSION_MAJOR}::Gui
    Qt${QT_VERSION_MAJOR}::Quick
    Qt${QT_VERSION_MAJOR}::Qml
    Qt${QT_VERSION_MAJOR}::QuickControls2)

# ---- 测试 -------------------------------------------------------------------
enable_testing()

add_executable(tst_core tests/tst_core.cpp)
target_link_libraries(tst_core PRIVATE ip_data Qt${QT_VERSION_MAJOR}::Test)
add_test(NAME tst_core COMMAND tst_core)

add_executable(tst_data tests/tst_data.cpp)
target_link_libraries(tst_data PRIVATE ip_data Qt${QT_VERSION_MAJOR}::Test)
add_test(NAME tst_data COMMAND tst_data)

# W7：工单 SKIP LOCKED 与 LISTEN/NOTIFY
add_executable(tst_workorder tests/tst_workorder.cpp)
target_link_libraries(tst_workorder PRIVATE ip_service Qt${QT_VERSION_MAJOR}::Test)
add_test(NAME tst_workorder COMMAND tst_workorder)

# W5：报警状态机与去抖
add_executable(tst_alarm tests/tst_alarm.cpp)
target_link_libraries(tst_alarm PRIVATE ip_service Qt${QT_VERSION_MAJOR}::Test)
add_test(NAME tst_alarm COMMAND tst_alarm)

# W4：看板布局持久化与乐观锁
add_executable(tst_dashboard tests/tst_dashboard.cpp)
target_link_libraries(tst_dashboard PRIVATE ip_viewmodel Qt${QT_VERSION_MAJOR}::Test)
add_test(NAME tst_dashboard COMMAND tst_dashboard)

# W3：COPY 写入 / 分区管理 / 降采样查询
add_executable(tst_writer tests/tst_writer.cpp)
target_link_libraries(tst_writer PRIVATE ip_data Qt${QT_VERSION_MAJOR}::Test)
add_test(NAME tst_writer COMMAND tst_writer)

# W2：环形缓冲 / 驱动工厂 / 模拟器 / 端到端采集
add_executable(tst_acquisition
    tests/tst_acquisition.cpp
    src/simulator/device_simulator.h
    src/simulator/device_simulator.cpp
)
target_link_libraries(tst_acquisition PRIVATE
    ip_service
    Qt${QT_VERSION_MAJOR}::Test
    Qt${QT_VERSION_MAJOR}::SerialBus)
add_test(NAME tst_acquisition COMMAND tst_acquisition)

# ---- 测试的运行环境 -----------------------------------------------------------
# tst_* 只链接 Qt5Test 和 ip_data，windeployqt 从没给它们部署过 DLL：
# Qt5Testd.dll、以及 libpq 的 libintl/libwinpthread 都不在产物目录里。
# 这些测试之前能跑，纯粹是因为用户 PATH 里正好有 Qt\bin 和 PostgreSQL\bin。
# 换台机器、或在 Qt Creator 里用别的 kit 跑，就会 0xC0000135
# （进程还没进 main 就退出，没有任何提示）。
#
# 修法：给 ctest 的测试显式补 PATH，不依赖用户环境变量。
# 注意 Windows 的 DLL 搜索顺序里 exe 所在目录优先于 PATH，
# 所以这里只需补齐"不在产物目录里"的那些 DLL 的位置。
# 测试 target 名单：后面部署 Qt Test DLL 也要用，所以定义在 if 外面
set(_ip_all_tests tst_core tst_data tst_workorder tst_alarm
                  tst_dashboard tst_writer tst_acquisition)

if(WIN32)
    set(_ip_test_paths "")
    foreach(_p ${CMAKE_PREFIX_PATH})
        if(EXISTS "${_p}/bin")
            list(APPEND _ip_test_paths "${_p}/bin")
        endif()
    endforeach()
    if(LibPQ_DLL)
        get_filename_component(_ip_libpq_bin "${LibPQ_DLL}" DIRECTORY)
        list(APPEND _ip_test_paths "${_ip_libpq_bin}")
    endif()

    if(_ip_test_paths)
        # list(JOIN) 得到 Windows 风格的 "a;b;c"，再整体转义，
        # 否则 CMake 会把分号当成 ENVIRONMENT 的条目分隔符。
        list(JOIN _ip_test_paths ";" _ip_path_joined)
        string(REPLACE ";" "\\;" _ip_path_escaped "${_ip_path_joined}")

        set_tests_properties(${_ip_all_tests} PROPERTIES
            ENVIRONMENT "PATH=${_ip_path_escaped}")
    endif()
endif()

# ---- 部署：windeployqt 不认 libpq.dll，这里显式补 ---------------
if(WIN32)
    find_program(WINDEPLOYQT windeployqt HINTS ${Qt5_DIR}/../../../bin ${Qt6_DIR}/../../../bin)
    if(WINDEPLOYQT)
        add_custom_command(TARGET ip_app POST_BUILD
            COMMAND ${WINDEPLOYQT} --no-translations --qmldir ${CMAKE_CURRENT_SOURCE_DIR}/qml
                    $<TARGET_FILE:ip_app>
            COMMENT "windeployqt: deploying Qt runtime")
    endif()
    # libpq 的完整运行时闭包（libpq + OpenSSL + gettext/iconv/pthread）。
    # 只拷 libpq.dll 不够：它依赖 libintl-9，libintl-9 又依赖
    # libwinpthread-1 和 libiconv-2。漏一个就是 0xC0000135，
    # 而且 Windows 不会告诉你是哪个 —— 清单由 FindLibPQ.cmake 维护。
    if(LibPQ_SSL_DLLS)
        add_custom_command(TARGET ip_app POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${LibPQ_SSL_DLLS} $<TARGET_FILE_DIR:ip_app>
            COMMENT "deploy libpq runtime dlls (libpq + OpenSSL + gettext)")
    endif()

    # 测试程序链接 Qt5Test，而 windeployqt 只给 ip_app 部署，
    # 不会带 Qt5Testd.dll。缺了它，tst_* 在 Qt Creator 里点运行会
    # 直接 0xC0000135 退出。这里把 Qt 的 Test 模块也补进产物目录。
    foreach(_tgt ${_ip_all_tests})
        if(TARGET ${_tgt})
            add_custom_command(TARGET ${_tgt} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "$<TARGET_FILE:Qt${QT_VERSION_MAJOR}::Test>"
                        "$<TARGET_FILE_DIR:${_tgt}>"
                COMMENT "deploy Qt Test runtime for ${_tgt}")
        endif()
    endforeach()
endif()
