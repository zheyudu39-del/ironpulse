# FindLibPQ.cmake — 定位 PostgreSQL 客户端库
#
# 为什么不用 Qt 的 QPSQL 驱动而直连 libpq（ADR-001）：
#   1. QSqlDatabase 的连接有线程亲和性，跨线程共享会崩；自建连接池需要底层句柄。
#   2. QPSQL 不暴露 COPY 协议（批量写入快一个数量级）与 LISTEN/NOTIFY 的异步语义。
#   3. 需要精确控制 SQLSTATE 错误码做重试（40001/40P01）。
#   代价：要自己管连接生命周期、重连、DLL 部署 —— 这正是本项目想展示的能力。
#
# 用法：设置 LibPQ_ROOT 或环境变量 LIBPQ_ROOT 指向 PostgreSQL 安装根目录
#   cmake -DLibPQ_ROOT="D:/PostgreSQL" ..

set(_libpq_hints
    ${LibPQ_ROOT}
    $ENV{LIBPQ_ROOT}
    "D:/PostgreSQL"
    "C:/Program Files/PostgreSQL/18"
    "C:/Program Files/PostgreSQL/17"
    "C:/Program Files/PostgreSQL/16"
    "C:/Program Files/PostgreSQL/15")

find_path(LibPQ_INCLUDE_DIR
    NAMES libpq-fe.h
    HINTS ${_libpq_hints}
    PATH_SUFFIXES include include/postgresql)

find_library(LibPQ_LIBRARY
    NAMES libpq
    HINTS ${_libpq_hints}
    PATH_SUFFIXES lib lib/postgresql)

# 运行期 DLL（Windows）：libpq.dll + 它依赖的 OpenSSL
find_file(LibPQ_DLL
    NAMES libpq.dll
    HINTS ${_libpq_hints}
    PATH_SUFFIXES bin lib)

if(LibPQ_DLL)
    get_filename_component(_libpq_bin "${LibPQ_DLL}" DIRECTORY)

    # libpq 在 Windows 上不是"一个 dll"，而是一条依赖链：
    #   libpq → libssl-3-x64 → libcrypto-3-x64
    #   libpq → libintl-9 → libwinpthread-1 + libiconv-2
    #
    # 漏掉 libintl/libwinpthread 的症状是：exe 双击即 0xC0000135，
    # 没有任何提示，且 configure/构建全部成功 —— 极难定位。
    # 之前只拷了 libpq + OpenSSL，只是因为本机 PATH 里有 D:\PostgreSQL\bin
    # 才"看起来能跑"；换台机器或换个 kit 立刻暴露。
    #
    # 这里把 libpq 的整个运行时闭包都收进来，而不是手工维护一份会过期的清单。
    set(LibPQ_RUNTIME_DLLS)
    foreach(_dep libpq.dll
                 libssl-3-x64.dll libcrypto-3-x64.dll
                 libintl-9.dll libiconv-2.dll libwinpthread-1.dll)
        if(EXISTS "${_libpq_bin}/${_dep}")
            list(APPEND LibPQ_RUNTIME_DLLS "${_libpq_bin}/${_dep}")
        endif()
    endforeach()

    # 兼容旧变量名（CMakeLists 与 package.ps1 仍在用）
    set(LibPQ_SSL_DLLS ${LibPQ_RUNTIME_DLLS})
endif()

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(LibPQ
    REQUIRED_VARS LibPQ_LIBRARY LibPQ_INCLUDE_DIR
    VERSION_VAR LibPQ_VERSION)

if(LibPQ_FOUND AND NOT TARGET LibPQ::LibPQ)
    add_library(LibPQ::LibPQ UNKNOWN IMPORTED)
    set_target_properties(LibPQ::LibPQ PROPERTIES
        IMPORTED_LOCATION "${LibPQ_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${LibPQ_INCLUDE_DIR}")
endif()

mark_as_advanced(LibPQ_INCLUDE_DIR LibPQ_LIBRARY LibPQ_DLL)
