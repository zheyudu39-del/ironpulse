# =============================================================================
# package.ps1 —— 生成可分发目录与 zip 包
#
# 用法：
#   .\package.ps1                 用已有的 build\release 产物打包
#   .\package.ps1 -Rebuild        先构建 Release 再打包
#
# 产物：
#   dist\IronPulse-<版本>\        可直接运行的绿色目录
#   dist\IronPulse-<版本>.zip     同上的压缩包
#
# 为什么不用 NSIS：本机没有安装 NSIS，且安装包对"简历项目"没有额外价值 ——
# 面试官更可能直接解压运行。绿色包 + 一份"双击即可"的说明反而更省事。
# 需要安装程序时再装 NSIS，把这里生成的 dist 目录作为源即可。
# =============================================================================

param(
    [switch]$Rebuild
)

$ErrorActionPreference = 'Stop'

# windeployqt 找 VC 运行库依赖 VCINSTALLDIR。这里没有跑 vcvars，
# 手动指过去即可；不设的话它会警告并把 stderr 变成 PowerShell 错误。
if (-not $env:VCINSTALLDIR) {
    $env:VCINSTALLDIR = 'C:\Program Files\Microsoft Visual Studio\18\Community\VC\'
}

$root      = $PSScriptRoot
$version   = '0.2.0'
# Ninja 是单配置生成器，产物直接落在 binaryDir 里（不像 VS 会多一层 Release\）。
# 用 VS 生成器时这里要改成 'build\release\Release'。
$buildDir  = Join-Path $root 'build\release'
$distRoot  = Join-Path $root 'dist'
$distDir   = Join-Path $distRoot "IronPulse-$version"
$zipPath   = Join-Path $distRoot "IronPulse-$version.zip"

$qtBin     = 'E:\Qt\5.15.2\msvc2019_64\bin'
$qtDeploy  = 'E:\Qt\5.15.2\msvc2019_64\bin\windeployqt.exe'
$cmake     = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$vcRedist  = 'C:\Program Files\Microsoft Visual Studio\18\Community\VC\Redist\MSVC\14.51.36231\x64\Microsoft.VC145.CRT'
$libpqDir  = 'D:\PostgreSQL\bin'

