# GitHub 更新用トークン

通常のメインPCへの更新配布に、GitHub トークンは必須ではありません。
非公開 GitHub リポジトリからアップデートを取得する場合に使用します。

1. リポジトリを閲覧できる自分の GitHub アカウントでログインします。
2. **Settings → Developer settings → Personal access tokens → Fine-grained tokens → Generate new token** を開きます。
3. このリポジトリの所有者のアカウントでは、**Resource owner: Zakkey250**、
   **Repository access: Only select repositories → ZL.World.Editor** を選びます。
4. **Repository permissions → Contents: Read-only** を設定し、有効期限を選んで生成します。
5. エディタの起動カードから **アップデートチェック** を開き、求められたときに登録します。

GitHub 側でそのアカウントから選択できる所有者・リポジトリに限られます。
共有された一つのトークンを複数人で使う運用にはしません。
詳細は [GitHub のトークン作成手順と制約](https://docs.github.com/en/authentication/keeping-your-account-and-data-secure/managing-your-personal-access-tokens) を参照してください。

認証が成功したトークンは、Windows 資格情報マネージャーにリポジトリ別で保存します。
同じPC・Windowsユーザーの次回の更新チェックで自動的に再利用します。
再入力が必要なのは、未登録、失効、期限切れ、権限変更などで認証できない場合です。
トークンはプロジェクト、モジュール、配布ZIPには保存しません。
