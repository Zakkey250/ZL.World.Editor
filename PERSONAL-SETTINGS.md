# 個人設定とモデル分類

個人設定は Windows の「ドキュメント」内の `ZL World Editor` に保存します。
起動メニューの「個人設定フォルダを開く」で開けます。

- `games.json`: 登録したゲームの参照先。
- `language.json` / `ui-settings.json`: 言語、表示、スナップなどの設定。
- `classification-database.json`: ゲーム系列と完全一致するモデル名ごとの分類。
- `Assets/`: 自作の GLB・glTF・OBJ と、そのモデルが参照する素材。

旧 AppData の設定は、移行先に同名ファイルがない場合だけコピーします。
旧ファイル、プロジェクト、Windows資格情報マネージャーの更新トークンを削除しません。

モデルを一つ選択し、選択編集パネルの「分類」を開きます。
現在の種類にチェックが付き、変更は全ゲームの同名モデルに反映します。
分類DBの `Game: "*"` はゲーム共通の資料です。旧ゲーム別記録は、分類が一致する名前を他ゲームでも参照します。過去の分類が競合する名前はゲーム別の指定を保持します。
同梱基本データは8,196件です。手動修正に基づく共通ルールは、複数の修正が一致した系統の `DEINST` 配置派生とLOD違いにも適用します。World原本の物理登録に基づく固定物補正は、照合済みのWorldモデル名に限定します。無関係な壁・道路へ曖昧な名前一致で広げません。個人指定は基本データより優先されます。
開発者へ提供された分類修正は本体の埋め込み基本データへ反映します。個人分類ファイルを削除しても、更新済み本体に収録した修正は残ります。

レイヤースイッチは「表示 → 点滅 → 非表示」の順に切り替わります。点滅はパープルのハイライトで1秒周期（表示0.5秒・消灯0.5秒）です。点滅は表示検査専用で、プロジェクトや書き出し材質には保存しません。
タスクバー右側の家アイコンから起動メニューを開けます。開いているプロジェクトは保持します。
複数モデルをまとめた選択では分類を変更できません。
「オブジェクト・グループ」の選択単位に「単一モデル」があります。クリックした配置個体の複数材質・描画メッシュをまとめて選択し、同名の別個体は含めません。原本モデルを識別できない面を材質全体の選択へ置き換えず、別の面の選択を案内します。
分類を変更すると、読み込み済みのモデルから同じ名前系列の類似候補を検出します。候補がある場合は中央のカードでサムネイル・モデル名を確認し、チェックした候補にだけ追加適用できます。「選択したモデルだけに適用」や「キャンセル」も選べます。異なる名前のモデルには確認なしで新しい分類を適用しません。
小道具・可動物は配置個体ごとに選択します。分類変更時にはグループの該当モデルだけを外し、他のメンバーは保持します。
面編集済みの旧プロジェクトでは元の面番号・バッチ識別子を維持し、分類表示と個体選択を補正します。

分類はプロジェクトと個人分類データベースに保存します。
Undo/Redo はプロジェクトの分類とグループを戻し、個人データベースの基準設定は保持します。
「自動判定に戻す」でそのモデルの個人分類を解除できます。

分類修正はエディターの表示・選択補助として扱います。分類から接触判定を作成したり、可動物の割り当てを変更したりしません。ゲームへの書き出しは、原本の接触・物理登録と明示的に編集した接触判定を使用します。

`Assets` 内の glTF・OBJ は関連するバッファ、材質、画像を同じフォルダまたはその下へ配置してください。
アセット一覧の「個人アセット」から取り込むと、モデルと素材をプロジェクトへ保存します。

## English

Settings live in `Documents/ZL World Editor`. Open this folder from the start menu.
Existing settings migrate without overwriting an existing destination. Projects and update credentials are preserved.

Select one model and open **Classification** in the selection inspector. The checked type applies to same-name models across games (`Game: "*"`). Unambiguous legacy records are shared; conflicting game-specific records remain scoped until changed. Personal choices override the bundled developer baseline of named corrections, including matching DEINST and LOD variants.
Layer switches cycle Visible → Blink → Hidden. Purple inspection highlighting has a one-second period (0.5 s on, 0.5 s off), without changing exported materials. The taskbar home button opens the start menu while retaining the current project.
Movable props are picked as separate placed instances; reclassification detaches only affected group members.
Choose **Single model** in the selection-unit list to select one placed model across material batches without including same-name neighbors. Unidentified source faces do not fall back to selecting a whole material batch. When classification changes, related names among loaded models can be reviewed in a centered thumbnail dialog; only checked candidates are additionally updated. Cancel leaves classification unchanged.
Project undo/redo restores project classifications and groups, while the personal classification database remains the baseline.

Put custom GLB, glTF or OBJ assets and their dependencies in `Assets`, then import them from **Personal assets**.
Imported assets are embedded in saved projects. Classification is an editor display and selection aid; it never generates or modifies game collision or physics.
Game conversion uses original collision and movable-object records and explicit contact edits, independently of display classification.

Developer-supplied classification corrections are embedded in the application baseline. Deleting the personal classification file does not remove corrections already incorporated into the installed update.

Worldでは原本の可動物生成レコードと配置を照合し、物理接続を確認できない区画を自動的に固定物とみなしません。World と WorldUnited では原本の物理スポナーと照合できた配置を小物として扱います。可動性を確認できない柵・ガードレールには通常の分類を使います。既存の変換済みデータには、原本照合で収録したWorld用ルールを適用します。
