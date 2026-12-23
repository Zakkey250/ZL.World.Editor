using System.Diagnostics;
using System.Text.Json;

namespace ZL;

internal sealed partial class EditorWindow
{
    private readonly WorldModules worldModules = new(Path.Combine(AppContext.BaseDirectory, "module"));
    private CancellationTokenSource? moduleCancellation;

    private bool CancelWorldModule()
    {
        if (moduleCancellation == null) return false;
        moduleCancellation.Cancel();
        return true;
    }

    private bool OpenExtensionsFolder(bool plugins)
    {
        string root = plugins ? worldModules.PluginsRoot : worldModules.Root;
        Directory.CreateDirectory(root);
        if (!plugins)
            foreach (string folder in new[] { "unpacker", "converter" })
                Directory.CreateDirectory(Path.Combine(root, folder));
        using var explorer = Process.Start(new ProcessStartInfo(root) { UseShellExecute = true });
        return true;
    }

    private async Task<object?> RunWorldModule(JsonElement request, bool plugin = false)
    {
        string kind = plugin ? "plugin" : request.GetProperty("kind").GetString() ?? "";
        if (!plugin && kind is not ("unpacker" or "converter"))
            throw new InvalidDataException("モジュールの種類を確認してください。");
        string id = request.GetProperty("id").GetString() ?? "";
        var module = await Task.Run(() => worldModules.Find(kind, id));
        if (kind == "converter" && id == WorldToMwExport.ModuleId)
            return await RunRc7Original(module);
        var source = plugin ? (module.RequiresProject ? SelectOpen("ZL World Editor|*.zlworld") : null)
            : SelectDirectory(kind == "unpacker" ? "抽出する原本のフォルダー" : "変換する抽出結果のフォルダー");
        if (source == null && (!plugin || module.RequiresProject)) return null;
        var target = module.RequiresTarget ? SelectDirectory("移植先ゲームのフォルダー") : null;
        if (module.RequiresTarget && target == null) return null;
        string? project = null;
        if (id == HprToMwExport.ModuleId && target != null &&
            File.Exists(Path.Combine(target, "W2CMWPublic", "installation.json")))
        {
            project = SelectOpen("Seacrest の配置を保存したプロジェクト|*.zlworld");
            if (project == null) return null;
        }
        var references = new Dictionary<string, string>();
        string? sourceVariant = WorldModules.SourceVariant(module, source);
        foreach (var requirement in WorldModules.ApplicableRequirements(module, sourceVariant))
        {
            string title = language.Text(requirement.Required ? "必須の追加参照元" : "任意の追加参照元（キャンセルで省略）");
            string? path = SelectDirectory(title + ": " + requirement.Name + " — " + requirement.Purpose);
            if (path == null && requirement.Required) return null;
            if (path != null) references.Add(requirement.Id, path);
        }
        var output = SelectDirectory("出力先の親フォルダー");
        if (output == null) return null;

        using var cancellation = new CancellationTokenSource();
        moduleCancellation = cancellation;
        try { return await Task.Run(() => worldModules.Run(module, source, target, output, cancellation.Token, references, project)); }
        catch (OperationCanceledException) when (cancellation.IsCancellationRequested) { return null; }
        finally { moduleCancellation = null; }
    }

    private async Task<object?> RunRc7Original(WorldModules.Module module)
    {
        var source = SelectOpen("W2C 2.0.0 MOD (NORMAL / WORLD / X360)|L5RA.BUN");
        if (source == null) return null;
        var target = SelectOpen("Most Wanted (2005) TRACKS|L2RA.BUN");
        if (target == null) return null;
        var references = new Dictionary<string, string>();
        foreach (var requirement in WorldModules.ApplicableRequirements(module, "w2c"))
        {
            string title = language.Text(requirement.Required ? "必須の追加参照元" : "任意の追加参照元（キャンセルで省略）");
            string? path = SelectDirectory(title + ": " + requirement.Name);
            if (path == null && requirement.Required) return null;
            if (path != null) references.Add(requirement.Id, path);
        }
        bool atmosphere = MessageBox.Show(this, language.Text("W2CMWAtmosphere を有効にしますか？"),
            Text, MessageBoxButtons.YesNo) == DialogResult.Yes;
        var parent = SelectDirectory("出力先の親フォルダー");
        if (parent == null) return null;
        string destination = Path.Combine(parent, $"world-to-mw-{DateTime.Now:yyyyMMdd-HHmmss}-{Guid.NewGuid():N}");
        string payload = JsonSerializer.Serialize(new { targetBase = target, games = new Dictionary<string, string> { ["w2c"] = source },
            request = new GameExportRequest(null, [], Mode: "world-to-mw"), rc7 = new { references, atmosphere } });
        using var cancellation = new CancellationTokenSource();
        moduleCancellation = cancellation;
        try { return await Task.Run(() => worldModules.ExportProject(module, payload, destination, cancellation.Token)); }
        catch (OperationCanceledException) when (cancellation.IsCancellationRequested) { return null; }
        finally { moduleCancellation = null; }
    }
}
