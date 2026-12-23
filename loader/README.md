# ZL.World.Loader for Most Wanted 2005

ゲームのルートにある同じ `ZL.World.Loader.asi` が、起動時に純正 Rockport と W2CtoMW の経路を切り替えます。純正 Rockport の基本データはゲーム標準のストリーマーへ渡し、`ZL.StockRockport/mount.json` がある場合は純正 Rockport 用のエディター出力を追加します。W2CtoMW のインストールがある場合は、有効な世代と対応するエディター出力を読み込みます。ローダーの切り替えは不要です。

タスクバー左端の「ゲームに書き出し」で **Most Wanted (2005)** を選び、対象コピーの `W2CMWPublic/installation.json` を指定します。ZIP には、対応する `ZL.World.Loader.asi`、描画ページ、テクスチャ、衝突データが入ります。新設の道路・地形・アセットと、配置済みの UG2 アセンブリを一つのパッケージに含められます。

「ゲームフォルダから開く」で W2CtoMW 導入済みの MW フォルダを選ぶと、エディタが有効な世代と追加地域を読み込みます。この状態からの書き出しは、読み込んだ世代を使います。既設の ZL Assembly は新規追加物と同じ ZIP に引き継がれます。W2C 本体、追加地域、純正 Rockport は導入先のゲームフォルダから参照します。

UG2 アセンブリだけを中間ファイルに保存するには、配置物のプロパティから「MW アセンブリ出力…」を選択します。

## ビルドと配置

`build_loader.py` は検証に使った2026年12月4日の最適化済み W2C Win32 ソースを新規ディレクトリに複製し、ZL 用マウントを追加してビルドします。MSBuild、v143、D3DX ヘッダー、Windows SDK の `fxc.exe` が必要です。

```powershell
py -3.12 loader/build_loader.py W2C_SOURCE BUILD_DIR MSBUILD_EXE D3DX_INCLUDE
```

`compile_assembly.py` には Python 3.12、NumPy、Pillow、W2C の `bundle.py` と `W2CMWv2Repack.exe` が必要です。デスクトップ版は同梱の `loader` フォルダーから W2C コンパイラーとローダーを探します。別配置の場合は `ZL_W2C_BUNDLE`、`ZL_W2C_REPACKER`、`ZL_MW_LOADER` に各ファイルのパスを指定します。Python の場所は `ZL_PYTHON` で指定できます。

CLI では MW 検証用コピーの `installation.json` と新規出力先を指定します。

```powershell
py -3.12 loader/compile_assembly.py MAP.zlassembly GAME/W2CMWPublic/installation.json ASSEMBLY_DIR W2CMWv2Repack.exe W2C_SOURCE/compiler/source-runtime
```

検証用コピーの既存ワールドローダーを退避し、ビルドした `ZL.World.Loader.asi` をゲームのルートに置きます。純正 Rockport 用の ZIP は、ASI Loader のファイル上書きが有効なゲームで `ZL.StockRockport` と `update/TRACKS` を展開します。W2CtoMW では `ZL.World.Loader/Assembly` または `W2CMWPublic/AddOns/Bayview` のどちらか1件をマウントします。

純正 Rockport では `ZL.World.Loader/runtime.ini`、W2CtoMW では `W2CMWPublic/runtime.ini` の `[Debug]` に `Logging=1` を設定すると、同じフォルダーの `runtime.log` に選択した経路が記録されます。W2CtoMW の追加データを読み込むと `ZL_ASSEMBLY_MOUNTED`、描画すると `ZL_ASSEMBLY_DRAW_ACTIVE` が記録されます。

CARP BUN の書き出しは CARP ドロワーから実行できます。ZIP は既存のゲームワールドに配置物を追加するためのパッケージです。レースイベントの登録と既設コースへのつなぎ込みは別途必要です。

## Undercover の既設バリアウォール

