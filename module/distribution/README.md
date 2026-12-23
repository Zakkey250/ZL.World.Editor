# ZL.World.Editor modules — W2CtoMW Beta 0.1.0 baseline

## 納品内容

```text
module/
  unpacker/
    W2C/             beta010-w2c.unp / Beta010Module.exe
    Undercover/      beta010-undercover.unp / Beta010Module.exe
  converter/
    W2CtoMW/         beta010-w2c-to-mw.cnv / Beta010Module.exe / _engine/
    UndercovertoMW/  beta010-undercover-to-mw.cnv / Beta010Module.exe
```

**Beta 0.1.0をそのまま保持した抽出・変換部品です。Hotfix 1や、ZL.World.Editorの汎用ゲーム変換器には置き換えていません。** 共有エンジンは `converter/W2CtoMW/_engine/` に1組だけ置いています。4つのフォルダーをセットで配置し、名前を変えないでください。

元のβEXEと `_internal` の既存ファイルはバイト一致で保持しています。`_internal` には、元の変換器が参照する公開βソースの `.py` も追加しています。4つの実行入口では画面起動用スクリプトだけをモジュール用に差し替え、共有ランタイムの場所を指定しました。元のPYZは丸ごと一致し、抽出・変換を含む1,284モジュールのコードは無変更です。追加した接続処理は `_engine/beta_adapter.py` です。`_engine/source/` は公開βソースZIPと一致する原本です。

`provenance.json`、`_engine/baseline-files.json`、`_engine/source-files.json` に元ファイルとSHAを記録しています。原本ゲームのデータと変換済みのCarbon/Undercover資源パックは、このZIPに含めていません。βに含まれる生成器用の固定レシピ・設定・DLL・補助EXEは、同じものを保持しています。

## エディタへの配置

エディタのEXEの隣へ `module/` をマージ配置し、「抽出・変換モジュール」の再読み込みを実行します。既存の `.unp` / `.cnv` は削除・上書きしません。独立ID `beta010-*` を使用します。

抽出2・変換2が登録されることを、現行エディタの `WorldModules` で確認済みです。これらは抽出フォルダーを入力するEXEモジュールです。`projectExport` モジュールではありません。

## 中間形式

| 原本 | `sourceGame` | `format` | 正本 |
| --- | --- | --- | --- |
| W2C MOD | `w2c` | `nfs.w2c.beta010.ir@1` | `source/` のβ SourceWorld IR |
| Undercover | `undercover` | `nfs.undercover.beta010.ir@1` | `source/` のβ SourceWorld IR、`channels/`、`inventory.json` |

各抽出結果の直下へ `world.json` を生成し、原本座標・単位・実測SHA・原本参照・抽出器のSHAを記録します。IRは相対パスで参照します。Beta処理が後段で必要とする原本は読み取り専用の参照として残す必要があります。原本を消しても変換できる自立した中間形式へ改変したものではありません。

**エディタの `zl-world-mesh@1` ページや編集済みプロジェクトへの投影・逆変換は、このZIPの範囲外です。** 現行エディタの画面編集を自動でβIRへ反映する機能も追加していません。βIR内のモデル・材質・配置・物理資料を正本として扱います。W2C変換は原本の再抽出をせず、この保存済みIRを作業領域へステージしてβの元の変換工程へ渡します。元の検証器が未対応のIR編集を拒否する場合、原本へ黙って戻すことはありません。

## W2C → MW

1. W2C原本を抽出します。既定品質はX360。CLIでは `--quality NORMAL` / `WORLD` / `X360` を選べます。
2. W2CtoMWでは抽出結果と対応するMW原本フォルダーを指定します。
3. `beta-support` 参照元として、β 0.1.0完全版のフォルダー（`Resources/Carbon.w2pack` と `Resources/Undercover.w2pack` を含む）を選びます。両パックのSHAを検査します。
4. 出力先の `package/` に、βと同じ経路のMW用パッケージを生成します。ゲームへの導入は実行しません。

```powershell
module\unpacker\W2C\Beta010Module.exe --source "W2C原本" --output "新しい中間出力" --quality X360
module\converter\W2CtoMW\Beta010Module.exe --input "中間出力" --target "対応MW参考元" --output "新しい出力" --reference "beta-support=β完全版フォルダー"
```

