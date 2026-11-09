$ErrorActionPreference = 'Stop'
$ROOT = Split-Path -Parent $PSScriptRoot
$ZIG = if ($env:ZIG) { $env:ZIG } else { "$ROOT\tools\zig-windows-x86_64-0.13.0\zig.exe" }
$INC = "$ROOT\sysroot\vlc\include"
$LIB = "$ROOT\sysroot\vlc\lib"
if (!(Test-Path "$INC\vlc\vlc.h")) { throw "VLC headers missing: import Debian libvlc-dev into $INC" }
if (!(Test-Path "$LIB\libvlc.so")) { throw "libvlc missing: import Debian libvlc5 into $LIB" }
New-Item -ItemType Directory -Force "$ROOT\dist" | Out-Null
$out = "$ROOT\dist\vlc-player"
& $ZIG cc -target aarch64-linux-gnu.2.36 -O2 -Wall -Wextra `
    -I $INC -L $LIB "$ROOT\device\vlc-player.c" `
    -Wl,--allow-shlib-undefined -lvlc -o $out
if ($LASTEXITCODE -ne 0) { throw "vlc-player build failed ($LASTEXITCODE); do not deploy an old binary" }
Get-FileHash -Algorithm SHA256 $out
Write-Host "Built $out (raw-frame libVLC backend)"
