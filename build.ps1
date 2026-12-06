# Builds shunti_emacs_helper.exe and stages it with the dictionary, the model and the licenses.
#
#   .\build.ps1 [-WorkDir <dir>] [-OutDir <dir>] [-Model S9|XS6|M5|PureXS2] [-Version <x.y.z>]
#
# - Upstream sources (desktop/core at the pinned commit) and the shuntelligence Open release assets are
#   downloaded into -WorkDir and checked against the SHA-256 in upstream.json. Files already there with
#   the right hash are not downloaded again.
# - Builds with MSVC (Visual Studio 2022 or its Build Tools, found by vswhere): the upstream Windows IME
#   is built with MSVC, and the engine's AVX2 path is compiled from engine_avx2.cpp alone with /arch:AVX2
#   and chosen at run time.
[CmdletBinding()]
param(
    [string]$WorkDir = (Join-Path $env:TEMP 'shunti-build'),
    [string]$OutDir = (Join-Path $PSScriptRoot 'dist'),
    [ValidateSet('S9', 'XS6', 'M5', 'PureXS2')][string]$Model = 'S9',
    # The greeting's version (CI passes the tag without the v; a local build says dev)
    [ValidatePattern('^[0-9A-Za-z.-]+$')][string]$Version = 'dev'
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$pins = Get-Content -Raw -Encoding utf8 (Join-Path $PSScriptRoot 'upstream.json') | ConvertFrom-Json
$modelFile = "shuntelligence-open-$Model.bin"
if (-not ($pins.assets.PSObject.Properties.Name -contains $modelFile)) {
    throw "upstream.json pins no $modelFile (add its sha256 and size to use -Model $Model)"
}

function Get-Sha256([string]$path) { (Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash.ToLowerInvariant() }

# Downloads $url to $dest unless $dest already has $sha256; fails on a hash mismatch.
function Get-Pinned([string]$url, [string]$dest, [string]$sha256) {
    if ((Test-Path -LiteralPath $dest) -and (Get-Sha256 $dest) -eq $sha256) { return }
    New-Item -ItemType Directory -Force (Split-Path $dest) | Out-Null
    $tmp = "$dest.part"
    Write-Host "download $url"
    Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $tmp
    $actual = Get-Sha256 $tmp
    if ($actual -ne $sha256) {
        Remove-Item -LiteralPath $tmp
        throw "SHA-256 mismatch for ${url}: expected $sha256, got $actual"
    }
    Move-Item -Force -LiteralPath $tmp -Destination $dest
}

# ---- upstream sources and release assets

$raw = "https://raw.githubusercontent.com/$($pins.upstream)/$($pins.commit)"
$up = Join-Path $WorkDir 'upstream'
foreach ($p in $pins.files.PSObject.Properties) {
    Get-Pinned "$raw/$($p.Name)" (Join-Path $up $p.Name) $p.Value
}
foreach ($p in $pins.core.PSObject.Properties) {
    Get-Pinned "$raw/desktop/core/$($p.Name)" (Join-Path $up "desktop/core/$($p.Name)") $p.Value
}
$rel = "https://github.com/$($pins.upstream)/releases/download/$($pins.release)"
# shuntelligence-open-v2 ships the engine as shuntelligence-open-engine-v2.zip
$engineZip = ($pins.release -replace '^shuntelligence-open-', 'shuntelligence-open-engine-') + '.zip'
$assets = Join-Path $WorkDir 'assets'
foreach ($name in @($engineZip, 'kkc_lex_clean.bin', 'kkc_variants_clean.tsv', 'LICENSE.txt', $modelFile)) {
    Get-Pinned "$rel/$name" (Join-Path $assets $name) $pins.assets.$name.sha256
}

# ---- sources to build: the engine from the release zip, desktop/core with our patches

$src = Join-Path $WorkDir 'src'
if (Test-Path $src) { Remove-Item -Recurse -Force $src }
New-Item -ItemType Directory -Force $src | Out-Null
Expand-Archive -Force (Join-Path $assets $engineZip) (Join-Path $src 'zip')
# the folder in the zip that holds engine.cpp
$engine = @(Get-ChildItem -Recurse -Filter engine.cpp (Join-Path $src 'zip') | ForEach-Object DirectoryName)
if ($engine.Count -ne 1) { throw "expected one engine.cpp in $engineZip, found $($engine.Count)" }
$engine = $engine[0]
New-Item -ItemType Directory -Force (Join-Path $src 'desktop') | Out-Null
Copy-Item -Recurse (Join-Path $up 'desktop/core') (Join-Path $src 'desktop/core')
Push-Location $src
try {
    foreach ($patch in Get-ChildItem (Join-Path $PSScriptRoot 'patches') -Filter *.patch | Sort-Object Name) {
        Write-Host "apply $($patch.Name)"
        & git apply --whitespace=nowarn $patch.FullName
        if ($LASTEXITCODE -ne 0) { throw "git apply failed: $($patch.Name)" }
    }
} finally { Pop-Location }

# ---- MSVC

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path $vswhere)) { throw 'vswhere.exe not found: install Visual Studio 2022 or its Build Tools (C++ workload)' }
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'No Visual Studio with the C++ x64 tools found' }
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'

