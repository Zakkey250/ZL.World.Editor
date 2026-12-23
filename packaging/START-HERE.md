# ZL World Editor

初回は **ZL-World-Editor-P53-Integrated-Setup-win-x64.exe** を実行し、スタートメニューから **ZL World Editor** を開きます。ポータブル版を使う場合は、展開先の **ZL World Editor.exe** と同じ階層のフォルダーを一緒に置いてください。3D ビューは Microsoft Edge WebView2 Runtime と WebGL 2 を使用します。

起動画面から新規作成、プロジェクトの再開、ゲームの読み込みができます。ゲームは自分のインストール先を選択します。ゲームファイルは ZIP に含まれていません。編集結果は .zlworld に保存されます。プロジェクトを開き直すときは参照先のゲームファイルも必要です。

- NFS World United では、ランチャーの .data 内に差し替えファイルがある場合、対応するベースゲームと同じフォルダー構成を保ってください。
- Hot Pursuit Remastered はゲームフォルダー、SEACREST フォルダー、または設定画面から PVS.BNDL を選択します。ワールドの読み込みと配置、編集プロジェクトの保存に対応します。
- Most Wanted (2012) はゲームフォルダー、HAWAII フォルダー、または設定画面から PVS.BNDL を選択します。Fairhaven の読み込みとワールドアセンブリ配置に対応します。
- Seacrest と Fairhaven の既設接触面と道路網は、接触判定と CARP から確認できます。移植用の接触・道路データは「ゲームに書き出し」の変換欄から ZIP に出力できます。
- 起動カードと設定画面の言語設定から、日本語と英語を選択できます。
- インストーラーには MW・UG2 の書き出しツールと Python を同梱しています。MW (2005) は W2CtoMW の対応世代、UG2 は PC 版 Bayview と ASI Loader に導入します。Blender 連携を利用するときは Blender を別途用意してください。
- インストール版の「アップデートチェック」から GitHub リリースを取得できます。非公開リポジトリの Contents 読み取り権限がある GitHub トークンを一度入力すると、認証後に Windows 資格情報マネージャーへ保存して次回から再利用します。
- 統合セットアップには Beta 0.1.0 の W2C・Undercover モジュールを同梱しています。P52 のアップデートチェック用セットアップは、対応する W2C Beta を導入済みの場合に修復ファイルを適用します。対応する原本・基底は各モジュールの要件に従って用意してください。
- 自作の抽出器・変換器は、EXE の隣にある `module/unpacker` と `module/converter` に配置します。起動カードの **抽出・変換モジュール** から読み込み、実行できます。[モジュールの作り方](MODULES.md)
- 自作の汎用ツールは、EXE の隣にある `plugins` に配置します。起動カードの **プラグイン** から読み込み、実行できます。[プラグインの作り方](PLUGINS.md)

Codex などから実行する手順と、KANTO の計画作成は [AI・CLI 書き出しガイド](EXPORT-AUTOMATION.md) を参照してください。

## Windows x64

For a first installation, run **ZL-World-Editor-P53-Integrated-Setup-win-x64.exe** and open **ZL World Editor** from the Start menu. The installer includes the .NET runtime and the MW and UG2 export tools. Setup installs Microsoft Edge WebView2 Runtime if needed. Open a game you have installed locally, or create a blank project. Keep the referenced game files where they were when reopening a saved project. Use **Check for Updates** to download and install a compatible release.

Switch between Japanese and English using **Language** on the start screen or in Settings. Open a Hot Pursuit Remastered or Most Wanted (2012) installation to load Seacrest or Fairhaven. Both worlds are available as assembly sources with their native collision and road network. **Export to game → Convert collision and road network** creates a transfer ZIP.

Place custom modules in `module/unpacker` and `module/converter` next to the editor executable. Open **Extraction & Conversion Modules** from the start screen to discover and run them. [Module author guide](MODULES.md)

The integrated setup includes the Beta 0.1.0 W2C and Undercover modules. The P52 update applies repair files when a matching W2C Beta is already installed. Supply the source and base files listed in the module requirements.

Place custom editor tools in `plugins` next to the editor executable. Open **Plugins** from the start screen to discover and run them. [Plugin author guide](PLUGINS.md)

For Codex and command-line export, see the [export automation guide](EXPORT-AUTOMATION.md).
