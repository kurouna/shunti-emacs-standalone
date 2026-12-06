# mozc.el compatibility test: runs Emacs' stock mozc.el against a helper in batch mode
# (tests\mozc-el-compat.el).  A release must pass it: the helper has to stay usable from mozc.el.
#
#   .\tests\run-mozc-el-compat.ps1 -Helper dist\shunti_emacs_helper.exe
#
# - mozc.el: Mozc's own src/unix/emacs/mozc.el at the commit kurouna/mozc-emacs-standalone builds (the
#   mozc.el its release zip ships; keep the two in step).  Without -MozcEl it is downloaded once into
#   -WorkDir and checked against its SHA-256.  -MozcEl takes another copy (the one in a
#   mozc-emacs-standalone zip, which only adds a lexical-binding cookie) and skips the check.
# - The helper runs on a fresh temporary --profile_dir; the test checks that the default profile
#   (%APPDATA%\shunti-emacs-standalone, which holds the learning of the user's own Emacs) is untouched.

param(
  [Parameter(Mandatory)][string]$Helper,
  [string]$MozcEl,
  [string]$Emacs = 'emacs',
  [string]$WorkDir = (Join-Path $env:TEMP 'mozc-el-compat')
)

$ErrorActionPreference = 'Stop'

$mozcCommit = 'add20269d1d3ad433139364dd6f5444c0f3a6c92'
$mozcElSha256 = '437568e7d6926102478bdf5f5b7f6044af47fed98dafc7f3fbec96aa9d4ad727'

if (-not $MozcEl) {
  $MozcEl = Join-Path $WorkDir "$mozcCommit\mozc.el"
  if (-not (Test-Path $MozcEl)) {
    New-Item -ItemType Directory -Force (Split-Path $MozcEl) | Out-Null
    $tmp = "$MozcEl.part"
    Invoke-WebRequest -UseBasicParsing -Uri "https://raw.githubusercontent.com/google/mozc/$mozcCommit/src/unix/emacs/mozc.el" -OutFile $tmp
    Move-Item -Force $tmp $MozcEl
  }
  $sha = (Get-FileHash -Algorithm SHA256 $MozcEl).Hash.ToLower()
  if ($sha -ne $mozcElSha256) {
    Remove-Item -Force $MozcEl
    throw "mozc.el does not match its pinned SHA-256 ($sha)"
  }
}

$env:MOZC_EL_COMPAT_HELPER = (Resolve-Path $Helper).Path
$env:MOZC_EL_COMPAT_DEFAULT_PROFILE = Join-Path $env:APPDATA 'shunti-emacs-standalone'

& $Emacs --batch -Q -l (Resolve-Path $MozcEl).Path -l (Join-Path $PSScriptRoot 'mozc-el-compat.el') -f ert-run-tests-batch-and-exit
exit $LASTEXITCODE
