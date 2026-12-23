using System.Diagnostics;
using System.Reflection;
using Microsoft.Win32;

namespace ZL;

internal sealed partial class EditorWindow
{
    private const string UninstallKey =
        @"Software\Microsoft\Windows\CurrentVersion\Uninstall\{50EA4CC7-16C7-4CB4-90A0-ACE438A79E6D}_is1";

    private async Task<string?> UpdateApplication()
    {
        var repository = ReleaseLinks.Repository()
            ?? throw new InvalidDataException("アップデートの GitHub リポジトリが設定されていません。");
        var version = Assembly.GetExecutingAssembly().GetCustomAttribute<AssemblyInformationalVersionAttribute>()!.InformationalVersion;
        using var handler = new HttpClientHandler { AllowAutoRedirect = false };
        using var http = new HttpClient(handler) { Timeout = TimeSpan.FromSeconds(45) };
        var credential = new ReleaseCredential(repository);
        var result = await ReleaseUpdate.CheckWithCredential(http, repository, version,
            Environment.GetEnvironmentVariable("ZL_GITHUB_RELEASE_TOKEN"), credential.Read, PromptUpdateToken,
            credential.Save, CancellationToken.None);
        if (result is not { } checkedRelease)
            return language.Text("GitHub リリースへのアクセスには認証が必要です。");
        var (updater, candidate) = checkedRelease;
        if (candidate == null) return language.Text("インストールできる更新はありません。");

        using var uninstall = Registry.CurrentUser.OpenSubKey(UninstallKey);
        var installedPath = uninstall?.GetValue("InstallLocation") as string;
        if (string.IsNullOrWhiteSpace(installedPath) || !Path.IsPathFullyQualified(installedPath) ||
            !Path.TrimEndingDirectorySeparator(Path.GetFullPath(installedPath)).Equals(
                Path.TrimEndingDirectorySeparator(AppContext.BaseDirectory), StringComparison.OrdinalIgnoreCase))
            return language.Text("自動更新には、Windows インストーラーによるインストールが必要です。");
        if (dirty) return language.Text("変更を保存してから、もう一度アップデートを確認してください。");
        string message = language.Text("バージョン {version} をインストールして再起動しますか？")
            .Replace("{version}", candidate.Tag, StringComparison.Ordinal);
        if (MessageBox.Show(this, message, Text, MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes)
            return language.Text("アップデートをキャンセルしました。");

        string folder = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "ZLWorldEditor", "Updates");
        Directory.CreateDirectory(folder);
        string installer = Path.Combine(folder, ReleaseUpdate.InstallerName);
        string staged = Path.Combine(folder, Guid.NewGuid().ToString("N") + ".download");
        try
        {
            using var cancel = new CancellationTokenSource(TimeSpan.FromMinutes(5));
            await using (var output = new FileStream(staged, FileMode.CreateNew, FileAccess.Write, FileShare.None, 65536, true))
                await updater.Download(candidate, output, cancel.Token);
            if (dirty) return language.Text("変更を保存してから、もう一度アップデートを確認してください。");
            File.Move(staged, installer, true);
            var setup = new ProcessStartInfo(installer) { UseShellExecute = false, WorkingDirectory = folder };
            setup.ArgumentList.Add("/SILENT");
            setup.ArgumentList.Add("/NORESTART");
            setup.ArgumentList.Add("/ZLUPDATE");
            setup.ArgumentList.Add("/DIR=" + Path.TrimEndingDirectorySeparator(installedPath));
            setup.Environment.Remove("ZL_GITHUB_RELEASE_TOKEN");
            using var process = Process.Start(setup) ?? throw new IOException("更新インストーラーを起動できませんでした。");
            return null;
        }
        finally { File.Delete(staged); }
    }

    private string? PromptUpdateToken()
    {
        using var dialog = new Form
        {
            Text = "GitHub", ClientSize = new Size(490, 165), FormBorderStyle = FormBorderStyle.FixedDialog,
            StartPosition = FormStartPosition.CenterParent, MinimizeBox = false, MaximizeBox = false, ShowInTaskbar = false
        };
        var instructions = new Label
        {
            Text = language.Text("このリポジトリの Contents 読み取り権限がある GitHub トークンを入力してください。認証後は Windows 資格情報マネージャーに保存し、次回の更新確認で再利用します。"),
            Bounds = new Rectangle(15, 12, 460, 64)
        };
        var token = new TextBox { UseSystemPasswordChar = true, MaxLength = ReleaseCredential.MaxTokenLength, Bounds = new Rectangle(15, 82, 460, 26) };
        var ok = new Button { Text = "OK", DialogResult = DialogResult.OK, Bounds = new Rectangle(280, 122, 90, 28) };
        var cancel = new Button { Text = language.Text("キャンセル"), DialogResult = DialogResult.Cancel, Bounds = new Rectangle(378, 122, 97, 28) };
        dialog.Controls.AddRange([instructions, token, ok, cancel]);
        dialog.AcceptButton = ok;
        dialog.CancelButton = cancel;
        dialog.ActiveControl = token;
        return dialog.ShowDialog(this) == DialogResult.OK && !string.IsNullOrWhiteSpace(token.Text) ? token.Text.Trim() : null;
    }
}
