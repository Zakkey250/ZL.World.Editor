# Windows 開発ビルド / Development build

## 必要なもの / Prerequisites

Windows x64、.NET 8 SDK、Visual Studio 2022 または Build Tools の **Desktop development with C++** と Windows SDK、Microsoft Edge WebView2 Runtime。道路ビルダーは MSVC を使い、エディタのビルド時にコンパイルされます。 / Build on Windows x64 with the .NET 8 SDK, Visual Studio 2022 or Build Tools with the **Desktop development with C++** workload and Windows SDK, and the WebView2 Runtime. The editor build compiles the native road builder with MSVC.

リポジトリのルートで実行します。 / From the repository root:

```powershell
dotnet publish app/ZLWorldEditor.csproj -c Release -r win-x64 --self-contained true -o out/editor
& './out/editor/ZL World Editor.exe'
```

初回は **新規作成** でエディタを起動できます。ゲームを使う場合は **ゲームフォルダから開く** で登録します。 / Create a blank project to check the build, or register a local installation through **Open Game Folder**.

## ソースの構成 / Source layout

| Path | Purpose |
| --- | --- |
| `app/` | Windows host, UI, translations, Blender bridge / Windowsホスト・UI・翻訳・Blender連携 |
| `core/`, `app/Formats/` | World formats, extraction, export and project data |
| `module/` | Native module host, descriptors and compatibility adapters |
| `module/distribution/converter/W2CtoMW/_engine/` | Beta adapter and preserved W2CtoMW engine sources |
| `loader/` | MW and UG2 export and runtime integration sources |
| `road-builder/` | Native road builder and its upstream notices |
| `tests/`, `packaging/` | Tests, Windows build scripts and export documentation |

## モジュールと配布物 / Modules and releases

ネイティブの抽出・変換モジュールはエディタのビルドと一緒に作られます。ゲームや世代によって、書き出し時にローカルの原本、基底、外部ツールが必要です。[モジュール仕様](../MODULES.md)と[書き出しガイド](../packaging/EXPORT-AUTOMATION.md)を参照してください。

The native extraction/conversion host builds with the editor. Export pipelines may require local game originals, a matching base or conversion generation, and helper tools. See the [module protocol](../MODULES.md) and [export automation guide](../packaging/EXPORT-AUTOMATION.md).

W2C / Undercover Beta 0.1.0 の接続コードとエンジンソースは公開しています。Beta を実行するには、対応する配布版の共有ランタイムと依存ファイルをローカルに用意してください。ゲーム原本、生成済みワールド、資源パックや実行ファイルは Git に含めません。 / The Beta adapter and preserved engine sources are included. Running the original Beta modules requires a matching local distribution runtime and its dependencies. Git excludes game originals, generated worlds, resource packs and prebuilt executables.

- [W2C / Undercover Beta module layout](../module/distribution/README.md)
- [W2CtoMW engine build instructions](../module/distribution/converter/W2CtoMW/_engine/source/BUILD.md)
- [Windows installer and delta builds](../packaging/RELEASE-BUILD.md)

The Beta adapter uses the pinned `UndercoverEffectId.cs` from NFS-ModTools. Supply the matching file locally under the adapter's `support` directory, or use the installed Beta runtime. The pinned revision and SHA-256 are recorded in the [SourceWorld dependency lock](../module/distribution/converter/W2CtoMW/_engine/source/tools/sourceworld.lock.json).
