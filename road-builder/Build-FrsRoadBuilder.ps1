[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $Destination
)

$ErrorActionPreference = 'Stop'
$frsRoot = Join-Path $PSScriptRoot 'vendor/FRSWorldEditor-MW'
$output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Destination)
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'Visual Studio with the x64 C++ build tools is required.' }
$vcvars = Join-Path $vs 'VC/Auxiliary/Build/vcvars64.bat'
$compilerEnvironment = & cmd.exe /d /c "`"$vcvars`" >nul && set"
if ($LASTEXITCODE -ne 0) { throw 'The Visual Studio x64 environment could not be loaded.' }

$obj = Join-Path (Split-Path -Parent $output) 'frs-road-builder-obj'
[void][IO.Directory]::CreateDirectory($obj)
$savedEnvironment = @{}
Push-Location -LiteralPath $obj
try {
    foreach ($key in 'PATH','INCLUDE','LIB','LIBPATH') {
        $value = $compilerEnvironment | Where-Object { $_ -match "^$key=" } | Select-Object -First 1
        if (!$value) { throw "Visual Studio did not define $key." }
        $savedEnvironment[$key] = [Environment]::GetEnvironmentVariable($key, 'Process')
        [Environment]::SetEnvironmentVariable($key, $value.Substring($key.Length+1), 'Process')
    }
    $sources = @(
        'src/roads/RoadNetwork.cpp', 'src/roads/MwCarpSpline.cpp',
        'src/nfs/MwCarpEdits.cpp', 'src/nfs/MwRoadGraph.cpp', 'src/nfs/ChunkReader.cpp'
    ) | ForEach-Object { Join-Path $frsRoot $_ }
    & cl.exe /nologo /utf-8 /std:c++20 /EHsc /O2 /MT /LD /DNOMINMAX /DWIN32_LEAN_AND_MEAN /DUNICODE /D_UNICODE `
        "/I$frsRoot/src" "/I$frsRoot/third_party" "/I$frsRoot/third_party/json" (Join-Path $PSScriptRoot 'FrsRoadBuilder.cpp') `
        @sources /link gdi32.lib user32.lib "/OUT:$output"
    if ($LASTEXITCODE -ne 0) { throw 'FRS road builder compilation failed.' }
} finally {
    Pop-Location
    foreach ($key in $savedEnvironment.Keys) {
        [Environment]::SetEnvironmentVariable($key, $savedEnvironment[$key], 'Process')
    }
}
