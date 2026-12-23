# ZL World Editor のプラグイン

プロジェクトの検査やレポート出力などの自作ツールを、エディタから起動できます。原本の抽出やゲーム別の変換を行う場合は、[抽出・変換モジュール](MODULES.md)の仕組みを使います。

## 配置と実行

起動画面の **プラグイン → プラグインフォルダーを開く** を選び、UTF-8 JSON の `.zlplugin` と Windows 用の実行ファイルを配置します。ツールごとにサブフォルダーを作れます。同じ場所にエディタを更新・再インストールした場合も、そのまま利用できます。

```text
ZL World Editor.exe
plugins/
  report/
    report.zlplugin
    report.exe
```

配置したら **再読み込み** を押し、ツールを選んで **プラグインを実行…** を押します。必要に応じて保存済みの `.zlworld` を選択し、出力先の親フォルダーを選びます。編集中の変更を使う場合は先にプロジェクトを保存してください。

## 記述ファイル

**`report.zlplugin`**

```json
{
  "schema": 1,
  "id": "report",
  "name": "Project report",
  "executable": "report.exe",
  "requiresProject": true
}
```

- `id` は拡張子を除いたファイル名と一致させます。英小文字か数字で始め、残りにハイフンとアンダースコアも使えます。ID はプラグイン全体で一意にしてください。
- `name` はエディタに表示する名前です。`executable` には記述ファイルの同じフォルダーかその配下にある EXE を相対パスで指定します。プラグインと EXE は実体を配置してください。
- `requiresProject` の既定値は `true` です。プロジェクトの選択を省くツールでは `false` を指定します。

## 実行時の引数と出力

| ツール | エディタが渡す引数 |
| --- | --- |
| 保存済みプロジェクトを使うツール | `--project <.zlworld ファイル> --output <空の作業フォルダー>` |
| プロジェクトを使わないツール | `--output <空の作業フォルダー>` |

渡されるパスは絶対パスです。作業ディレクトリは EXE が入っているフォルダーです。選択したプロジェクトは読み取り専用で開いてください。出力を `--output` に書き込み、成功時は終了コード 0 を返します。エディタは成果物が空でないことを確認して作業フォルダーを最終名に移動し、結果のパスを表示します。成果物内の参照には相対パスを使ってください。失敗時に作業フォルダーにデータがあれば、そのパスを表示します。

エディタは利用者が選んだプラグインを、同じ Windows ユーザーの権限で起動します。信頼できるプラグインだけを配置してください。

## English quick start

Open **Plugins → Open plugins folder** from the start screen. Place a UTF-8 JSON `.zlplugin` descriptor and Windows executable next to each other under `plugins`. Select **Reload**, choose the plugin, and select **Run plugin…**. For tools that use a project, select a saved `.zlworld` file before choosing the output parent folder.

The plugin receives absolute paths and runs with its executable directory as the working directory. Read the project with shared read access, write at least one output under `--output`, and return exit code 0 on success. Use relative references inside the output. Set `requiresProject` to `false` for utilities that only need an output location.
