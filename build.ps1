# build.ps1 —— 一键构建（自动加载 MSVC 环境）
#
# 用法：
#   .\build.ps1              Debug 构建
#   .\build.ps1 -Config release
#   .\build.ps1 -Test        构建后跑 ctest
#   .\build.ps1 -DbCheck     构建后连库验证迁移

param(
    [ValidateSet('debug', 'release', 'qt6-debug')]
    [string]$Config = 'debug',
    [switch]$Test,
    [switch]$DbCheck,
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'

$vcvars = 'C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat'
$cmake  = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$ninja  = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja'

if (-not (Test-Path $cmake)) { throw "找不到 cmake：$cmake" }

$root = $PSScriptRoot
$buildDir = Join-Path $root "build\$Config"

if ($Clean -and (Test-Path $buildDir)) {
    Write-Host "清理 $buildDir" -ForegroundColor Yellow
    Remove-Item -Recurse -Force $buildDir
}

# 用 vcvars 环境跑 cmake（Ninja 需要 cl.exe 在 PATH 里）
function Invoke-InVcVars {
    param([string]$Command)
    $full = "call `"$vcvars`" >nul 2>&1 && set `"PATH=$ninja;%PATH%`" && $Command"
    cmd /c $full
    if ($LASTEXITCODE -ne 0) { throw "命令失败（exit $LASTEXITCODE）：$Command" }
}

Write-Host "==> configure ($Config)" -ForegroundColor Cyan
Invoke-InVcVars "`"$cmake`" --preset $Config"

Write-Host "==> build" -ForegroundColor Cyan
Invoke-InVcVars "`"$cmake`" --build --preset $Config"

$exeDir = $buildDir
Write-Host "==> 产物：$exeDir" -ForegroundColor Green
Get-ChildItem $exeDir -Filter '*.exe' | ForEach-Object { "    $($_.Name)" }

if ($Test) {
    Write-Host "==> ctest" -ForegroundColor Cyan
    # Qt 的 DLL 必须在 PATH 里，否则测试进程起不来。
    # 只跑 tst_core/tst_data 会漏掉报警、工单、写入这些核心测试，
    # 所以这里直接跑 ctest —— 它认识全部 7 个套件。
    $env:PATH = "E:\Qt\5.15.2\msvc2019_64\bin;$env:PATH"
    Invoke-InVcVars "`"$cmake`" --build --preset $Config"
    $ctest = Join-Path (Split-Path $cmake) 'ctest.exe'
    Push-Location $exeDir
    try {
        & $ctest --output-on-failure
        if ($LASTEXITCODE -ne 0) { throw "ctest 失败（exit $LASTEXITCODE）" }
    } finally {
        Pop-Location
    }
}

if ($DbCheck) {
    Write-Host "==> db check" -ForegroundColor Cyan
    $env:PATH = "E:\Qt\5.15.2\msvc2019_64\bin;$env:PATH"
    & (Join-Path $exeDir 'ip_dbcheck.exe') --verbose
    if ($LASTEXITCODE -ne 0) { throw "ip_dbcheck 失败（exit $LASTEXITCODE）" }
}
