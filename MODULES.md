# ZL World Editor の抽出・変換モジュール

複数ワールド・補助資源・ユーザー編集・生成要素を統合する書き出し全体の設計は、[ワールドの抽出・編集・ゲームへの書き出し設計](WORLD-PIPELINE.md)を参照してください。

抽出器は原本から共通中間データを作ります。変換器は保存済みの中間データから移植先ごとのファイルを作ります。たとえば UG2 の Bayview は一度抽出しておけば、対応する MW、Undercover、Hot Pursuit Remastered 用の変換器から同じフォルダーを選べます。

W2C を原本とする抽出器・変換器も保持し、World 原本の経路と並存させます。W2C の原本種別は MOD です。ゲーム一覧への登録には使用しません。記述ファイルの既存キー `sourceGame` は原本の識別子を表すため、W2C 用モジュールでは `w2c` を指定できます。

World→MW 系は、W2C・オリジナル World・United 版の選択による固有差を保持しながら、基本的なワールド構成を揃えることを最終目標にします。各原本の抽出アダプターが共通中間データを作り、同じ MW 向け構築・変換工程へ渡します。道路、地形・建物・壁、描画と接触の対応、可動小物、ブレーカー、演出・アニメーション、全体地図・レーダーの機能を共通の比較表で検証します。未実装や資源不足は固有差と区別して記録します。現在のオリジナル World の検証素材に United や W2C の素材を混入させません。

### World 系列の一本化

```text
W2C（MOD） ─┐
World      ─┼→ World 系列の抽出器（1つ）→ 共通中間データ → MW 用変換器（1つ）→ MW
United     ─┘                                 ├→ UC 用変換器（1つ）→ UC
                                              └→ HPR 用変換器（1つ）→ HPR
```

一本の抽出器の内部で各原本の読み取りを切り替えます。中間データには原本系列に共通の形式識別子、選択した原本の種類（ゲーム／MOD）、版、ハッシュ、固有差、資産の来歴を保持します。変換器は「入力元ゲーム／MOD → 導入先ゲーム」の組ごとに分けます。複数ワールドを含むプロジェクトでは各ワールドを対応する変換器へ渡し、その出力を統合します。中間データ、原本情報、座標系と補助資源の検証は共通契約とします。既存 W2C の入口と保存プロジェクトは移行中も保持します。

## 配置と実行

エディタの起動画面で **抽出・変換モジュール → モジュールフォルダーを開く** を選びます。モジュール記述ファイルと Windows 用の実行ファイルを、エディタの EXE を基準に次のように配置します。

```text
ZL World Editor.exe
module/
  unpacker/
    ug2.unp
    ug2.exe
  converter/
    ug2tomw.cnv
    ug2tomw.exe
```

モジュールをサブフォルダーにまとめることもできます。記述ファイルと実行ファイルの場所は相対パスで指定します。エディタのインストール版を同じフォルダーへ更新・再インストールした場合、配置済みのモジュールはそのまま使えます。

配置したら **再読み込み** を押します。抽出器を選んで **抽出を実行…** を押し、原本ゲームのフォルダーと出力先の親フォルダーを選びます。変換器を選んで **変換を実行…** を押すと、抽出済みフォルダー、必要な場合は移植先ゲームのフォルダー、出力先の親フォルダーを選びます。エディタは親フォルダーの下に新規の出力フォルダーを作り、そのパスを結果に表示します。

### オリジナル W2C 2.0.0 を既存の RC7 r33 で書き出す

**抽出・変換モジュール → World to MW → 変換を実行…** から、W2C 2.0.0 の品質別フォルダーにある `L5RA.BUN` と、導入先 MW の `TRACKS/L2RA.BUN` を選択します。移植先と別の未改変 MW を参照に使う場合は、そのゲームのルートを指定します。必須参照元には展開済みの **W2CtoMW RC7 r33** のルートを選びます。Carbon と Undercover の変換済み資源パックを使う場合は、それぞれ `Resources` を含むフォルダーを選びます。World United を使う場合は対応する展開済み原本か MOD キャッシュを選びます。

