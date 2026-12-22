# Builds clang-23.exe for the Windows release: clang for Windows programs
# (x86), and for the microcontrollers hxide's projects are for: ARM and
# RISC-V. AArch64 is there because llvm-mingw's clang has it.
#
#   tools\release\build-clang-windows.ps1 [-Archive FILE] [-Jobs N]
#
# llvm-mingw's own clang has no RISC-V. This one is the same LLVM version
# and takes its place in the package (tools/release-windows.sh); lld, the
# headers and everything else stay llvm-mingw's. It is one file that needs
# no DLLs, so clangd and lldb keep the ones they were built with.
#
# Needs MSYS2 with mingw64 cmake, ninja and g++ (C:\msys64), about 5 GB of
# disk, and an hour or so. -Archive is LLVM's source release if you have it
# already; otherwise gh downloads it. Either way it is checked against its
# SHA-256 and GitHub's attestation. Makes build\llvm\clang-23.exe.
param(
    [string]$Archive = '',
    [int]$Jobs = 0
)
$ErrorActionPreference = 'Continue'                      # native tools warn on stderr: go by exit codes

$Version = '23.1.8'                                      # llvm-mingw's, whose lib\clang\23 it uses
$Sha256 = '3c29e3e3f31b01df916fabbbf3590bb1901e6e88f96daa1891f9722a33916433'
$Name = "llvm-project-$Version.src.tar.xz"

$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$work = Join-Path $root 'build\llvm'
$src = Join-Path $work 'src'
$obj = Join-Path $work 'obj'
$env:PATH = "C:\msys64\mingw64\bin;C:\msys64\usr\bin;$env:PATH"
New-Item -ItemType Directory -Force (Join-Path $work 'tmp') | Out-Null
$env:TMP = $env:TEMP = $env:TMPDIR = Join-Path $work 'tmp'
if ($Jobs -le 0) { $Jobs = [Math]::Max(1, [Environment]::ProcessorCount - 6) }

if (-not $Archive) {
    $Archive = Join-Path $work $Name
    if (-not (Test-Path $Archive)) {
        gh release download "llvmorg-$Version" -R llvm/llvm-project -D $work -p $Name
        if ($LASTEXITCODE -ne 0) { throw 'the download failed' }
    }
}
$got = (Get-FileHash -Algorithm SHA256 $Archive).Hash.ToLower()
if ($got -ne $Sha256) { throw "$Archive has SHA-256 $got, not $Sha256" }
gh attestation verify $Archive --repo llvm/llvm-project | Out-Null
if ($LASTEXITCODE -ne 0) { throw "$Archive failed its attestation check" }

$stamp = Join-Path $src '.unpacked'
if (-not (Test-Path $stamp)) {
    New-Item -ItemType Directory -Force $src | Out-Null
    $parts = 'llvm', 'clang', 'cmake', 'third-party', 'libc' | ForEach-Object { "llvm-project-$Version.src/$_" }
    # Symlinks in LLVM utilities not built here fail on Windows: look for what matters instead.
    & C:\msys64\usr\bin\tar.exe -xJf (cygpath -u $Archive) -C (cygpath -u $src) --strip-components=1 `
        --exclude='*/test/*' --exclude='*/unittests/*' @parts 2>$null
    foreach ($f in 'llvm\CMakeLists.txt', 'clang\CMakeLists.txt', 'third-party\siphash', 'libc\CMakeLists.txt') {
        if (-not (Test-Path (Join-Path $src $f))) { throw "unpacking failed: no $f" }
    }
    Set-Content $stamp $Version
}

$flags = @(
    '-S', (Join-Path $src 'llvm'), '-B', $obj, '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_C_COMPILER=gcc', '-DCMAKE_CXX_COMPILER=g++',
    '-DLLVM_ENABLE_PROJECTS=clang',
    '-DLLVM_TARGETS_TO_BUILD=X86;ARM;AArch64;RISCV',
    # As llvm-mingw's: Windows programs by default, with its libraries and lld.
    '-DLLVM_DEFAULT_TARGET_TRIPLE=x86_64-w64-windows-gnu',
    '-DCLANG_DEFAULT_LINKER=lld', '-DCLANG_DEFAULT_RTLIB=compiler-rt',
    '-DCLANG_DEFAULT_UNWINDLIB=libunwind', '-DCLANG_DEFAULT_CXX_STDLIB=libc++',
    # Only the compiler.
    '-DLLVM_INCLUDE_TESTS=OFF', '-DCLANG_INCLUDE_TESTS=OFF', '-DLLVM_INCLUDE_BENCHMARKS=OFF',
    '-DLLVM_INCLUDE_EXAMPLES=OFF', '-DLLVM_INCLUDE_DOCS=OFF', '-DCLANG_INCLUDE_DOCS=OFF',
    '-DLLVM_BUILD_TOOLS=OFF', '-DLLVM_ENABLE_PLUGINS=OFF', '-DCLANG_PLUGIN_SUPPORT=OFF',
    '-DLLVM_ENABLE_ZLIB=OFF', '-DLLVM_ENABLE_ZSTD=OFF', '-DLLVM_ENABLE_LIBXML2=OFF',
    '-DLLVM_ENABLE_LIBEDIT=OFF', '-DLLVM_ENABLE_BINDINGS=OFF',
    # One file, no DLLs beside it.
    '-DLLVM_STATIC_LINK_CXX_STDLIB=ON', '-DCMAKE_EXE_LINKER_FLAGS=-static -s',
    '-DLLVM_APPEND_VC_REV=OFF'
)
cmake @flags
if ($LASTEXITCODE -ne 0) { throw 'configuring LLVM failed' }
# With many jobs Windows now and then refuses to open a file; ninja goes on where it stopped.
for ($try = 1; $try -le 4; $try++) {
    ninja -C $obj -j $Jobs clang
    if ($LASTEXITCODE -eq 0) { break }
    Write-Host "ninja stopped (try $try)"
}
if ($LASTEXITCODE -ne 0) { throw 'building clang failed' }
Copy-Item (Join-Path $obj 'bin\clang.exe') (Join-Path $work 'clang-23.exe') -Force
& (Join-Path $work 'clang-23.exe') --print-targets
Write-Host "built: $(Join-Path $work 'clang-23.exe')"
