# 一键交叉编译 storycam-ui + qs-daemon（aarch64-linux-gnu）
$ErrorActionPreference = "Stop"

# 1) Rust 目标
rustup target add aarch64-unknown-linux-gnu

# 2) 链接器包装 zl.exe（需要 Zig 0.13，路径 C:\zig；有 zig 但无 zl.exe 时自动生成）
if (-not (Test-Path "C:\zig\zl.exe")) {
    if (-not (Test-Path "C:\zig\zig.exe")) { throw "缺少 Zig：从 ziglang.org 下载 0.13.0 并解压到 C:\zig" }
    & "C:\zig\zig.exe" cc -O2 -o "C:\zig\zl.exe" "tools\zl.c"
}

# 3) 构建
Set-Location ui-rs
cargo build --target aarch64-unknown-linux-gnu --release
Set-Location ..

# 4) 收集产物
Copy-Item "C:\bt\aarch64-unknown-linux-gnu\release\storycam-ui" "payload\storycam-ui" -Force
Copy-Item "C:\bt\aarch64-unknown-linux-gnu\release\qs-daemon"   "payload\qs-daemon"   -Force
Write-Host "完成：payload/storycam-ui、payload/qs-daemon"
