# build-lvgl-inc.ps1 — 分批增量编译 lvgl_ui（aarch64-linux, zig）
#
# 为什么不用 build-lvgl.ps1：那条命令把 211 个 .c 一次性喂给 zig cc，LLVM
# 在内存吃紧的机器上会直接 "out of memory"。这里改成
#   1) 分批（默认 40 个源文件一批）用 -r 合成一个 batch.o
#   2) 任何一个头文件比 batch.o 新就整批重编，否则整批跳过
#   3) 最后把所有 batch.o + 两个 .so 链接成 dist/lvgl-ui
# 首次全量约等于原来一次编译的时间，之后改几个文件基本秒出。
param(
    [int]$Batch = 40,
    [switch]$Full            # 忽略缓存，全部重编
)
$ErrorActionPreference = "Stop"
$ROOT = Split-Path -Parent $PSScriptRoot
$ZIG = if ($env:ZIG) { $env:ZIG } else { "$ROOT\tools\zig-windows-x86_64-0.13.0\zig.exe" }

if (-not $env:ZIG_GLOBAL_CACHE_DIR) { $env:ZIG_GLOBAL_CACHE_DIR = "$ROOT\.zig-cache\global" }
if (-not $env:ZIG_LOCAL_CACHE_DIR)  { $env:ZIG_LOCAL_CACHE_DIR  = "$ROOT\.zig-cache\local" }
$env:TEMP = "$ROOT\.tmp"
$env:TMP  = "$ROOT\.tmp"
$OBJDIR = "$ROOT\build\obj"
New-Item -ItemType Directory -Force -Path $env:ZIG_GLOBAL_CACHE_DIR, $env:ZIG_LOCAL_CACHE_DIR, $env:TEMP, $OBJDIR, "$ROOT\dist" | Out-Null

$srcs = @()
$srcs += (Get-ChildItem "$ROOT\vendor\lvgl\src" -Recurse -Filter *.c | ForEach-Object { $_.FullName })
$srcs += (Get-ChildItem "$ROOT\src\lvgl_ui" -Recurse -Filter *.c | ForEach-Object { $_.FullName })
$srcs += "$ROOT\src\secondary_display\config.c"
$srcs += "$ROOT\tools\xdg_shell_min.c"
$srcs = $srcs | Sort-Object

$incs = @(
  '-I', "$ROOT\vendor\lvgl",
  '-I', "$ROOT\src\lvgl_ui",
  '-I', "$ROOT\src\lvgl_ui\ui",
  '-I', "$ROOT\src\lvgl_ui\logic",
  '-I', "$ROOT\sysroot\wl\usr\include",
  '-I', "$ROOT\sysroot\freetype\usr\include\freetype2",
  '-I', "$ROOT\tools",
  '-DLV_CONF_INCLUDE_SIMPLE', '-DXDG_SHELL_STANDARD'
)
$flags = @('cc','-target','aarch64-linux-gnu.2.35','-O2','-g') + $incs

# 头文件最大修改时间：任何头变了就让所有 batch 失效（保守但正确）
$hdrTime = Get-ChildItem "$ROOT\vendor\lvgl","$ROOT\src\lvgl_ui","$ROOT\src\secondary_display","$ROOT\tools" -Recurse -Include *.h -ErrorAction SilentlyContinue |
           Sort-Object LastWriteTime -Descending | Select-Object -First 1
if (-not $hdrTime) { $hdrTime = Get-Date "1970-01-01" }

$nBatch = [math]::Ceiling($srcs.Count / $Batch)
$objs = @()
$built = 0
$skipped = 0

for ($i = 0; $i -lt $nBatch; $i++) {
    $chunk = $srcs[($i * $Batch)..([math]::Min(($i + 1) * $Batch - 1, $srcs.Count - 1))]
    $o = Join-Path $OBJDIR ("b{0:d2}.o" -f $i)
    $objs += $o

    $stale = $Full -or -not (Test-Path $o)
    if (-not $stale) {
        $ot = (Get-Item $o).LastWriteTime
        if ($hdrTime.LastWriteTime -gt $ot) { $stale = $true }
        else {
            foreach ($s in $chunk) { if ((Get-Item $s).LastWriteTime -gt $ot) { $stale = $true; break } }
        }
    }
    if (-not $stale) { $skipped++; continue }

    Write-Host ("batch {0}/{1}: {2} files" -f ($i + 1), $nBatch, $chunk.Count)
    # -r：把这批源文件合成一个可重定位目标文件，内存峰值只有一批的大小
    & $ZIG @flags '-r' @chunk '-o' $o
    if ($LASTEXITCODE -ne 0) { Write-Host "BUILD_RC=$LASTEXITCODE"; exit $LASTEXITCODE }
    $built++
}

Write-Host ("batches built={0} skipped={1}" -f $built, $skipped)

& $ZIG @flags @objs `
    "$ROOT\sysroot\lib\libwayland-client.so.0.20.0" `
    "$ROOT\sysroot\lib\libfreetype.so.6.18.1" `
    '-Wl,--allow-shlib-undefined' `
    '-o' "$ROOT\dist\lvgl-ui"
Write-Host "BUILD_RC=$LASTEXITCODE"
exit $LASTEXITCODE
