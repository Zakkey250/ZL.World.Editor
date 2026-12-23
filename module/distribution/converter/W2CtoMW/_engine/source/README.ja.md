# W2CtoMW β 0.1.0

W2C 2.0.0のワールドを、Need for Speed Most Wanted（2005）向けにローカルで変換するWindows用コンバーターです。World Unitedは変換時に追加できます。

1. ZIPを展開し、`W2C-to-MW-Converter.exe` を開きます。
2. W2C 2.0.0の展開フォルダーとMost Wantedの導入先を指定します。Reduxなどの変更済み導入先では純正MWの参照元も指定します。
3. Unitedを追加する場合は、互換性のあるクライアント、MODのダウンロード先、または展開済み原本を指定します。
4. ゲームフォルダー外の新しい出力先を選び、照合結果を確認して変換します。変換後に生成されたパックを導入できます。

両構成ともサンフアンとトライシティベイへ走行できます。Unitedを追加すると、追加スタジアムとロックポート〜パルモント間の2ルートが開通し、サンフアンがゲーム内地図に表示されます。

CarbonとUndercoverの変換済み資源は `Resources` の個別パックに収録しています。W2CMWAtmosphereを有効にする場合はSunSetとTexWizardが必要です。無効の場合も追加機能として出力されます。導入先の準備状況と対応バイナリはコンバーターの画面で確認できます。

ゲームへの配置を取り消す場合は、ゲームを終了して導入先の `W2CMWPublic/W2CMW-Rollback.exe` を実行します。生成したワールドはローカル利用用です。

[クレジットと配布条件](public-converter/CREDITS.md)

[日本語パッチノート](CHANGELOG-0.1.0-BETA-JA.md) · [English patch notes](CHANGELOG-0.1.0-BETA-EN.md)

## English

W2CtoMW converts a local copy of W2C 2.0.0 for Need for Speed Most Wanted (2005). Extract the ZIP, run `W2C-to-MW-Converter.exe`, and select your W2C originals and Most Wanted installation. A modified target such as Redux may also require an unmodified Most Wanted reference. Select compatible World United originals if you enable World United. Review the checks, generate the package outside the game directory, and then install it.

The binary release includes separate converted Carbon and Undercover packs. For W2CMWAtmosphere, install SunSet and TexWizard before enabling it. To undo a converter-managed installation, close the game and run `W2CMWPublic/W2CMW-Rollback.exe` in the target game folder. Generated content is for local use.

This free fan-made mod is unaffiliated with Electronic Arts. [Credits and distribution terms](public-converter/CREDITS.md)
