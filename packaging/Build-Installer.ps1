[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $Destination,
    [Parameter(Mandatory)][string] $ExportTools,
    [Parameter(Mandatory)][string] $ExportPython,
    [Parameter(Mandatory)][string] $Iscc,
    [Parameter(Mandatory)][string] $WebViewBootstrapper,
    [string[]] $DeltaBaseline,
    [switch] $Integrated,
    [switch] $P52Bridge
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Destination)
$compiler = (Resolve-Path -LiteralPath $Iscc).ProviderPath
$bootstrapper = (Resolve-Path -LiteralPath $WebViewBootstrapper).ProviderPath
$signature = Get-AuthenticodeSignature -LiteralPath $bootstrapper
if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notmatch '(^|, )CN=Microsoft Corporation(,|$)') {
    throw 'Microsoft 署名済みの WebView2 Evergreen Bootstrapper を指定してください。'
}
[xml] $project = Get-Content -LiteralPath (Join-Path $repo 'app/ZLWorldEditor.csproj') -Raw
$version = $project.Project.PropertyGroup.Version
$stage = Join-Path $output 'stage'
& (Join-Path $PSScriptRoot 'Build-Windows.ps1') -Destination $stage -ExportTools $ExportTools -ExportPython $ExportPython -NoZip
$source = Join-Path $stage 'ZL World Editor'
$icon = Join-Path $repo 'app/assets/ZLWorldEditor.ico'
$defines = @()
if (([int][bool]$DeltaBaseline + [int][bool]$Integrated + [int][bool]$P52Bridge) -gt 1) {
    throw 'Choose one packaging mode.'
}
if ($P52Bridge) {
    if ($version -ne '0.1.0-preview.53') { throw 'The P52 bridge targets P53.' }
    $defines += '/DUpdateCompatible'
}
if ($DeltaBaseline) {
    $delta = Join-Path $output 'delta'
    New-Item -ItemType Directory -Path $delta -ErrorAction Stop | Out-Null
    function Read-Stage([string] $Path) {
        $root = (Resolve-Path -LiteralPath $Path).ProviderPath.TrimEnd('\')
        $entries = @{}
        foreach ($item in Get-ChildItem -LiteralPath $root -File -Recurse) {
            $relative = $item.FullName.Substring($root.Length + 1)
            if ($item.Name -like '*.pyc' -or $relative -match '(^|\\)__pycache__(\\|$)' -or
                $item.Name -match '^unins.*\.(exe|dat)$') { continue }
            $entries[$relative] = Get-FileHash -LiteralPath $item.FullName -Algorithm SHA256
        }
        if (!$entries.ContainsKey('ZL World Editor.exe')) { throw "The stage has no editor executable. $root" }
        $entries
    }
    $target = Read-Stage $source
    $changed = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    $hashes = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($baseline in $DeltaBaseline) {
        $previous = Read-Stage $baseline
        [void]$hashes.Add($previous['ZL World Editor.exe'].Hash)
        foreach ($relative in $previous.Keys) {
            if (!$target.ContainsKey($relative)) {
                throw "A previously shipped file is absent from the new stage. Review its removal before the delta build. $relative"
            }
        }
        foreach ($relative in $target.Keys) {
            if (!$previous.ContainsKey($relative) -or $previous[$relative].Hash -ne $target[$relative].Hash) {
                [void]$changed.Add($relative)
            }
        }
    }
    if (!$changed.Contains('ZL World Editor.exe') -or $hashes.Contains($target['ZL World Editor.exe'].Hash)) {
        throw 'The target editor must differ from every baseline editor.'
    }
    $changed | Sort-Object | ForEach-Object {
        $relative = $_
        $destinationFile = Join-Path $delta $relative
        [IO.Directory]::CreateDirectory((Split-Path -Parent $destinationFile)) | Out-Null
        Copy-Item -LiteralPath $target[$relative].Path -Destination $destinationFile
        "$($target[$relative].Hash.ToLowerInvariant())  $relative"
    } | Set-Content -LiteralPath (Join-Path $output 'delta-files.sha256') -Encoding utf8
    $defines += "/DDeltaSource=$delta", ("/DDeltaBaseHashes=|" + (($hashes | Sort-Object) -join '|') + '|')
}
& $compiler @defines ("/DAppVersion=$version") ("/DSourceDir=$source") ("/DOutputDir=$output") ("/DSetupIcon=$icon") ("/DBootstrapper=$bootstrapper") (Join-Path $PSScriptRoot 'Setup.iss')
if ($LASTEXITCODE -ne 0) { throw 'インストーラーの生成に失敗しました。' }
$installer = Get-Item -LiteralPath (Join-Path $output 'ZL-World-Editor-Setup-win-x64.exe')
if ($Integrated) {
    $newName = "ZL-World-Editor-P$($version.Split('.')[-1])-Integrated-Setup-win-x64.exe"
    $installer = $installer | Rename-Item -NewName $newName -PassThru
} elseif ($installer.Length -gt 256MB) { throw 'インストーラーがアップデートチェックの上限 256 MiB を超えています。' }
$hash = Get-FileHash -LiteralPath $installer.FullName -Algorithm SHA256
"$($hash.Hash.ToLowerInvariant())  $($installer.Name)" |
    Set-Content -LiteralPath ($installer.FullName + '.sha256') -Encoding ascii
$hash