if ($Rebuild) {
    Write-Host "==> 构建 Release" -ForegroundColor Cyan
    # 必须和 build.ps1 一样先加载 MSVC 环境，否则 Ninja 找不到 cl.exe。
    $vcvars = 'C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat'
    $ninja  = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja'
    if (-not (Test-Path (Join-Path $root 'build\release\build.ninja'))) {
        $cfg = "call `"$vcvars`" >nul 2>&1 && set `"PATH=$ninja;%PATH%`" && cd /d `"$root`" && `"$cmake`" --preset release"
        cmd /c $cfg
        if ($LASTEXITCODE -ne 0) { throw "configure 失败" }
    }
    $build = "call `"$vcvars`" >nul 2>&1 && set `"PATH=$ninja;%PATH%`" && `"$cmake`" --build --preset release --target ip_app ip_simulator"
    cmd /c $build
    if ($LASTEXITCODE -ne 0) { throw "构建失败" }
}

if (-not (Test-Path (Join-Path $buildDir 'ip_app.exe'))) {
    throw "找不到 $buildDir\ip_app.exe，先运行 .\package.ps1 -Rebuild"
}

Write-Host "==> 准备分发目录 $distDir" -ForegroundColor Cyan
if (Test-Path $distDir) { Remove-Item $distDir -Recurse -Force }
New-Item -ItemType Directory -Path $distDir -Force | Out-Null

# ---- 1. 可执行文件 ----
Copy-Item (Join-Path $buildDir 'ip_app.exe')       $distDir
Copy-Item (Join-Path $buildDir 'ip_simulator.exe') $distDir

# ---- 2. Qt 运行库：用 windeployqt 重新部署到干净目录 ----
# 不能直接拷 build 目录：那里混着 .lib/.pdb 和别的 exe 的依赖。
Write-Host "    windeployqt" -ForegroundColor DarkGray
& $qtDeploy --release --no-translations --no-system-d3d-compiler `
            --compiler-runtime --qmldir (Join-Path $root 'qml') `
            (Join-Path $distDir 'ip_app.exe')
if ($LASTEXITCODE -ne 0) { throw "windeployqt 失败" }

# 模拟器也依赖 Qt Core/SerialBus，windeployqt 对第二个 exe 只需补它特有的
& $qtDeploy --release --no-translations --no-system-d3d-compiler --no-compiler-runtime `
            (Join-Path $distDir 'ip_simulator.exe') | Out-Null

# ---- 3. libpq 与它的依赖链 ----
# windeployqt 不认识 libpq.dll，必须手工补。
# 注意 libpq 不只是"一个 dll"：它依赖 OpenSSL，以及 gettext/iconv
# （libintl-9 / libiconv-2）。漏一个就是启动即 0xC0000135，
# 而且 Windows 不会告诉你是哪个 —— 只能靠 dumpbin /dependents 逐层查。
# 依赖链（dumpbin /dependents 逐层查出来的）：
#   libpq → libintl-9 → libwinpthread-1 + libiconv-2
#   libpq → libssl-3-x64 → libcrypto-3-x64
Write-Host "    libpq + OpenSSL + gettext" -ForegroundColor DarkGray
foreach ($dll in @('libpq.dll', 'libssl-3-x64.dll', 'libcrypto-3-x64.dll',
                   'libintl-9.dll', 'libiconv-2.dll', 'libwinpthread-1.dll')) {
    $src = Join-Path $libpqDir $dll
    if (-not (Test-Path $src)) { throw "找不到 $src" }
    Copy-Item $src $distDir
}

# ---- 4. MSVC 运行库 ----
# 目标机器可能没装 VC++ Redistributable。整个 CRT 目录一起拷 ——
# 只挑三个必然漏（Qt5Core 依赖 MSVCP140_1.dll，漏了就是启动即
# 0xC0000135 "找不到指定模块"，且没有任何提示，极难排查）。
Write-Host "    MSVC runtime" -ForegroundColor DarkGray
foreach ($f in (Get-ChildItem $vcRedist -Filter '*.dll')) {
    Copy-Item $f.FullName $distDir
}

# ---- 5. 配置模板 ----
$iniExample = Join-Path $root 'config.ini.example'
if (Test-Path $iniExample) {
    Copy-Item $iniExample (Join-Path $distDir 'config.ini.example')
}

# ---- 6. 说明文件 ----
$readme = @"
IronPulse $version —— 工业设备运维平台

运行前提
--------
1. 需要 PostgreSQL 12 或更高版本，且已建库：
     createdb ironpulse
2. 复制 config.ini.example 为 config.ini，填上数据库密码。
   也可以用环境变量覆盖：IP_DB_PASSWORD / IP_DB_HOST / IP_DB_NAME / IP_DB_USER
3. 首次启动会自动建表（迁移内置在程序里，不需要手工执行 SQL）。

快速体验（不接真实设备）
------------------------
  ip_simulator.exe --devices 12 --port 5020
  ip_app.exe

  想看到报警：ip_simulator.exe --devices 12 --overheat 3
  想看到工单：先在「报警」页把报警转成工单，再到「工单」页领取。

命令行参数
----------
  --page <key>        启动页：overview/devices/detail/history/dashboard/alarms/workorders/settings
  --self-test         不开界面，直接验证工单抢单与状态机
  --seed-orders N     造 N 条待领取工单（演示前准备数据）
  --help              查看全部参数

日志与崩溃转储
--------------
  日志：程序目录下的 logs\ironpulse.log（超过 8MB 自动轮转）
  崩溃：程序目录下的 logs\*.dmp（用 Visual Studio 直接打开可看到调用栈）
"@
$readme | Out-File -FilePath (Join-Path $distDir 'README.txt') -Encoding UTF8

# ---- 6.5 依赖完整性检查 ----
# 手工维护 DLL 清单必然会漏（libwinpthread 就是这样漏掉的）。
# 这里用 dumpbin 把 dist 里所有 PE 文件的导入表扫一遍，
# 凡是"既不在 dist 也不在系统白名单"的，直接报错终止打包。
Write-Host "==> 检查依赖完整性" -ForegroundColor Cyan

# 桌面端用不到虚拟键盘（那是触摸屏/嵌入式场景），
# 它的插件会拖一个 20MB 的 Qt5VirtualKeyboard.dll。直接删掉，
# 既省体积也避免"检查器报缺失 → 为凑数去拷无用库"。
foreach ($p in @('platforminputcontexts\qtvirtualkeyboardplugin.dll', 'virtualkeyboard')) {
    $target = Join-Path $distDir $p
    if (Test-Path $target) { Remove-Item $target -Recurse -Force }
}
$dumpbin = Get-ChildItem 'C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC' -Recurse -Filter dumpbin.exe -ErrorAction SilentlyContinue |
           Where-Object { $_.FullName -match 'Hostx64\\x64' } | Select-Object -First 1
if (-not $dumpbin) {
    Write-Host "    跳过（找不到 dumpbin.exe）" -ForegroundColor Yellow
} else {
    $present = @{}
    Get-ChildItem $distDir -Recurse -Include *.dll, *.exe | ForEach-Object { $present[$_.Name.ToLower()] = $true }

    # Windows 自带、由系统目录提供，不需要随包分发
    $systemDlls = @(
        'kernel32.dll','user32.dll','gdi32.dll','advapi32.dll','shell32.dll','ole32.dll',
        'oleaut32.dll','ws2_32.dll','secur32.dll','wldap32.dll','mpr.dll','userenv.dll',
        'version.dll','netapi32.dll','winmm.dll','d3d11.dll','dxgi.dll','d3dcompiler_47.dll',
        'dbghelp.dll','imm32.dll','uxtheme.dll','dwmapi.dll','iphlpapi.dll','crypt32.dll',
        'bcrypt.dll','ncrypt.dll','normaliz.dll','dnsapi.dll','winhttp.dll','psapi.dll',
        'setupapi.dll','propsys.dll','shlwapi.dll','comdlg32.dll','winspool.drv','odbc32.dll',
        'msvcrt.dll','wininet.dll','urlmon.dll','opengl32.dll','glu32.dll','wsock32.dll',
        'cabinet.dll','d3d9.dll','d3d12.dll','dcomp.dll','imagehlp.dll','msi.dll',
        'rpcrt4.dll','wintrust.dll','wtsapi32.dll'
    )

    $missing = @{}
    foreach ($pe in (Get-ChildItem $distDir -Recurse -Include *.dll, *.exe)) {
        & $dumpbin.FullName /dependents $pe.FullName 2>&1 |
            Select-String -Pattern '^\s+([A-Za-z0-9_.\-]+\.dll)' | ForEach-Object {
                $n = $_.Matches[0].Groups[1].Value
                $lower = $n.ToLower()
                if ($lower -match '^api-ms-|^ext-ms-') { return }
                if ($systemDlls -contains $lower) { return }
                if ($present.ContainsKey($lower)) { return }
                $missing[$n] = $true
            }
    }

    if ($missing.Count -gt 0) {
        Write-Host "    缺失依赖：" -ForegroundColor Red
        $missing.Keys | Sort-Object | ForEach-Object { Write-Host "      $_" -ForegroundColor Red }
        throw "分发目录缺少 DLL，补进 package.ps1 的拷贝清单后重试"
    }
    Write-Host "    通过（所有导入都已满足）" -ForegroundColor Green
}

# ---- 7. 打 zip ----
Write-Host "==> 打包 $zipPath" -ForegroundColor Cyan
if (Test-Path $zipPath) { Remove-Item $zipPath -Force }
Compress-Archive -Path $distDir -DestinationPath $zipPath -CompressionLevel Optimal

$dirSize = (Get-ChildItem $distDir -Recurse | Measure-Object -Property Length -Sum).Sum
$zipSize = (Get-Item $zipPath).Length
Write-Host ""
Write-Host "完成：" -ForegroundColor Green
Write-Host ("  目录  {0}  ({1:N1} MB)" -f $distDir, ($dirSize / 1MB))
Write-Host ("  压缩包 {0}  ({1:N1} MB)" -f $zipPath, ($zipSize / 1MB))
Write-Host ("  文件数 {0}" -f (Get-ChildItem $distDir -Recurse -File | Measure-Object).Count)
