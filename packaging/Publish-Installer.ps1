[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $Installer,
    [string] $NotesFile
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$installerName = 'ZL-World-Editor-Setup-win-x64.exe'
$file = Get-Item -LiteralPath $Installer
if ($file.Name -cne $installerName -or $file.Length -le 0 -or $file.Length -gt 256MB) {
    throw 'アップデート用インストーラーは指定のファイル名で、256 MiB 以下である必要があります。'
}
$version = ([string]$file.VersionInfo.ProductVersion).Trim()
if ($version -notmatch '^\d+\.\d+\.\d+(?:-[0-9A-Za-z]+(?:[.-][0-9A-Za-z]+)*)?$') {
    throw 'インストーラーの製品バージョンを読み取れませんでした。'
}
$tag = 'v' + $version
$prerelease = $version.Contains('-')
$links = Get-Content -LiteralPath (Join-Path $PSScriptRoot '../app/release-links.json') -Raw | ConvertFrom-Json
$repository = $links.GitHubRepository
$installerHash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
$sidecar = Get-Item -LiteralPath ($file.FullName + '.sha256')
$line = Get-Content -LiteralPath $sidecar.FullName -Raw
if ($line.Trim() -cne "$installerHash  $installerName") {
    throw 'インストーラーと SHA-256 ファイルが一致しません。'
}

function Invoke-Gh([string[]] $Arguments) {
    $result = & gh @Arguments
    if ($LASTEXITCODE -ne 0) { throw "GitHub CLI が失敗しました。 終了コード $LASTEXITCODE" }
    $result
}

function Read-Release {
    Invoke-Gh @('release','view',$tag,'--repo',$repository,'--json','tagName,isDraft,isPrerelease,url,assets') | ConvertFrom-Json
}

function Assert-ReleaseAssets($Release) {
    if ($Release.tagName -ne $tag -or $Release.isPrerelease -ne $prerelease) {
        throw 'リリースのバージョンまたは公開区分がインストーラーと一致しません。'
    }
    foreach ($local in @($file,$sidecar)) {
        $asset = @($Release.assets | Where-Object { $_.name -ceq $local.Name })
        $digest = 'sha256:' + (Get-FileHash -LiteralPath $local.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($asset.Count -ne 1 -or $asset[0].state -ne 'uploaded' -or
            $asset[0].size -ne $local.Length -or $asset[0].digest -ne $digest) {
            throw "GitHub 上のファイルがローカルの成果物と一致しません。 $($local.Name)"
        }
    }
}

$releases = @(Invoke-Gh @('release','list','--repo',$repository,'--limit','100','--json','tagName') | ConvertFrom-Json)
if ($tag -notin ($releases | ForEach-Object { $_.tagName })) {
    if (!$NotesFile) { throw '新規リリースには NotesFile を指定してください。' }
    $notes = (Resolve-Path -LiteralPath $NotesFile).Path
    $command = @('release','create',$tag,$file.FullName,$sidecar.FullName,'--repo',$repository,
        '--title',"ZL World Editor $version",'--notes-file',$notes,'--draft')
    if ($prerelease) { $command += '--prerelease' }
    Invoke-Gh $command | Out-Null
}

$release = Read-Release
Assert-ReleaseAssets $release
if ($release.isDraft) {
    Invoke-Gh @('release','edit',$tag,'--repo',$repository,'--draft=false') | Out-Null
    $release = Read-Release
    Assert-ReleaseAssets $release
    if ($release.isDraft) { throw 'リリースの公開を確認できませんでした。' }
}
$release
