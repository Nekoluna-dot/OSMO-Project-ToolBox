# get-toolchain.ps1 - 下载/检查 zig 交叉编译器（0.16.0，Windows x64）
#   zig.exe 有 169MB，超过 GitHub 单文件 100MB 限制，所以不进仓库，按需下载。
$ErrorActionPreference = "Stop"
$ROOT = Split-Path -Parent $PSScriptRoot
$TOOLS = Join-Path $ROOT "tools"

$found = Get-ChildItem $TOOLS -Directory -Filter "zig-*" -ErrorAction SilentlyContinue |
         Where-Object { Test-Path (Join-Path $_.FullName "zig.exe") } | Select-Object -First 1
if ($found) {
    Write-Host "已存在: $($found.FullName)"
    & (Join-Path $found.FullName "zig.exe") version
    exit 0
}

$ver = "0.16.0"
$url = "https://ziglang.org/download/$ver/zig-windows-x86_64-$ver.zip"
$zip = Join-Path $env:TEMP "zig-$ver.zip"
Write-Host "下载 $url"
Invoke-WebRequest -Uri $url -OutFile $zip -UseBasicParsing -TimeoutSec 600
Write-Host ("下载完成: {0:N1} MB" -f ((Get-Item $zip).Length / 1MB))

$tmp = Join-Path $env:TEMP "zig-extract"
if (Test-Path $tmp) { Remove-Item $tmp -Recurse -Force }
Expand-Archive -Path $zip -DestinationPath $tmp -Force
$dir = Get-ChildItem $tmp -Directory | Select-Object -First 1
if (-not $dir) { throw "解压后找不到目录" }
New-Item -ItemType Directory -Force $TOOLS | Out-Null
Move-Item $dir.FullName (Join-Path $TOOLS $dir.Name) -Force
Remove-Item $zip -Force

Write-Host "安装到: tools\$($dir.Name)"
& (Join-Path $TOOLS "$($dir.Name)\zig.exe") version