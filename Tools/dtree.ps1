# Copyright DreamMoon. All Rights Reserved.
# Keep existing scripts, module names and the automation namespace compatible.
$ErrorActionPreference = 'Stop'
& (Join-Path $PSScriptRoot 'dst.ps1') @args
$code = $LASTEXITCODE
exit $code