MW 用の配置とテクスチャベイクの後に `undercover_barrier_layers.py` を実行します。同じ Undercover 原本から生成した ZL Native 抽出を指定すると、モデルごとの面範囲からレース用の壁と矢印板を「既設バリアウォール」に割り当てます。以前の変換でこのレイヤーに入った常設壁やガードレールは、保存済みの描画参照を保ったまま元の表示分類に戻します。旧変換を引き継いだ区画を含める場合は、元の配置と照合済みの面データを `--legacy-evidence` で渡します。

```powershell
$env:PYTHONPATH = "W2C_SOURCE/compiler/source-runtime;W2C_SOURCE/public-converter"
py -3.12 loader/undercover_barrier_layers.py CURRENT_MOUNT NATIVE_EXTRACT NEW_MOUNT --repacker W2CMWv2Repack.exe --report barrier-layers.json
```

保存済みの区画編集を引き継ぐ場合は、新しいマウントを指定する前に、その編集が参照する描画グループが一致することを確認します。面が複数の描画グループに分割された区画では、保存済みの面参照を移します。

旧抽出に遠景用 LOD の単独配置が含まれる場合は、`undercover_placement_repair.py` に同じ原本の ZL Native 抽出、`uc-export` の出力、`uc-inventory.json` を渡します。元のシーンに配置のあるモデルを保持し、モデルヘッダーから追加された下位 LOD の面だけを再パックします。

座標と UV が同じ面は、描画グループ全体の面順が元のモデル範囲と一意に一致するときに判定します。既に単独配置を修正したマウントに残る重複だけを対象にする場合は `--coincident-only` を指定します。

```powershell
$env:PYTHONPATH = "W2C_SOURCE/compiler/source-runtime;W2C_SOURCE/compiler/source-world;W2C_SOURCE/public-converter"
py -3.12 loader/undercover_placement_repair.py CURRENT_MOUNT NATIVE_EXTRACT SOURCE_IR uc-inventory.json NEW_MOUNT --repacker W2CMWv2Repack.exe --report placement-audit.json
```

## Underground 2 のアセンブリ試験データ

「ゲームに書き出し」で Underground 2 を選ぶと、表示中のパルモント配置1件を `ZLUG2W01` 形式で出力できます。保存された位置・回転・高さを適用し、本土の描画と接触の浮動小数点座標を UG2 と同じ Z-up で記録します。描画区画には独立した AABB を持たせ、接触面は水平 256 m のセルに登録します。複数のセルにまたがる面は元の面番号を共有します。ZIP にはテクスチャ、試験座標、欠落テクスチャの一覧も入ります。

FRS World Loader の Win32 ビルドで、このリポジトリの `loader/ug2/runtime` を `FRS_EXTENSIONS_DIR` に指定します。

```powershell
cmake -S FRS_SOURCE/loader -B UG2_BUILD -G "Visual Studio 18 2026" -A Win32 -DFRS_EXTENSIONS_DIR="$PWD/loader/ug2/runtime"
cmake --build UG2_BUILD --config Release
```

ゲームコピーで `models/zl-ug2` と対応する `scripts/FRSWorldLoader.asi` を使用すると、ローダーは周辺の描画区画と接触セルを開き、`FRSWorldLoader.log` に地面の照会結果を記録します。試験座標で起動する場合は、同梱の `test-pose.txt` を `models/launch-pose.txt` にコピーします。描画キューと車両物理への接続、CARP、キャッシュ負荷の走行検証が残っています。

UG2 PC v1.2 NTSC-U の 4GB パッチ適用済み実行ファイルで、接触ストリーム登録（`0x486130`）と地形用接触ボディプール初期化（`0x5A0200`）を確認しました。初期化時の地形用接触ボディプールは160スロットです。上限撤廃の検証では、座標形式に加えて、ネイティブ描画区画の選択、接触ボディと更新範囲、道路の経路検索、32ビットゲーム側のメモリ常駐量を個別に測ります。