$obj = Join-Path $WorkDir 'obj'
New-Item -ItemType Directory -Force $obj | Out-Null
$core = Join-Path $src 'desktop/core'
$sources = @(Get-ChildItem $core -Filter *.cpp | ForEach-Object FullName) +
    # engine.cpp and, from v2 on, the glide decoder (glide.cpp, glide_nn.cpp) it calls. Not example.cpp (it has a
    # main) nor engine_avx2.cpp (built apart above)
    @(Get-ChildItem $engine -Filter *.cpp | Where-Object { $_.Name -eq 'engine.cpp' -or $_.Name -like 'glide*.cpp' } | ForEach-Object FullName) +
    @(Get-ChildItem (Join-Path $PSScriptRoot 'src') -Filter *.cc | ForEach-Object FullName)
$common = '/nologo /O2 /MT /EHsc /std:c++17 /utf-8 /W3 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /DWIN32_LEAN_AND_MEAN'
$define = '/DSHUNTI_EMACS_VERSION=\"' + $Version + '\"'
$exe = Join-Path $obj 'shunti_emacs_helper.exe'
$bat = Join-Path $obj 'build.bat'
$lines = @(
    '@echo off',
    "set `"PATH=$(Split-Path $vswhere);%PATH%`"",
    "call `"$vcvars`" >nul || exit /b 1",
    "cd /d `"$obj`"",
    "cl $common /arch:AVX2 /c `"$(Join-Path $engine 'engine_avx2.cpp')`" /Foengine_avx2.obj || exit /b 1",
    ("cl $common $define /I`"$engine`" /I`"$core`" " + (($sources | ForEach-Object { "`"$_`"" }) -join ' ') +
        " engine_avx2.obj /Fe`"$exe`" /link shell32.lib advapi32.lib ole32.lib user32.lib || exit /b 1")
)
Set-Content -Encoding ascii -LiteralPath $bat -Value $lines
& cmd /c "`"$bat`""
if ($LASTEXITCODE -ne 0) { throw 'build failed' }

# ---- stage

New-Item -ItemType Directory -Force $OutDir | Out-Null
$exeOut = Join-Path $OutDir 'shunti_emacs_helper.exe'
if (Test-Path $exeOut) {
    # A running helper (Emacs, elecxzy) keeps the exe open: move it aside and put the new one in place.
    try { Remove-Item -Force $exeOut } catch { Move-Item -Force $exeOut "$exeOut.old" }
}
Copy-Item -Force $exe $exeOut
Copy-Item -Force (Join-Path $assets 'kkc_lex_clean.bin') $OutDir
Copy-Item -Force (Join-Path $assets 'kkc_variants_clean.tsv') $OutDir
Get-ChildItem $OutDir -Filter 'shuntelligence-open-*.bin' | Where-Object Name -ne $modelFile | Remove-Item -Force
Copy-Item -Force (Join-Path $assets $modelFile) $OutDir
$lic = Join-Path $OutDir 'LICENSES'
New-Item -ItemType Directory -Force $lic | Out-Null
Copy-Item -Force (Join-Path $PSScriptRoot 'LICENSE') (Join-Path $lic 'shunti-emacs-standalone.txt')
Copy-Item -Force (Join-Path $PSScriptRoot 'LICENSE.mozc') (Join-Path $lic 'mozc.txt')
Copy-Item -Force (Join-Path $assets 'LICENSE.txt') (Join-Path $lic "$($pins.release).txt")
Copy-Item -Force (Join-Path $engine 'LICENSE') (Join-Path $lic 'shuntelligence-engine.txt')
Copy-Item -Force (Join-Path $up 'desktop/windows/LICENSE.txt') (Join-Path $lic 'shunti-ime-windows.txt')
Copy-Item -Force (Join-Path $up 'LICENSE') (Join-Path $lic 'shunti-ime-repository.txt')
foreach ($doc in 'README.md', 'README.en.md') {
    $p = Join-Path $PSScriptRoot $doc
    if (Test-Path $p) { Copy-Item -Force $p $OutDir }
}
Write-Host "built $exeOut (model $Model, version $Version)"
