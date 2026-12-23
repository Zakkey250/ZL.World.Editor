# Codex・AIエージェントから書き出す

エディタの EXE があるフォルダーを起点にします。Codex などのエージェントには、入力プロジェクト、対象原本、出力先を絶対パスで渡してください。AI 範囲の MCP は範囲取得と生成物の配置を担当します。生成結果を使う場合は、エディタでプロジェクトを保存してから対応する書き出しを実行します。

| 入力 | 書き出し経路 |
| --- | --- |
| World／United の変換済み世代 | 配布 EXE の `--export-world-to-mw` |
| KANTO COMPACT の MapNG タイル | 同梱の `tools/kanto_source.py plan` と `--export-mw-tiles` |
| その他の編集済み .zlworld | エディタの「ゲームに書き出し」で対象に対応する経路を選択。対応先と必要な基底は [MODULES.md](MODULES.md) を参照 |
| Citystate Metropolis への投影 | エディタで対象を選び、Citystate の投影ボタンから GLB を出力 |

## 自動実行の共通手順

PowerShell では、GUI形式の EXE でも処理終了を待って終了コードを取得します。指定する作業フォルダーは事前に作成し、毎回、新しい ZIP 名とレポート名を使用してください。ZIP を作る操作と、ゲームへ導入する操作は別に行います。

```powershell
function Invoke-ZlExport($Editor, $Command, $Plan, $Zip, $Report) {
    foreach ($Path in @($Editor, $Plan, $Zip, $Report)) {
        if (![IO.Path]::IsPathFullyQualified($Path) -or $Path.Contains('"')) {
            throw 'すべてのパスを引用符を含まない絶対パスで指定してください。'
        }
    }
    if ($Command -notin '--export-world-to-mw', '--export-mw-tiles') {
        throw 'このガイドの書き出しコマンドを指定してください。'
    }
    if ((Test-Path -LiteralPath $Zip) -or (Test-Path -LiteralPath $Report) -or
        [IO.Path]::GetFullPath($Zip) -eq [IO.Path]::GetFullPath($Report)) {
        throw 'ZIP とレポートにそれぞれ新しい出力パスを指定してください。'
    }
    $Arguments = $Command + ' "' + $Plan + '" "' + $Zip + '" "' + $Report + '"'
    $Process = Start-Process -FilePath $Editor -ArgumentList $Arguments -WindowStyle Hidden -Wait -PassThru
    if (!(Test-Path -LiteralPath $Report -PathType Leaf)) {
        throw "書き出しレポートがありません。終了コード $($Process.ExitCode)"
    }
    $Result = Get-Content -LiteralPath $Report -Raw | ConvertFrom-Json
    if ($Process.ExitCode -ne 0 -or $Result.error -or !(Test-Path -LiteralPath $Zip -PathType Leaf)) {
        throw "書き出し失敗。終了コード $($Process.ExitCode)。$($Result.error)"
    }
    $Result
    Get-FileHash -LiteralPath $Zip -Algorithm SHA256
}
```

成功後は ZIP を開き、外部レポートのビルド ID とページ数を照合します。World／United は ZIP 内の `export-report.json` にある `buildId` と `pages`、KANTO などの新規ワールド置換は同ファイルの `overlay.buildId` と `overlay.pages` を使います。レポートに `runtimeFiles` がある場合は全対象のファイル名、サイズ、SHA-256 も照合してください。書き出しの成功と、導入先の起動・走行確認は別の結果として記録します。

## World／United → MW

次の JSON を UTF-8 で保存します。JSON の Windows パスではバックスラッシュを二重にします。

```json
{
  "sourceVariant": "world",
  "games": { "world": "C:\\Games\\NFS World\\Tracks\\L5RA.BUN" },
  "targetBase": "C:\\Labs\\MW World\\TRACKS\\L2RA.BUN",
  "request": {
    "mode": "world-to-mw",
    "assemblies": [],
    "omitSanJuan": false
  }
}
```

- `targetBase` は、選んだ変換済み世代に対応する MW の `TRACKS/L2RA.BUN` です。別フォルダーにある世代を使う場合は `request.worldGenerationReceipt` にその世代の `generation.json` の絶対パスを指定します。
- United は `sourceVariant` と `games` のキーを両方とも `world-united` にし、United の原本と対応する世代を指定します。サンフアン島と遠景を除外する場合は `omitSanJuan` を `true` にし、島除外用の世代を指定します。
- この JSON は変換済み世代を書き出す例です。既存プロジェクトの道路・配置・接触などの編集を反映するには、保存したプロジェクトをエディタで開いて「ゲームに書き出し」を使い、出力レポートを確認します。

```powershell
Invoke-ZlExport $Editor '--export-world-to-mw' $Plan $Zip $Report
```

## KANTO COMPACT → MW

素材 ZIP、同じ版の9件の編集用 `.zlworld`、純正 MW の `TRACKS/L2RA.BUN` を用意します。素材 ZIP と編集用タイルは別ファイルです。素材の検証でタイルや小物の対応が拒否された場合は、対応する原本一式を揃えてから計画を生成します。

```powershell
$Install = Split-Path -Parent $Editor
$Python = Join-Path $Install 'loader\python\python.exe'
$Kanto = Join-Path $Install 'tools\kanto_source.py'
& $Python $Kanto plan $MaterialsZip $TileFolder $StockMwLayout $Plan
if ($LASTEXITCODE -ne 0) { throw 'KANTO の計画生成に失敗しました。' }
Invoke-ZlExport $Editor '--export-mw-tiles' $Plan $Zip $Report
```

計画には各タイルの絶対パス、素材 ZIP、CARP、開始位置が入ります。入力は埋め込み MapNG モデルを持つプロジェクトです。W2C ベースや、追加のエディタレイヤーを含むプロジェクトは、この一括置換経路の入力に使いません。小物の配置や元モデルを編集した場合は、素材側の所有テーブルを再生成してから検証します。

## 編集プロジェクトと Citystate

一般の編集プロジェクトでは、再度開いて対象ゲーム、基底、変換モードと参照元を確認し、エディタの書き出し操作を使います。モジュールが対応しない組み合わせは、別原本の変換器で代用せず、表示された理由を結果に記録してください。Beta 0.1.0 の W2C／Undercover モジュールは P53 の統合セットアップに同梱しています。Undercover の Beta は W2C ベース向けの部品と接触中間データを出力します。

Citystate の投影は選択したメッシュを GLB に出す操作です。対応するデスクトップ版では Windows の「ドキュメント」内にある `Citystate Metropolis/Projections` に保存します。Citystate 側で投影を読み込み、位置・向き・テクスチャを確認します。MapNG の読み込みは GLB 形式です。ZL City Snapshot の .cmworld は都市情報とメッシュを含む別形式で、P53 の MapNG 入り口から直接開けません。

## English

The generation MCP supports region lookup, roads/terrain and building generation. Save the editor project before exporting authored changes. Use the installed executable from a local shell to export a prepared World/United generation or a verified KANTO MapNG plan. Use the editor UI for saved project exports and the Citystate GLB projection. Read the process exit code and report, verify the archive, and install it only as a separate operation.