CLIの追加参照: `mw-reference=無改造MW`、`w2c-originals=W2C原本`、`world-united=対応United原本`。通常は抽出時に記録した原本を使います。これら任意の参照をエディタが自動で選ぶ機能は追加していません。原本を別の場所へ移した場合は、βIR内の原本パスの整合も必要です。

元のβの対象EXE・原本ハッシュ・容量・追跡データ等の条件はそのままです。Hotfixの受付緩和は含みません。

## Undercover → MW

1. Undercover原本から `SourceWorld uc-export ... world` と `uc-materials` を実行し、モデル・材質・テクスチャ・配置・システムのβIRを抽出します。
2. UndercovertoMWの移植先欄には、**β形式のW2C MW基準パッケージ**（`World/L5RA.w2i` と `Core/TRACKS/L2RA.BUN` を含むフォルダー）を指定します。通常のバニラMWフォルダーだけでは足りません。CLIでは `--reference w2c-base=基準パッケージ` でも指定できます。
3. βに保持された `model_gpu.compile_all`、`tri_city_bay.build`、`tri_city_roads.write_road_pack` と、公開βソースの `tri_city_collision.recover` を使用します。独自の汎用エクスポーターには置き換えません。

```powershell
module\unpacker\Undercover\Beta010Module.exe --source "Undercover原本" --output "新しいUC中間出力"
module\converter\UndercovertoMW\Beta010Module.exe --input "UC中間出力" --target "W2C MW基準パッケージ" --output "新しいUC変換出力"
```

出力は `geometry/World`（MW描画ページ・材質・外観・mount）、`roads/`（MW道路資源）、`collision-ir.npz`（βの復元済み接触IR）、`conversion-report.json` です。

**Undercover単体をそのままMWにインストールできる完成パッケージとはしていません。** β本体が使うTCB接続・ネイティブCARP配置・地図統合は、W2C基準との後段の接続処理です。元コードはエンジン内に保持していますが、この4入口のUC出力にその完了を宣言しません。回転を含む接触処理は、未対応の代替処理を入れず停止します。Undercoverの可動小物・ブレーカー等もβの到達範囲を引き継ぎます。

## 検証と依存

- 公開βZIPのSHAを確認し、同梱した元実行物・ライブラリ・通知を公開ZIPと全件照合。
- 4入口の `--help`、必須引数エラー、`--verify-engine` を確認。
- 現行エディタで2抽出器・2変換器がエラーなく検出されることを確認。
- 全ワールドの再抽出・全変換、編集GUIからの往復、ゲーム内動作は未検証。
- 原本とターゲットには書き込まず、出力のみを作成します。ゲーム起動・導入はしません。ログ設定はβのまま、追加診断ログは既定で生成しません。抽出・変換レポートは成果物として保存します。
- 固定レシピなどを除くゲーム資産は別途必要です。クレジット・ライセンスは `CREDITS.md`、`notices/`、`_engine/source/THIRD_PARTY_NOTICES.md` を参照してください。

## English

This package groups the exact W2CtoMW Beta 0.1.0 backend into two original-source unpackers and two MW conversion component adapters. It excludes Hotfix changes and the editor's generic exporters. All 1,284 frozen PYZ modules and original runtime payloads are preserved. Four new entry scripts share one runtime. Game originals and the separately distributed Carbon/Undercover resource packs are not bundled.

Unpackers produce Beta SourceWorld IR with a `world.json` folder-protocol manifest. W2CtoMW stages that saved IR at the extraction boundary and calls the unchanged Beta conversion pipeline. It requires the matching Beta support packs and original resources. UndercovertoMW uses the retained Beta geometry/model/road builders and recovered collision IR; it requires a W2C MW base package and emits a component, not a standalone installable UC port. Final docking, native CARP and merged-map closure are not claimed.

These are folder-protocol modules, not edited-project exporters. Projection between Beta IR and the editor's mesh/project edit format is not supplied. Original verification can reject unsupported edits; no silent original re-extraction or substitution is used. Whole-world conversion and gameplay were not revalidated for this integration package. Place all four folders together and keep their names unchanged.
