# ZL World Editor

Windows向けの『Need for Speed』ワールドエディタ。ゲームのワールドを開き、道路・地形・配置物を編集して、対応する経路で Most Wanted (2005) 向けのデータを書き出せます。UIは日本語・英語に対応しています。

A Windows world editor for Need for Speed. Open supported worlds, edit roads, terrain and placements, and export to Most Wanted (2005) through supported pipelines.

**[P53 統合セットアップをダウンロード / Download P53 Integrated Setup](https://github.com/Zakkey250/ZL.World.Editor/releases/download/v0.1.0-preview.53/ZL-World-Editor-P53-Integrated-Setup-win-x64.exe)** · [リリースノートと SHA-256 / Release notes and checksums](https://github.com/Zakkey250/ZL.World.Editor/releases/tag/v0.1.0-preview.53)

## はじめかた

1. Windows x64 で、名前に **Integrated** が入ったセットアップを実行します。
2. スタートメニューから ZL World Editor を開き、**新規作成** または **ゲームフォルダから開く** を選びます。ゲームを読み込むには、手元の対応ゲームのインストール先を指定します。
3. 編集内容は `.zlworld` として保存します。書き出すときは **ゲームに書き出し** で対象と変換方法を選びます。

P52をお使いの場合は、起動カードの **アップデートチェック** でP53に更新できます。修復済みのBetaモジュール一式を初めて入れる場合は **Integrated** を選んでください。P53を初回導入の基準版として、以降はファイル単位の差分更新を予定しています。

## P53で使える機能

- 道路、橋梁、トンネル、特殊交差点、沿道グリッド、地形、配置物の編集。
- 接触判定とCARP道路網の編集。対応する経路からMW向けデータを書き出せます。
- NFS World / World United からのMW書き出し。原本と対応する変換済み世代を指定します。
- W2C / UndercoverのBetaモジュール、MapNGのGLB取り込み、AI・CLI書き出し。操作はインストール先の `EXPORT-AUTOMATION.md` を参照してください。

変換の対応範囲は原本によって異なります。Citystate Metropolisの `.cmworld` は直接取り込めません。中に含まれる `scene.glb` は静的メッシュとして取り込めます。プレビュー版の書き出しは、分けて用意したゲーム環境で確認してください。

## Quick start

Run the **Integrated Setup** on Windows x64. Open the editor from the Start menu, create a project, or choose a supported game installed on your PC. Save edits as a `.zlworld` project. Use **Export to game** to choose the target and export pipeline.

P52 users can upgrade from **Check for Updates** on the start screen. Choose **Integrated Setup** to install the complete Beta module set. The installation includes `EXPORT-AUTOMATION.md` for Codex and command-line workflows. MapNG imports GLB meshes. For a Citystate Metropolis `.cmworld` snapshot, extract `scene.glb` to import its static geometry.

## ソースと共同開発 / Source code and contributions

アプリ本体とネイティブモジュールをこのリポジトリで公開しています。W2C / Undercover Betaのアダプターとエンジンソースも参照できます。日本語・英語のIssueやPull Requestを歓迎します。 / The app, native modules, and W2C / Undercover Beta adapter and engine sources are available here. Contributions are welcome in Japanese and English.

[開発ビルド / Build from source](docs/BUILD.md) · [貢献ガイド / Contributing](CONTRIBUTING.md) · [モジュール仕様 / Module protocol](MODULES.md)

## サポート / Support

不具合の報告には、エディタの版、原本のゲーム・エディション、操作手順、期待した結果、実際の結果を添えてください。 / Include the editor version, source game and edition, reproduction steps, and expected and actual results. [Issues](https://github.com/Zakkey250/ZL.World.Editor/issues)

ZL World Editorは非公式のファン制作ツールです。Electronic Artsとの提携はありません。ZL World Editor is a fan-made tool and is not affiliated with Electronic Arts. [利用条件 / Terms of use](LICENSE.txt)
