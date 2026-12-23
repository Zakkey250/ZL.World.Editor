[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $Destination,
    [string] $ExportTools,
    [string] $GitHubRepository,
    [string] $ExportPython,
    [switch] $NoZip
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$destinationPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Destination)
if (Test-Path -LiteralPath $destinationPath) {
    throw "出力先には新しいフォルダーを指定してください。 $destinationPath"
}
if ($GitHubRepository -and $GitHubRepository -notmatch '\A[A-Za-z0-9][A-Za-z0-9-]{0,38}/[A-Za-z0-9_][A-Za-z0-9_.-]{0,99}\z') {
    throw 'GitHubRepository は owner/repository の形式で指定してください。'
}
$extra = @('ZL.World.Loader.asi','W2CMWv2Repack.exe','bundle.py','FRSWorldLoader.asi','FRS-LICENSE.txt','ZlUg2Export.exe')
if ($ExportTools) {
    $ExportTools = (Resolve-Path -LiteralPath $ExportTools).Path
    foreach ($name in $extra) {
        if (!(Test-Path -LiteralPath (Join-Path $ExportTools $name) -PathType Leaf)) {
            throw "書き出し用ツールが不足しています。 $name"
        }
    }
}
if ($ExportPython) {
    $ExportPython = (Resolve-Path -LiteralPath $ExportPython).Path
    if (!(Test-Path -LiteralPath (Join-Path $ExportPython 'python.exe') -PathType Leaf)) {
        throw 'ExportPython には、NumPy と Pillow を含む組み込み版 Python のフォルダーを指定してください。'
    }
    & (Join-Path $ExportPython 'python.exe') -B -c 'import numpy; from PIL import Image'
    if ($LASTEXITCODE -ne 0) { throw '組み込み版 Python で NumPy と Pillow を読み込めません。' }
}

$appDir = Join-Path $destinationPath 'ZL World Editor'
$project = Join-Path $repo 'app/ZLWorldEditor.csproj'
dotnet publish $project -c Release -r win-x64 --self-contained true -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=true -p:DebugType=None -o $appDir
if ($LASTEXITCODE -ne 0) { throw 'Windows x64 ビルドが失敗しました。' }

if ($ExportTools) {
    foreach ($name in $extra) {
        Copy-Item -LiteralPath (Join-Path $ExportTools $name) -Destination (Join-Path $appDir 'loader')
    }
}
if ($ExportPython) {
    Copy-Item -LiteralPath $ExportPython -Destination (Join-Path $appDir 'loader/python') -Recurse
}
if ($GitHubRepository) {
    $linksPath = Join-Path $appDir 'release-links.json'
    $links = Get-Content -LiteralPath $linksPath -Raw | ConvertFrom-Json
    $links.GitHubRepository = $GitHubRepository
    $links | ConvertTo-Json -Compress | Set-Content -LiteralPath $linksPath -Encoding utf8
}

$assets = Get-Content -LiteralPath (Join-Path $repo 'app/obj/project.assets.json') -Raw | ConvertFrom-Json
$packages = $assets.packageFolders.PSObject.Properties.Name
$notices = New-Item -ItemType Directory -Path (Join-Path $appDir 'licenses')
$frs = Join-Path $repo 'road-builder/vendor/FRSWorldEditor-MW'
Copy-Item -LiteralPath (Join-Path $frs 'LICENSE') -Destination (Join-Path $notices.FullName 'FRS-ROAD-BUILDER-LICENSE.txt')
Copy-Item -LiteralPath (Join-Path $repo 'road-builder/NOTICE.txt') -Destination (Join-Path $notices.FullName 'FRS-ROAD-BUILDER-NOTICE.txt')
Copy-Item -LiteralPath (Join-Path $frs 'third_party/json/LICENSE') -Destination (Join-Path $notices.FullName 'FRS-ROAD-BUILDER-JSON-LICENSE.txt')
$libraries = @($assets.libraries.PSObject.Properties.Name)
foreach ($framework in $assets.project.frameworks.PSObject.Properties.Value) {
    if ($framework.PSObject.Properties['downloadDependencies']) {
        foreach ($runtime in $framework.downloadDependencies) {
            $version = ($runtime.version.Trim('[',']').Split(',')[0]).Trim()
            $libraries += "$($runtime.name)/$version"
        }
    }
}
foreach ($entry in $libraries | Select-Object -Unique) {
    $library = $entry.Split('/')[0]
    if ($library -notin @('Microsoft.Web.WebView2','Microsoft.NETCore.App.Runtime.win-x64','Microsoft.WindowsDesktop.App.Runtime.win-x64')) { continue }
    foreach ($basePath in $packages) {
        $sourceDir = Join-Path $basePath $entry.ToLowerInvariant()
        if (!(Test-Path -LiteralPath $sourceDir -PathType Container)) { continue }
        foreach ($item in Get-ChildItem -LiteralPath $sourceDir -File) {
            if ($item.Name -match '^(LICENSE(\.TXT)?|NOTICE\.TXT|THIRD-PARTY-NOTICES\.TXT)$') {
                $name = [System.IO.Path]::GetFileNameWithoutExtension($item.Name)
                Copy-Item -LiteralPath $item.FullName -Destination (Join-Path $notices.FullName "$library-$name.txt")
            }
        }
        break
    }
}
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'START-HERE.md') -Destination $appDir
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'EXPORT-AUTOMATION.md') -Destination $appDir
$exportHelpers = New-Item -ItemType Directory -Path (Join-Path $appDir 'tools') -Force
Copy-Item -LiteralPath (Join-Path $repo 'tools/kanto_source.py') -Destination $exportHelpers.FullName
Copy-Item -LiteralPath (Join-Path $repo 'MODULES.md') -Destination $appDir
Copy-Item -LiteralPath (Join-Path $repo 'PLUGINS.md') -Destination $appDir
Copy-Item -LiteralPath (Join-Path $repo 'TOKEN-SETUP.md') -Destination $appDir
Copy-Item -LiteralPath (Join-Path $repo 'PERSONAL-SETTINGS.md') -Destination $appDir
Copy-Item -LiteralPath (Join-Path $repo 'LICENSE.txt') -Destination $appDir
foreach ($path in @('module/unpacker','module/converter','plugins')) {
    [System.IO.Directory]::CreateDirectory((Join-Path $appDir $path)) | Out-Null
}
if ($NoZip) { return }
$zip = Join-Path $destinationPath 'ZL-World-Editor-Windows-x64.zip'
Add-Type -AssemblyName System.IO.Compression.FileSystem
[System.IO.Compression.ZipFile]::CreateFromDirectory($appDir,$zip,[System.IO.Compression.CompressionLevel]::Optimal,$true)
Get-FileHash -LiteralPath $zip -Algorithm SHA256