RC7 r33 が原本を読み直し、指定した別フォルダーに変換結果を保存します。使用した追加参照元は、出力フォルダーの隣にある `<出力名>.zlmodule-references.json` に記録します。ゲームへ導入する操作は RC7 r33 の導入機能から行います。W2C 原本は MaxHwoy の MOD です。 [W2C 配布ページ](https://nfsmods.xyz/mod/3041)

## 記述ファイル

`.unp` は抽出器、`.cnv` は変換器の UTF-8 JSON ファイルです。以下は作者が自分の実行ファイルに合わせて記述する例です。

**`ug2.unp`**

```json
{
  "schema": 1,
  "id": "ug2",
  "name": "UG2 Bayview Extractor",
  "sourceGame": "ug2",
  "format": "nfs.ug2.world@1",
  "executable": "ug2.exe"
}
```

**`ug2tomw.cnv`**

```json
{
  "schema": 1,
  "id": "ug2tomw",
  "name": "UG2 Bayview → Most Wanted (2005)",
  "sourceGame": "ug2",
  "format": "nfs.ug2.world@1",
  "targetGame": "mw",
  "requiresTarget": true,
  "executable": "ug2tomw.exe"
}
```

- `id` は拡張子を除いたファイル名と一致させます。英小文字か数字で始め、残りにハイフン、アンダースコアも使えます。同じ種類のモジュールで ID を重複させないでください。
- `name` はエディタに表示する名前です。`executable` は記述ファイルの同じフォルダーかその配下にある Windows の EXE を相対パスで指定します。モジュールと EXE は実体を配置してください。
- `sourceGame` と `format` は中間データの識別子です。変換器で読み込む値は抽出器が出力した値と一致させます。同じ原本でも互換性を失う形式改訂では `format` の版を更新します。
- 変換器は `targetGame` を指定します。移植先の元ファイルが必要な場合に `requiresTarget` を `true` にします。省略時は `false` です。

## 実行時の引数と出力

### 追加参照元の要件

原本と移植先以外の素材が必要な変換器は、`.cnv` に `requirements` を宣言します。Carbon が必要な World→MW、別のゲームを補助資源として使う変換などに共通の仕様です。実際に必要な機能を `purpose` に書き、必須か任意かを明示してください。任意の参照元を省略した場合の機能制限もここに記載します。参照元が不要な経路では要件を追加しません。

以下は**仕様説明用の断片**です。架空のハッシュを実際の記述ファイルで使わず、検証済みファイルの実測値へ置き換えてください。

```json
{
  "requirements": [
    {
      "id": "pursuit-support",
      "name": "Pursuit support assets",
      "required": true,
      "purpose": "この変換経路で必要なブレーカーの演出とカメラ",
      "alternatives": [
        {
          "id": "carbon-verified-edition",
          "name": "Carbon: verified edition",
          "kind": "game",
          "files": [
            { "path": "GLOBAL/GlobalB.lzc", "sha256": ["検証した対応版の64桁SHA-256"] }
          ]
        },
        {
          "id": "converted-support-v1",
          "name": "Converted support pack v1",
          "kind": "resource-pack",
          "files": [
            { "path": "support.bin", "sha256": ["検証したパックの64桁SHA-256"] }
          ]
        }
      ]
    }
  ]
}
```

- `requirements` の省略時は追加参照元なしです。既存モジュールの引数は変わりません。
- 原本によって要件が異なる場合、要件に `"sourceVariants": ["world", "world-united"]` のような条件を付けられます。変換入力の `world.json` にある `sourceVariant` と照合し、該当する要件だけを選択・検証します。条件を省略した要件は全原本で適用します。条件付き要件がある場合に `sourceVariant` が欠けていれば実行を止めます。原本選択による機能差と資源の必要性は同じ一本の変換器で扱います。
- 一本化後の World 系列の `world.json` は、たとえば `"sourceGame": "nfs-world"` と共通の `format` を使い、`sourceVariant` に `w2c`・`world`・`world-united`、`sourceKind` に `mod`・`game`・`mod` をそれぞれ記録します。既存原本識別子の意味を変える場合は抽出器・変換器を同時に対応させ、旧プロジェクトの読み込みを保持してください。
- 要件の `id` は一意です。`required: true` は必須、`false` は任意です。`alternatives` は同じ要件を満たす代替候補です。対応版や資源パックごとに候補を分け、`kind` を `game`、`mod`、`resource-pack` のいずれかにします。W2C は `mod` です。
- 各候補の `files` に相対パスと許可する SHA-256 の配列を記載します。同じ候補の全ファイルが一致した場合に使用できます。互換性のある複数ファイルの組み合わせを保証できない場合は、版ごとに候補を分けます。実行ファイルの存在だけで対応版を判定しないでください。
- エディタは要件と用途を表示し、参照フォルダーを選択して実行前に照合します。必須の選択をキャンセルすると実行を中止します。任意の選択はキャンセルで省略できます。選択した任意参照元が不適合の場合も実行を止めます。追加参照元の配下へ成果物を出力できません。
- 照合済みの選択を `--reference <要件ID>=<絶対フォルダーパス>` として繰り返し渡します。例: `--reference pursuit-support=C:\\Games\\Need for Speed Carbon`。引数はシェルを介さず個別に渡します。
- 変換器は選択された参照元だけを読み、実際に読み込むファイルの対応版と依存関係も検証してください。候補の種類に応じた読み込みを行い、無断の素材代替や別インストール先の探索をしません。
- 成功時、エディタは `zlmodule-references.json` に選択した候補と実測ハッシュ、省略した任意要件を記録します。この名前はエディタ用に予約されています。変換器も実際に使用した資産と未変換の機能を自分の変換レポートへ記録してください。参照元そのものは成果物にコピーしません。

The optional `requirements` array declares supplementary sources per converter, including required/optional status, purpose, edition-specific file hashes and interchangeable original/MOD/converted-pack alternatives. Selected directories are verified before launch and passed as repeated `--reference id=absolute-path` arguments. Missing required or incompatible selected sources stop the run. The editor records verified references and omitted optional dependencies in `zlmodule-references.json`; converters must also validate and report the files they actually use.

| モジュール | エディタが渡す引数 | 出力 |
| --- | --- | --- |
| 抽出器 | `--source <原本ゲームのフォルダー> --output <出力フォルダー>` | `world.json` と共通中間データ |
| 変換器 | `--input <抽出済みフォルダー> --output <出力フォルダー>` | 移植先用のファイル |
| `requiresTarget: true` の変換器 | 上記に `--target <移植先ゲームのフォルダー>` を追加 | 移植先の元ファイルに基づく変換結果 |

引数のパスは絶対パスです。作業ディレクトリは EXE が入っているフォルダーです。モジュールは `--output` の空の作業フォルダーに書き込み、成功時には終了コード 0 を返します。出力の検証後にエディタが作業フォルダーを成果物の名前へ変更するため、成果物内のファイル参照には相対パスを使ってください。エディタは中身のある未完了出力を保持して、エラー時にそのパスを表示します。

エディタは利用者が明示的に選んだ EXE を起動します。モジュールはエディタと同じ Windows ユーザーの権限で実行されるため、信頼できるものだけを配置してください。

抽出器は出力フォルダーの直下に `world.json` を置きます。以下の値は形式を示す例です。`sourceHashes` には原本フォルダーからの相対パスと、使用した原本ファイルごとの実測 SHA-256 を少なくとも1件記録します。未抽出項目がない場合は `missing` を空の配列にします。

```json
{
  "schema": 1,
  "sourceGame": "ug2",
  "format": "nfs.ug2.world@1",
  "extractorVersion": "1.0.0",
  "coordinateSystem": "実際の原本座標系",
  "units": "m",
  "sourceHashes": {
    "Tracks/L4RA.BUN": "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
  },
  "missing": ["未抽出の項目"]
}
```

共通中間データには原本の座標と単位、区画・配置・資産の ID を保持します。原本に含まれる描画、テクスチャと上位ミップ、接触、道路、配置、可動物、パースートブレーカー、演出、アニメーション、地図・レーダーをその形式に記録し、抽出できなかった項目は `missing` に列挙します。座標変換、対象ゲームの容量制限、ローダー向け出力、追加資源の照合は変換器が担当します。エディタでの編集は別途プロジェクトに保存します。

モジュール方式とエディタの既存のゲーム書き出しはそれぞれ利用できます。上の構成例にある UG2 用 EXE は配布物に含まれていません。

## English quick start

From the editor start screen choose **Extraction & Conversion Modules** and **Open module folder**. Place a UTF-8 JSON `.unp` or `.cnv` descriptor in the corresponding directory with its Windows executable. Choose **Reload**, then **Run unpacker…** or **Run converter…**. The editor creates a new output directory under the parent you choose and shows its path.

Use the descriptor fields, argument names, and `world.json` contract above. An unpacker produces reusable data in the source coordinates. A converter accepts the same `sourceGame` and `format` declared in that data and emits files for its target game. Only install modules you trust.


## preview.29: 同梱モジュールと自動選択

標準の読み込み・書き出しも `module` の定義を通ります。共通デコーダーは `ZL.World.Core`、実行アダプターは `module/runtime/ZL.Native.World.Module.dll` です。MW、Carbon、World、United、UG2、Undercover、HPR、MW2012 の抽出定義と、既存の MW / UG2 書き出し定義を同梱します。World の W2C・MW配置済みデータは、同じ読み込みアダプターの配置済みデータ入口を使用します。

マネージド定義は `executable` の代わりに `managedAssembly` を使用します。このパスは **module ルートからの相対パス**です。リンク、親ディレクトリ参照は使用できません。プロジェクト変換器は `projectExport: true`、`sourceGame: "any"` または対象原本を指定します。原本が一致する定義を優先し、同条件では外部定義を優先します。対話型読み込みは対応するマネージド定義を使用します。

「ゲームに書き出し」では、原本と対象ゲームに一致するプロジェクト変換器、登録済みゲーム、宣言された必須参照元のハッシュを確認して自動選択します。同梱変換器の実装済み範囲を超えるワールド移植は有効になりません。抽出済みフォルダー用の従来 EXE モジュールはそのまま使用できます。

抽出モジュールを単独で実行すると、区画メッシュ・モデル対応表・テクスチャ・原本ハッシュ・分類・動作資料を保存します。未変換のネイティブ物理は `missing` に残します。原本のゲーム資産はインストーラーには含みません。抽出中も保存先に50 GiBの空きを残す必要があります。

### English

Built-in readers and existing MW / UG2 exporters now have descriptors in `module`. The shared decoder is `ZL.World.Core`; the adapter DLL is `module/runtime/ZL.Native.World.Module.dll`. Managed paths are relative to the module root. `projectExport: true` selects the edited-project protocol; legacy executable modules keep their folder protocol. Source-specific compatible modules take precedence over `any`. Unsupported world/physics conversions remain unavailable, and extraction records unconverted native physics in `missing`.


## 2026-12-09 の保持・対応状況

- `module/retained/registry.json` と `source-baselines/20261209/` にソースの所在・SHA-256・コピーを保持。ゲームの原本や変換済みアセットは含めない。
- W2C→MW: 既存公開コンバーターの処理を保持。エディター用アダプターの再検証は別工程。
- Undercover→MW: 既存TriCityBayコンポーネント処理を保持。単独変換器への分離は未完。
- UG2→MW: 直近の汎用処理を `native-export-ug2-to-mw` として明示的に保持。未完。
- World→MW: 専用の元処理は `WorldMapPort`。エディター用の専用モジュール統合は未完で、汎用MW変換器で代用しない。

分類設定はエディターの表示補助。分類変更を理由とする接触の生成・物性変換・書き出しの拒否は行わない。接触は明示的な編集と原本データ、可動物は原本の物理登録を使用する。

## Seacrest を W2CtoMW に追加する

1. HPR のゲームフォルダーを抽出器 `native-unpack-hpr` で抽出します。原本と同じ `PVS.BNDL` を参照する抽出結果を再利用できます。
2. W2CtoMW をベースに HPR を 1 件配置したプロジェクトを開き、「ゲームに書き出し」で Most Wanted (2005) を選択します。抽出結果のフォルダーと ZIP の保存先を選ぶと、`nfs-hpr-to-mw` が編集中の位置・回転・ピボット・縮尺を反映します。配置以外の未対応編集があれば、その名前を表示して停止します。
3. ZIP は `W2CMWPublic/AddOns/Seacrest/` と `export-report.json` を含みます。Seacrest 対応版の W2CtoMW ローダーと、プロジェクトと同じ W2C ベース世代で使用してください。Del の移動先は原本道路と出力済み接触から選定します。HPR の AI、レーダー、可動・破壊演出、空・遠景は今回の追加地区に含まれません。

フォルダー出力はモジュール一覧の `nfs-hpr-to-mw` からも実行できます。入力は `--input <抽出結果> --target <MWゲームフォルダー> --output <空のフォルダー>`。W2CtoMW には `--project <配置済み.zlworld>` が必要です。純正 Rockport 向けの従来の出力はプロジェクト指定なしで利用できます。
## NFS World / NFS World United 1.0.0

抽出パネルで原本に合う NFS World または NFS World United を選びます。
MW へ書き出すには原本をベースワールドとして開き、MW の `TRACKS/L2RA.BUN` を登録します。
対象のインストールに初版と一致する WorldPort があれば、ゲームフォルダーからその世代を読み込みます。
別の場所に保管した変換済み世代は、書き出し時に `generation.json` を選択できます。
初版のファイル一覧と SHA-256 は `module/converter/world-to-mw/generations/` にあります。ゲームデータは手元の原本や変換済み世代を使用します。

United で「サンフアン島を削除」を選んだ場合は、島を除外して変換した世代の `generation.json` を指定します。エディタは通常版と島除外版の選択先を個別に記憶します。

