param(
    [ValidateSet('Release','Debug')][string]$Configuration = 'Release',
    [ValidateSet('All','x86','x64')][string]$Platform = 'All',
    [switch]$BatteryTests
)
$ErrorActionPreference = 'Stop'
$projectRoot = $PSScriptRoot
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vsPath = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vsPath) { throw 'Visual Studio C++ build tools were not found.' }
$devcmd = Join-Path $vsPath 'Common7\Tools\VsDevCmd.bat'
$architectures = if ($Platform -eq 'All') { @('x86','x64') } else { @($Platform) }
$originalEnvironment = @{}
Get-ChildItem Env: | ForEach-Object { $originalEnvironment[$_.Name] = $_.Value }
$sources = @('main','config','audio','tones','battery_devices','battery_policy','battery_icons','battery_history','battery_hid','battery_mobile','advanced_ui','overlay','privacy','fn_keys','ime_indicator')

function Verify-PeBinary([string]$Path, [string]$ExpectedArch) {
    $bytes = [System.IO.File]::ReadAllBytes($Path)
    if ($bytes.Length -lt 128 -or $bytes[0] -ne 0x4D -or $bytes[1] -ne 0x5A) { throw 'Invalid MZ header.' }
    $pe = [BitConverter]::ToInt32($bytes, 0x3C)
    if ($bytes[$pe] -ne 0x50 -or $bytes[$pe+1] -ne 0x45 -or $bytes[$pe+2] -ne 0 -or $bytes[$pe+3] -ne 0) { throw 'Invalid PE signature.' }
    $opt = $pe + 24
    $magic = [BitConverter]::ToUInt16($bytes, $opt)
    $expectedMagic = if ($ExpectedArch -eq 'x64') { 0x20B } else { 0x10B }
    if ($magic -ne $expectedMagic) { throw "PE architecture mismatch: expected $ExpectedArch." }
    $subsysMajor = [BitConverter]::ToUInt16($bytes, $opt + 48)
    $subsysMinor = [BitConverter]::ToUInt16($bytes, $opt + 50)
    if ($subsysMajor -lt 6) { throw "Unexpected subsystem version $subsysMajor.$subsysMinor." }
    $ascii = [System.Text.Encoding]::ASCII.GetString($bytes)
    if (!$ascii.Contains('Microsoft.Windows.Common-Controls') -or !$ascii.Contains('PerMonitorV2')) {
        throw 'Missing embedded ComCtl32 v6 / PerMonitorV2 RT_MANIFEST.'
    }
    Write-Output "PE verified: $ExpectedArch; subsystem $subsysMajor.$subsysMinor; ComCtl32 v6 + PerMonitorV2 manifest embedded."
}

Push-Location $projectRoot
try {
    foreach ($architecture in $architectures) {
        Get-ChildItem Env: | Where-Object { !$originalEnvironment.ContainsKey($_.Name) } | ForEach-Object { [Environment]::SetEnvironmentVariable($_.Name,$null,'Process') }
        foreach ($entry in $originalEnvironment.GetEnumerator()) { [Environment]::SetEnvironmentVariable($entry.Key,$entry.Value,'Process') }
        $environmentCommand = 'call "{0}" -no_logo -arch={1} -host_arch=x64 >nul && set' -f $devcmd,$architecture
        $buildEnvironment = & $env:ComSpec /d /c $environmentCommand
        if ($LASTEXITCODE -ne 0) { throw "VsDevCmd failed for $architecture." }
        foreach ($line in $buildEnvironment) {
            if ($line -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($matches[1],$matches[2],'Process') }
        }
        $output = Join-Path $projectRoot "bin\$architecture"
        $intermediate = Join-Path $projectRoot "obj\$Configuration\$architecture"
        New-Item -ItemType Directory -Force -Path $output,$intermediate | Out-Null
        $res = Join-Path $intermediate 'TrayIndicator.res'
        & rc.exe /nologo /fo $res resources.rc
        if ($LASTEXITCODE -ne 0) { throw "Resource compilation failed for $architecture." }
        $flags = @('/nologo','/MP4','/std:c++20','/utf-8','/EHsc','/W4','/DUNICODE','/D_UNICODE','/DWINVER=0x0A00','/D_WIN32_WINNT=0x0A00')
        $linkFlags = @('/SUBSYSTEM:WINDOWS,6.0',"/MACHINE:$architecture",'/MANIFEST:NO','/INCREMENTAL:NO','/DYNAMICBASE','/NXCOMPAT')
        if ($Configuration -eq 'Release') {
            $flags += @('/O1','/Os','/GL','/Gw','/Gy','/GF','/MT','/DNDEBUG')
            $linkFlags += @('/LTCG','/OPT:REF','/OPT:ICF')
        } else {
            $flags += @('/Od','/Zi','/MTd')
        }
        $objPrefix = $intermediate + '\'
        $executable = Join-Path $output 'TrayIndicator.exe'
        $sourceFiles = $sources | ForEach-Object { "src\$_.cpp" }
        & cl.exe @flags ('/Fo'+$objPrefix) ('/Fe'+$executable) @sourceFiles $res /link @linkFlags
        if ($LASTEXITCODE -ne 0) { throw "Compilation or linking failed for $architecture." }
        Verify-PeBinary -Path $executable -ExpectedArch $architecture
        if ($BatteryTests) {
            if (!(Test-Path 'tests\battery_tests.cpp')) { throw 'tests\battery_tests.cpp not found.' }
            $testBinary = Join-Path $intermediate 'battery_tests.exe'
            $testFlags = $flags | Where-Object { $_ -ne '/DNDEBUG' }
            $testObjects = @('battery_devices','battery_policy','battery_icons','battery_history','battery_hid','battery_mobile','tones','config','overlay','advanced_ui','privacy','audio','ime_indicator') | ForEach-Object { Join-Path $intermediate "${_}.obj" }
            $testLinkFlags = @('/SUBSYSTEM:CONSOLE',"/MACHINE:$architecture",'/INCREMENTAL:NO')
            if ($Configuration -eq 'Release') { $testLinkFlags += @('/LTCG','/OPT:REF','/OPT:ICF') }
            & cl.exe @testFlags ('/Fo'+$objPrefix) ('/Fe'+$testBinary) tests\battery_tests.cpp @testObjects $res /link @testLinkFlags user32.lib gdi32.lib ole32.lib oleaut32.lib advapi32.lib shell32.lib comctl32.lib comdlg32.lib dwmapi.lib uxtheme.lib shcore.lib winmm.lib version.lib imm32.lib gdiplus.lib
            if ($LASTEXITCODE -ne 0) { throw "Native test build failed for $architecture." }
            & $testBinary --probe
            if ($LASTEXITCODE -ne 0) { throw "Native tests failed for $architecture." }
        }
        Get-Item -LiteralPath $executable | Select-Object FullName,Length
    }
} finally {
    Pop-Location
    Get-ChildItem Env: | Where-Object { !$originalEnvironment.ContainsKey($_.Name) } | ForEach-Object { [Environment]::SetEnvironmentVariable($_.Name,$null,'Process') }
    foreach ($entry in $originalEnvironment.GetEnumerator()) { [Environment]::SetEnvironmentVariable($entry.Key,$entry.Value,'Process') }
}
