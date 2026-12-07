<#
.SYNOPSIS
  Build (if needed) and play the SWBF3 recomp: one command from a fresh clone.

.DESCRIPTION
  tools\run.ps1 -Data D:\SWBF3\DATA
  -Data is YOUR game's extracted disc folder (it holds sys\main.dol, files\,
  disc\, ticket.bin, tmd.bin, cert.bin). It is only read, never written.
  First run: applies patches\wiikit-local.patch, clones the Vulkan renderer's
  sources (NVRHI, glslang, Vulkan-Headers, the FidelityFX SDK's FSR files, pinned), downloads SDL3 and the symbol
  table (pinned, sha256-checked) into deps\, recompiles main.dol into build\,
  builds wiiboot, makes the run folder (default .\run) with Dolphin's free
  fonts and DSP coefficients. Later runs just start the game.
  Needs: Python 3.12+ (py launcher), CMake, Ninja, MinGW-w64 g++ on PATH, git.
#>
[CmdletBinding(PositionalBinding = $false)]
param(
    [string]$Data = $env:SWBF3_DATA,
    [string]$Run = '',
    [string]$Window = '1280x720',
    [switch]$Fullscreen,
    [switch]$Rebuild,
    [Parameter(ValueFromRemainingArguments = $true)][string[]]$Extra = @()
)
$ErrorActionPreference = 'Stop'
$Repo = Split-Path -Parent $PSScriptRoot
if (-not $Run) { $Run = Join-Path $Repo 'run' }
$Exe = Join-Path $Repo 'build\cmake-gcc\wiiboot.exe'
$Deps = Join-Path $Repo 'deps'

function Fail($m) { Write-Host "run.ps1: $m" -ForegroundColor Red; exit 1 }
function Step($m) { Write-Host "== $m" -ForegroundColor Cyan }
# .NET instead of Get-FileHash / Expand-Archive: those fail to load in Windows
# PowerShell started from another shell with pwsh's PSModulePath
function Get-Sha256($p) {
    $f = [IO.File]::OpenRead($p)
    try { -join ([Security.Cryptography.SHA256]::Create().ComputeHash($f) | ForEach-Object { $_.ToString('X2') }) } finally { $f.Dispose() }
}
function Need($cmd, $hint) { if (-not (Get-Command $cmd -ErrorAction SilentlyContinue)) { Fail "$cmd not found: $hint" } }
# Download $url to $out unless it is there with the right sha256.
function Get-Pinned($url, $out, $sha) {
    if (-not ((Test-Path $out) -and (Get-Sha256 $out) -eq $sha)) {
        Write-Host "   downloading $url"
        Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $out
        $got = (Get-Sha256 $out)
        if ($got -ne $sha) { Remove-Item $out; Fail "sha256 mismatch for $url ($got)" }
    }
}
function Get-Python {
    foreach ($v in '-3.13', '-3.12', '-3.14') { cmd /c "py $v -c pass 2>nul"; if ($LASTEXITCODE -eq 0) { return $v } }
    Fail 'Python 3.12+ not found (py launcher; wiikit needs PEP 701)'
}

if ($Data -and -not (Test-Path (Join-Path $Data 'sys\main.dol'))) { Fail "no sys\main.dol under -Data $Data" }
if ($Data -and (Resolve-Path $Run -ErrorAction SilentlyContinue).Path -like "$((Resolve-Path $Data).Path)*") { Fail '-Run must not be inside -Data' }

# ---- build -----------------------------------------------------------------------------------
if ($Rebuild -or -not (Test-Path $Exe)) {
    if (-not $Data) { Fail 'first run: pass -Data <your game''s DATA folder> (or set SWBF3_DATA)' }
    Need git 'install Git for Windows'; Need cmake 'install CMake'; Need ninja 'install Ninja (pip install ninja works)'
    Need g++ 'install MinGW-w64 (g++ 13+) and put its bin on PATH'; Need py 'install Python 3.12+'
    $py = Get-Python
    Step 'submodules and the local wiikit patch'
    git -C $Repo submodule update --init --recursive
    $patch = Join-Path $Repo 'patches\wiikit-local.patch'
    $wk = Join-Path $Repo 'third_party\wiikit'
    # through cmd: native stderr under ErrorActionPreference=Stop would end the script
    cmd /c "git -C `"$wk`" apply --check `"$patch`" 2>nul"
    if ($LASTEXITCODE -eq 0) { git -C $wk apply $patch }
    else { cmd /c "git -C `"$wk`" apply --reverse --check `"$patch`" 2>nul"; if ($LASTEXITCODE -ne 0) { Fail 'patches\wiikit-local.patch neither applies nor is applied' } }

    New-Item -ItemType Directory -Force $Deps | Out-Null
    $sdl = Join-Path $Deps 'SDL3-3.4.20'
    if (-not (Test-Path $sdl)) {
        Step 'SDL3 3.4.20 (official MinGW dev release)'
        $zip = Join-Path $Deps 'SDL3-devel-3.4.20-mingw.zip'
        Get-Pinned 'https://github.com/libsdl-org/SDL/releases/download/release-3.4.20/SDL3-devel-3.4.20-mingw.zip' $zip `
            '5D321D3D2D499CFABAD3023921E4B56BBEC03558060F4E195CE626D200126442'
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        [IO.Compression.ZipFile]::ExtractToDirectory($zip, $Deps)
    }
    # the Vulkan renderer's sources, pinned (as tools/get_render_deps.sh); without them the build is GL only
    Step 'renderer sources: NVRHI, glslang, Vulkan-Headers'
    foreach ($d in @(@('nvrhi', 'https://github.com/NVIDIA-RTX/NVRHI', '648f745142a929a1a61c91799a3be1f6969bbcf8'),
                     @('glslang', 'https://github.com/KhronosGroup/glslang', 'eadc336415f50a628aba3a902f4aaf597931925c'),
                     @('Vulkan-Headers', 'https://github.com/KhronosGroup/Vulkan-Headers', 'v1.4.352'))) {
        $dir = Join-Path $Deps $d[0]
        if (-not (Test-Path (Join-Path $dir '.git'))) { cmd /c "git clone -q $($d[1]) `"$dir`" 2>nul"; if ($LASTEXITCODE) { Fail "git clone $($d[1]) failed" } }
        cmd /c "git -C `"$dir`" checkout -q $($d[2]) 2>nul"
        if ($LASTEXITCODE) { cmd /c "git -C `"$dir`" fetch -q origin 2>nul"; cmd /c "git -C `"$dir`" checkout -q $($d[2]) 2>nul" }
        if ($LASTEXITCODE) { Fail "$($d[0]): cannot check out $($d[2])" }
    }
    # AMD FidelityFX SDK 2.4.0 for FSR (as tools/get_render_deps.sh): the ffx API headers (MIT) and the
    # two signed Vulkan DLLs (AMD's licence: binary redistribution allowed), sparse, without the samples
    Step 'FSR: FidelityFX SDK 2.4.0 (headers and the Vulkan DLLs)'
    $ffx = Join-Path $Deps 'FidelityFX-SDK'
    if (-not (Test-Path (Join-Path $ffx '.git'))) {
        cmd /c "git clone -q --filter=blob:none --no-checkout https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK `"$ffx`" 2>nul"
        if ($LASTEXITCODE) { Fail 'git clone FidelityFX-SDK failed' }
    }
    cmd /c "git -C `"$ffx`" sparse-checkout set --no-cone /Kits/FidelityFX/api/include/ /Kits/FidelityFX/upscalers/include/ /Kits/FidelityFX/signedbin/amd_fidelityfx_loader_vk.dll /Kits/FidelityFX/signedbin/amd_fidelityfx_upscaler_vk.dll /Kits/FidelityFX/docs/license.md /3rdpartynotice.md 2>nul"
    cmd /c "git -C `"$ffx`" checkout -q 7539ae8b6568ad29ed78a753404351daf3b5cca7 2>nul"
    if ($LASTEXITCODE) { Fail 'FidelityFX-SDK: cannot check out v2.4.0 (7539ae8)' }
    $np = Join-Path $Repo 'patches\nvrhi-swbf3.patch'
    $nv = Join-Path $Deps 'nvrhi'
    cmd /c "git -C `"$nv`" apply --reverse --check `"$np`" 2>nul"
    if ($LASTEXITCODE) {                                   # not applied, or an older version: from the pinned files
        cmd /c "git -C `"$nv`" checkout -q -- . 2>nul"
        cmd /c "git -C `"$nv`" apply `"$np`" 2>nul"; if ($LASTEXITCODE) { Fail 'patches\nvrhi-swbf3.patch does not apply' }
    }

    $sym = Join-Path $Deps 'guest_symbols_r2.91120a.tsv'
    Get-Pinned 'https://raw.githubusercontent.com/eaxiumnet/swbf3-revival/6992099770589cf7f6e97a0083abcb924b1c20d9/dumps/symbols/guest_symbols_r2.91120a.tsv' `
        $sym 'E7A7C0465584AEB0E373DB7819BCFABF5A3E9E8699C6BC35103473234C588287'

    $dol = Join-Path $Data 'sys\main.dol'
    if ((Get-Sha256 $dol) -ne '3FE0536012DA6CC0A3E6DA240E1790EDFF4E5E05E4EB04FA883F0914FD6C9B5E') {
        Fail "$dol is not the r2.91120a main.dol this port targets"
    }
    Step 'recompiling main.dol (a few minutes)'
    & py $py (Join-Path $Repo 'tools\recomp_swbf3.py') --dol $dol --symbols $sym --out (Join-Path $Repo 'build\recomp')
    if ($LASTEXITCODE) { Fail 'recompile failed' }
    Step 'building wiiboot (10-20 minutes the first time)'
    $gcc = Split-Path -Parent (Get-Command g++).Source
    cmake -S $Repo -B (Join-Path $Repo 'build\cmake-gcc') -G Ninja -DCMAKE_CXX_COMPILER=g++ -DCMAKE_BUILD_TYPE=Release `
        -DCMAKE_CXX_FLAGS_RELEASE=-O1 "-DCMAKE_PREFIX_PATH=$sdl/x86_64-w64-mingw32"
    if ($LASTEXITCODE) { Fail 'cmake configure failed' }
    cmake --build (Join-Path $Repo 'build\cmake-gcc') --target wiiboot
    if ($LASTEXITCODE -or -not (Test-Path $Exe)) { Fail 'build failed' }
}

# ---- run folder ------------------------------------------------------------------------------
if (-not (Test-Path (Join-Path $Run 'extract\sys\fst.bin'))) {
    if (-not $Data) { Fail 'no run folder yet: pass -Data <your game''s DATA folder>' }
    Step "run folder $Run"
    & py (Get-Python) (Join-Path $Repo 'tools\setup_run.py') --data $Data --run $Run
    if ($LASTEXITCODE) { Fail 'setup_run.py failed' }
}
# Dolphin's free fonts (Droid Sans, Apache-2.0) and DSP coefficients (GPL-2.0+), pinned
$fonts = Join-Path $Run 'fonts'
New-Item -ItemType Directory -Force $fonts | Out-Null
$dolphin = 'https://raw.githubusercontent.com/dolphin-emu/dolphin/a5e2a0d97307ef146879a6f46a86d728a3ac2e97/Data/Sys/GC'
@{ 'dsp_coef.bin' = 'D7741279C2E8EC5C5FB318F8FBDD6DE6BF583520D288E836A5383233A4238179'
   'font_japanese.bin' = '38F9F59D505BC4E2D86B0196706195F33AD72B7FE9D029CF263072CDE19D044F'
   'font_western.bin' = '4AD991BE2B0AA305F09B90A79FC50F57833B30B008890B5EF1336CC3D9D0BAE0'
   'font-licenses.txt' = '5CF813CE581CBD1E8DC7D024F7190754842900D66300488BCA6F1531FC1BE86E' }.GetEnumerator() |
    ForEach-Object { Get-Pinned "$dolphin/$($_.Key)" (Join-Path $fonts $_.Key) $_.Value }

# ---- play ------------------------------------------------------------------------------------
$gccbin = ''   # the MinGW runtime DLLs (libstdc++, winpthread) live next to g++
if (Get-Command g++ -ErrorAction SilentlyContinue) { $gccbin = Split-Path -Parent (Get-Command g++).Source }
$wargs = @('extract', '--nand', 'nand', '--fonts', 'fonts', '--keys', (Join-Path $Repo 'config\keys.txt'), '--overrides', (Join-Path $Repo 'config\overrides.txt'),
           '--symbols', (Join-Path $Repo 'build\recomp\symbols.tsv'), '--window', $Window)
if ($Fullscreen) { $wargs += '--fullscreen' }
$wargs += $Extra
$log = Join-Path $Run 'wiiboot.log'
# The command line goes into run\play.cmd (also handy to start the game again)
# and cmd does the redirection: Windows PowerShell would write the log as
# UTF-16 and wrap the game's stderr lines as errors.
$quoted = ($wargs | ForEach-Object { '"' + $_ + '"' }) -join ' '
$cmdfile = Join-Path $Run 'play.cmd'
Set-Content -Encoding Ascii $cmdfile "@cd /d `"$Run`"`r`n@set `"PATH=$gccbin;%PATH%`"`r`n@`"$Exe`" $quoted > `"$log`" 2>&1"
Step "starting (log: $log). Controls: docs\controls.md. F11 fullscreen, Esc pause box."
cmd /c "`"$cmdfile`""
Write-Host "wiiboot exited ($LASTEXITCODE); log: $log"
