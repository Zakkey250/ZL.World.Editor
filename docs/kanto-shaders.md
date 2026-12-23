# KANTO 9タイルの材質とMW描画

## 使われるデータ

MapNGの一括変換で `--mapng-materials` に共通ZIPを渡すと、GLBの材質名から `data/materials.json` を参照する。通常のGLB書き出しには適用しない。今回の9プロジェクトでは36個のGLBに105種類の材質があり、全プリミティブに頂点カラーがある。共通ZIPの材質名と照合できないものは0件だった。

| 入力 | 材質数 | 共有後のDDS数 | 用途 |
| --- | ---: | ---: | --- |
| ベースカラー | 105 | 100 | BC1、切り抜き7種はBC3。4Kの3枚を含む元のミップマップを保持 |
| 法線 | 77 | 74 | BC3のAとGから接空間のXとYを復元。読み込み中は幾何法線を使用 |
| 夜間発光 | 53 | 51 | 夜だけ有効。発光色を暗い外壁の色で再度減衰させずに加算 |

描画ページの頂点形式は40バイトのまま。ピクセルシェーダーでワールド座標とUVの微分から接線を求める。UVの反転を考慮し、つぶれたUVでは幾何法線を使う。頂点カラーの陰影はベースカラーに掛ける。法線用のサンプラーはs7、材質指定はc98。法線のキーはKANTOフラグを持つ静止材質の未使用のstep欄に保存し、夜間発光は既存のmask欄を使う。

## 描画の切り替え

KANTOの材質を含む置換モードで自動的に有効になる。通常のMWでは、固定の昼光と距離に応じた霞を使う。SunSetの対応環境では、時刻・太陽・影・ライト・霧と利用可能な濡れた車道の反射を参照し、SunSetのHDR出力に合わせる。通常のMWに自動時刻変化や動的な街灯を追加する機能は含まない。

比較用コピーの `ZL.World.Loader/runtime.ini` では、次の既定値を必要に応じて変更してゲームを再起動する。

```ini
[Kanto]
Shaders=1
Night=0
Dx12TextureBudget=0
```

- `Shaders=0` で既存の描画経路と比較できる。DDSと切り抜き基準は同一。
- `Night=1` は通常のMWで夜景の発光を検査するための固定照明。SunSetがある場合はSunSetの時刻を使う。
- `Dx12TextureBudget=1` は LBx64 RC3.1 の DX12 経路でテクスチャ割り当てが不足する場合に使う。ベース色は最大1024、法線と夜間発光は最大512の既存ミップから読み込む。書き出し済みDDSの元解像度とDX9経路には影響しない。
- `[Debug]` に `Logging=1` を指定した場合は、`KANTO_MATERIALS` の登録数、`KANTO_SHADER mode=` の実際の選択、`ENVIRONMENT_SHADER ACTIVE` の生成成功、`KANTO_NORMAL_ACTIVE` の最初の法線バインドを確認する。既存ログの `ENVIRONMENT_FRAME sunset=1` は通常版のシェーダー使用時にも出るため、SunSetの判定には使わない。

## 確認方法

`py -3.12 tests/kanto_materials_test.py -v` で材質の参照、切り抜き、従来の材質のバイト保持、欠損拒否を検査する。`tests/kanto_surface_gpu.cpp` はローダーのビルド時に生成されたHLSLのバイトコードを、D3D9のオフスクリーン描画で検査する。Visual Studioのx86開発者コマンドプロンプトで次のように実行する。

```bat
cl /EHsc /std:c++20 /I"BUILD_DIR\runtime\game-mw13\ported" tests\kanto_surface_gpu.cpp d3d9.lib user32.lib
kanto_surface_gpu.exe
```

オフスクリーン検査の記録は `out/kanto-lookdev/gpu-qa.txt`、9タイルの材質と頂点カラーの集計は `out/kanto-lookdev/mesh-materials.json` を参照。

2026年12月23日のRTX 5070 Tiで、通常版とSunSet用の両方で、平面・法線マップ・UV反転・退化UV・頂点色・夜間発光・透過切り抜き・可視性の画素テストを通過した。SunSet用のテストには検査用の固定値を渡した。ゲーム内では東京駅前の壁面、水辺、木の葉と柵、低い視点の白線を同じカメラ位置で比較し、走行時のちらつきやページ切り替えを別途確認する。

## LBx64との接続条件

LBx64 W2CtoMW RC3.1の `src/bridge/renderer/PortableRuntime.h` は、DLSSワーカーの自動起動時に `W2CMWPublic/installation.json` と `W2CMWPublic.asi`、対応するゲーム実行ファイル、SunSetなどを確認する。一方、`loader/WorldMode.h` では前者の導入情報があるとW2Cモードを選び、競合するワールドローダーがあるとロードを中止する。このため、KANTO置換モードで現行RC3.1のDLSS自動起動条件を満たすことはできない。

今回のLBx64比較は、DLSSを無効にした状態でのDX12変換と64ビットホストを対象とする。上記のオフスクリーン検査で確認した範囲はD3D9の描画まで。

## 起動時のストリーミング

置換モードでは開始地点を先に選び、メニュー中もその周辺を読み込む。最初のセクションがそろう間は、各フレームの転送を形状最大3 MiB・実作業2 ms、テクスチャ最大4 MiB・実作業4 msに広げる。走行開始から5秒経過するか、12セクションが描画可能になった時点で通常の上限に戻す。KANTOの夜間発光は描画に必要になった段階で読み込み、各セクションの基本色テクスチャは表示前にそろえる。

`[Replacement]` の `FastStart=0` で比較用に従来の読み込みに戻せる。性能比較では同じゲームコピー、開始座標、解像度で、`ZL_REPLACEMENT_SPAWN` から `ZL_OPENING_VISIBLE milestone=12` までを測る。先読みの開始とゲーム画面の表示は別の時点なので、メニューやプロファイル選択の時間はこの値に含めない。
