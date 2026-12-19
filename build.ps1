# build.ps1 - build hxci and its self-tests on Windows, and run them.
#
#   .\build.ps1            gcc (MSYS2 MinGW) and MSVC, whichever are found
#   .\build.ps1 -NoMsvc    gcc only
#   .\build.ps1 -NoGcc     MSVC only
#   .\build.ps1 -NoTest    build only
#
# Output goes to build\gcc and build\msvc: hxci.exe, the harness fixtures
# and check.exe, and runner\ with the runner fixtures and check_runner.exe.
# When cargo is found (on PATH or in MSYS2 MinGW), the Rust harness and its
# fixtures are built once into build\cargo and copied into each runner\rust.
# Exit code 0 when everything built and every self-test passed.
# build.sh is the POSIX counterpart.
param(
    [switch]$NoGcc,
    [switch]$NoMsvc,
    [switch]$NoTest
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$failed = $false
$built = 0

$hxci = @('src/main.c', 'src/config.c', 'src/glob.c', 'src/graph.c',
          'src/json.c', 'src/runs.c', 'src/sched.c', 'src/util.c',
          'src/cache.c', 'src/impact.c', 'src/sha256.c', 'src/manage.c',
          'src/plat_win32.c')

# Output name (relative to build\<compiler>) -> sources.
$targets = [ordered]@{
    'hxci'                           = $hxci
    'fixture'                        = @('tests/harness/fixture_a.c', 'tests/harness/fixture_b.c')
    'fixture_crash'                  = @('tests/harness/fixture_crash.c')
    'fixture_cycle'                  = @('tests/harness/fixture_cycle.c')
    'fixture_unknown'                = @('tests/harness/fixture_unknown.c')
    'fixture_retries'                = @('tests/harness/fixture_retries.c')
    'fixture_dup'                    = @('tests/harness/dup_a.c', 'tests/harness/dup_b.c')
    'check'                          = @('tests/harness/check.c')
    'runner/run_tests_alpha'         = @('tests/runner/r_alpha.c')
    'runner/run_tests_beta'          = @('tests/runner/r_beta.c')
    'runner/bad/run_tests_bad'       = @('tests/runner/r_bad.c')
    'runner/sched/run_tests_sched'   = @('tests/runner/r_sched.c')
    'runner/check_runner'            = @('tests/runner/check_runner.c')
}

# Run a native program, echo its output, return its exit code. PowerShell
# 5.1 turns native stderr into errors, so relax the preference meanwhile.
function Invoke-Native([string]$exe, [string[]]$arguments)
{
    $saved = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    & $exe @arguments 2>&1 | ForEach-Object { Write-Host "$_" }
    $code = $LASTEXITCODE
    $ErrorActionPreference = $saved
    return $code
}

# The Rust fixtures go next to the C ones; check_runner skips its Rust
# checks when they are missing.
function Copy-Rust([string]$out)
{
    if (-not $script:rustBuilt) { return }
    $dest = Join-Path $out 'runner\rust'
    New-Item -ItemType Directory -Force "$dest\bad" | Out-Null
    foreach ($name in @('run_tests_rs', 'run_tests_rscrash'))
    {
        Copy-Item "build\cargo\release\$name.exe" $dest -Force
    }
    Copy-Item 'build\cargo\release\run_tests_rscycle.exe' "$dest\bad" -Force

    # A plain cargo test binary keeps cargo's "-<hash>" name: hxci strips it.
    $libtest = Join-Path $out 'runner\libtest'
    if (Test-Path $libtest) { Remove-Item $libtest -Recurse -Force }
    New-Item -ItemType Directory -Force $libtest | Out-Null
    Copy-Item $script:libtestExe -Destination $libtest
}

function Invoke-Checks([string]$out, [string]$label)
{
    $ok = $true
    Write-Host "== $label harness self-test"
    Push-Location $out
    try
    {
        if ((Invoke-Native '.\check.exe' @()) -ne 0) { $ok = $false }
    }
    finally
    {
        Pop-Location
    }
    Write-Host "== $label runner self-test"
    Push-Location (Join-Path $out 'runner')
    try
    {
        foreach ($stale in @('hxci_temp', 'cr_tmp', 'cr_tmp_ff', 'cr_cache', 'cr_trim', 'cr_rcache', 'cr_m6', 'cr_m7', '.git', 'src', 'deps', 'deps3', 'deps4'))
        {
            if (Test-Path $stale) { Remove-Item $stale -Recurse -Force }
        }
        Get-ChildItem 'rendezvous_*.txt' -ErrorAction SilentlyContinue | Remove-Item -Force
        if ((Invoke-Native '.\check_runner.exe' @()) -ne 0) { $ok = $false }
    }
    finally
    {
        Pop-Location
    }
    return $ok
}

Push-Location $root
try
{
    # cargo on PATH, else MSYS2's (UCRT64 or MinGW64). An MSYS2 cargo links
    # with the gcc of its own environment, so that bin directory goes first
    # on PATH for the build only, and the C builds below keep their gcc.
    $script:rustBuilt = $false
    $cargo = (Get-Command cargo -ErrorAction SilentlyContinue).Source
    $cargoBin = $null
    foreach ($msys in @('C:\msys64\ucrt64\bin', 'C:\msys64\mingw64\bin'))
    {
        if (-not $cargo -and (Test-Path "$msys\cargo.exe"))
        {
            $cargo = "$msys\cargo.exe"
            $cargoBin = $msys
        }
    }
    if ($cargo)
    {
        $savedPath = $env:PATH
        if ($cargoBin) { $env:PATH = "$cargoBin;" + $env:PATH }
        try
        {
            Write-Host "== $(& $cargo --version)"
            $code = Invoke-Native $cargo @('build', '--release', '--offline',
                                            '--manifest-path', 'rust\Cargo.toml',
                                            '--target-dir', 'build\cargo')
            if ($code -eq 0)
            {
                # The test binary's path comes from cargo itself: where it
                # keeps test executables differs between versions.
                $saved = $ErrorActionPreference
                $ErrorActionPreference = 'Continue'
                $messages = & $cargo build --release --offline `
                    --manifest-path rust\Cargo.toml --target-dir build\cargo `
                    -p hxtests-fixtures --test libtest_demo `
                    --message-format=json 2>$null
                $code = $LASTEXITCODE
                $ErrorActionPreference = $saved
                $script:libtestExe = $messages |
                    Where-Object { $_ -like '{*' } |
                    ForEach-Object { $_ | ConvertFrom-Json } |
                    Where-Object { $_.reason -eq 'compiler-artifact' -and
                                   $_.target.name -eq 'libtest_demo' -and
                                   $_.executable } |
                    Select-Object -Last 1 -ExpandProperty executable
                if ($code -eq 0 -and -not $script:libtestExe)
                {
                    throw 'cargo did not report the libtest_demo executable'
                }
            }
        }
        finally
        {
            $env:PATH = $savedPath
        }
        if ($code -ne 0) { throw 'cargo build failed' }
        $script:rustBuilt = $true
    }
    else
    {
        Write-Host '== cargo: not found, Rust skipped'
    }

    if (-not $NoGcc)
    {
        $gcc = (Get-Command gcc -ErrorAction SilentlyContinue).Source
        if (-not $gcc -and (Test-Path 'C:\msys64\mingw64\bin\gcc.exe'))
        {
            $gcc = 'C:\msys64\mingw64\bin\gcc.exe'
        }
        if ($gcc)
        {
            $env:PATH = (Split-Path $gcc) + ';' + $env:PATH
            $out = 'build\gcc'
            New-Item -ItemType Directory -Force "$out\runner\bad", "$out\runner\sched" | Out-Null
            Write-Host "== gcc: $gcc"
            foreach ($name in $targets.Keys)
            {
                $flags = @('-std=c99', '-Wall', '-Wextra', '-Wpedantic',
                           '-Werror', '-g', '-Iinclude', '-o', "$out/$name.exe")
                $code = Invoke-Native $gcc ($flags + $targets[$name])
                if ($code -ne 0) { throw "gcc failed on $name" }
            }
            Copy-Rust $out
            if (-not $NoTest -and -not (Invoke-Checks $out 'gcc')) { $failed = $true }
            $built++
        }
        else
        {
            Write-Host '== gcc: not found, skipped'
        }
    }

    if (-not $NoMsvc)
    {
        $installer = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer"
        $vswhere = Join-Path $installer 'vswhere.exe'
        $vs = $null
        if (Test-Path $vswhere)
        {
            $vs = & $vswhere -latest -products * -property installationPath
        }
        $vcvars = if ($vs) { Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat' }
        if ($vcvars -and (Test-Path $vcvars))
        {
            $out = 'build\msvc'
            New-Item -ItemType Directory -Force "$out\runner\bad", "$out\runner\sched" | Out-Null
            Write-Host "== msvc: $vs"

            # Optimized with /Gw + /OPT:REF on purpose: that is where unused
            # registration data could be dropped. MSVC refuses the
            # duplicate-name fixture at link time, so it is not built.
            $lines = @('@echo off', "set `"PATH=%PATH%;$installer`"",
                       "call `"$vcvars`" >nul || exit /b 1",
                       "cd /d `"$root`"")
            foreach ($name in $targets.Keys)
            {
                if ($name -eq 'fixture_dup') { continue }
                $obj = "$out\obj\" + ($name -replace '/', '_')
                New-Item -ItemType Directory -Force $obj | Out-Null
                $sources = ($targets[$name] | ForEach-Object { $_ -replace '/', '\' }) -join ' '
                $exe = "$out\" + ($name -replace '/', '\') + '.exe'
                $lines += "cl /nologo /O2 /Gw /W4 /WX /D_CRT_SECURE_NO_WARNINGS " +
                          "/D_CRT_NONSTDC_NO_WARNINGS /Iinclude /Fo$obj\ " +
                          "/Fe$exe $sources /link /OPT:REF /OPT:ICF || exit /b 1"
            }
            $bat = Join-Path $out 'build.bat'
            Set-Content -Path $bat -Value $lines -Encoding ascii
            $code = Invoke-Native 'cmd.exe' @('/c', $bat)
            if ($code -ne 0) { throw 'msvc build failed' }
            Copy-Rust $out
            if (-not $NoTest -and -not (Invoke-Checks $out 'msvc')) { $failed = $true }
            $built++
        }
        else
        {
            Write-Host '== msvc: not found, skipped'
        }
    }
}
finally
{
    Pop-Location
}

if ($built -eq 0) { throw 'no compiler found' }
if ($failed) { exit 1 }
exit 0
