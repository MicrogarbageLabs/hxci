# check_break.ps1 - break mode under cdb, the Windows debugger; the
# counterpart of check_break.sh.
#
#   .\tests\debugger\check_break.ps1
#
# Builds tests\debugger\dbg_break.c with MSVC (/Zi /Od) and, when cargo is
# found, the run_tests_dbg Rust fixture (dev profile), runs each under cdb
# with no --assert flag (break is the default with a debugger attached),
# and checks that cdb stopped with the failing assert's own line on the
# stack. Needs cdb from the Windows SDK's Debugging Tools.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$out = Join-Path $root 'build\debugger'
New-Item -ItemType Directory -Force $out | Out-Null

$cdb = Get-Command cdb.exe -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source
if (-not $cdb)
{
    $cdb = "${env:ProgramFiles(x86)}\Windows Kits\10\Debuggers\x64\cdb.exe"
}
if (-not (Test-Path $cdb))
{
    throw "cdb.exe not found (install the Windows SDK's Debugging Tools)"
}

function Test-Break([string]$binary, [string]$source)
{
    $line = (Select-String -Path $source -Pattern '(/\*|//) BREAK_LINE' |
             Select-Object -First 1).LineNumber
    $file = Split-Path $source -Leaf
    # -g skips the loader's breakpoint, so the commands run at the trap.
    $text = & $cdb -g -c '.lines -e; kn 8; q' $binary 2>&1 | Out-String
    if ($text -match ([regex]::Escape("$file @ $line") + '\]'))
    {
        Write-Host "break: $(Split-Path $binary -Leaf) stopped at ${file}:$line under cdb"
        return $true
    }
    Write-Host $text
    Write-Host "break: $(Split-Path $binary -Leaf) did not stop at ${file}:$line under cdb"
    return $false
}

$installer = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer"
$vs = & (Join-Path $installer 'vswhere.exe') -latest -products * -property installationPath
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
$bat = Join-Path $out 'build.bat'
$cl = "cl /nologo /Zi /Od /W4 /WX /D_CRT_SECURE_NO_WARNINGS /Iinclude " +
      "/Fo$out\ /Fd$out\dbg_break.pdb /Fe$out\dbg_break.exe " +
      "tests\debugger\dbg_break.c || exit /b 1"
Set-Content -Path $bat -Encoding ascii -Value @(
    '@echo off',
    "call `"$vcvars`" >nul || exit /b 1",
    "cd /d `"$root`"",
    $cl)
& cmd.exe /c $bat
if ($LASTEXITCODE -ne 0 -or -not (Test-Path (Join-Path $out 'dbg_break.exe')))
{
    throw 'msvc build of dbg_break failed'
}

$ok = Test-Break (Join-Path $out 'dbg_break.exe') (Join-Path $root 'tests\debugger\dbg_break.c')

if (Get-Command cargo -ErrorAction SilentlyContinue)
{
    & cargo build --offline --manifest-path (Join-Path $root 'rust\Cargo.toml') `
        -p hxtests-fixtures --bin run_tests_dbg --target-dir (Join-Path $out 'cargo')
    if ($LASTEXITCODE -ne 0) { throw 'cargo build of run_tests_dbg failed' }
    $rust = Test-Break (Join-Path $out 'cargo\debug\run_tests_dbg.exe') `
                       (Join-Path $root 'rust\fixtures\src\dbg.rs')
    $ok = $ok -and $rust
}
else
{
    Write-Host 'break: cargo not found, Rust skipped'
}

if (-not $ok) { exit 1 }
