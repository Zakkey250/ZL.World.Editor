using System.Diagnostics;
using System.Text;
using System.Text.Json;

namespace ZL;

internal sealed partial class WorldModules
{
    private async Task<JsonElement> ExportRc7(Module module, JsonElement input, string original,
        string destination, CancellationToken cancellation)
    {
        var request = input.GetProperty("request").Deserialize<GameExportRequest>(
            new JsonSerializerOptions { PropertyNameCaseInsensitive = true })!;
        WorldToMwExport.RequireUneditedSource(request);
        original = Path.GetFullPath(original);
        string sourceFolder = Path.GetDirectoryName(original)!;
        string quality = Path.GetFileName(sourceFolder).ToUpperInvariant() switch
        {
            "STREAML5RA_NORMAL" => "NORMAL",
            "STREAML5RA_WORLD" => "WORLD",
            "STREAML5RA_X360" => "X360",
            _ => throw new InvalidDataException("W2C 2.0.0 の品質別フォルダーにある L5RA.BUN を選択してください。")
        };
        if (!File.Exists(original) || !Path.GetFileName(original).Equals("L5RA.BUN", StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("W2C 2.0.0 の L5RA.BUN を選択してください。");
        string w2c = Path.GetDirectoryName(sourceFolder)!;
        string layout = Path.GetFullPath(input.GetProperty("targetBase").GetString()!);
        if (!File.Exists(layout) || !GameLibrary.Get("mw").Matches(layout))
            throw new InvalidDataException("Most Wanted の TRACKS/L2RA.BUN を確認してください。");
        string mw = Path.GetDirectoryName(Path.GetDirectoryName(layout)!)!;

        var options = input.GetProperty("rc7");
        var references = options.GetProperty("references").Deserialize<Dictionary<string, string>>();
        var verified = await ValidateReferences(module, references, cancellation, "w2c").ConfigureAwait(false);
        var paths = verified.ToDictionary(reference => reference.Id, reference => reference.Path);
        string engine = paths["rc7-engine"];
        destination = Path.GetFullPath(destination);
        string parent = ResolvedDirectory(Path.GetDirectoryName(destination)!);
        destination = Path.Combine(parent, Path.GetFileName(destination));
        string receipt = destination + ".zlmodule-references.json";
        if (!Directory.Exists(parent) || File.Exists(destination) || Directory.Exists(destination) || File.Exists(receipt))
            throw new InvalidDataException("既存のフォルダー内に新しい出力先を指定してください。");
        foreach (string originalRoot in paths.Values.Append(w2c).Append(mw).Append(Root).Append(PluginsRoot))
        {
            string relative = Path.GetRelativePath(ResolvedDirectory(originalRoot), destination);
            if (!Path.IsPathRooted(relative) && relative != ".." && !relative.StartsWith("..\\", StringComparison.Ordinal))
                throw new InvalidDataException("原本、移植先、追加参照元、モジュールとは別の場所に出力してください。");
        }

        var start = new ProcessStartInfo(Path.Combine(engine, "_internal", "camera-decoder", "python.exe"))
        {
            WorkingDirectory = engine, UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardOutput = true, RedirectStandardError = true,
            StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8
        };
        foreach (string argument in new[] { "-I", "-B", "-X", "utf8",
            Path.Combine(Root, "converter", WorldToMwExport.ModuleId, "rc7-r33.py"),
            "--engine", engine, "--w2c", w2c, "--mw", mw, "--output", destination, "--quality", quality })
            start.ArgumentList.Add(argument);
        AddReference("mw-reference", "--mw-reference");
        AddReference("carbon-pack", "--carbon-pack", "Resources/Carbon.w2pack");
        AddReference("undercover-pack", "--undercover-pack", "Resources/Undercover.w2pack");
        AddReference("world-united", "--united");
        if (options.TryGetProperty("atmosphere", out var atmosphere) && atmosphere.GetBoolean())
            start.ArgumentList.Add("--atmosphere");
        await Execute(start, cancellation).ConfigureAwait(false);
        CheckOutput(destination);
        using var package = ReadJson(Path.Combine(destination, "package.json"), 8 << 20);
        await WriteReferenceReceipt(destination, module, verified, cancellation, "w2c", receipt).ConfigureAwait(false);
        return JsonSerializer.SerializeToElement(new { path = destination, id = module.Id, sourceGame = "w2c", targetGame = "mw",
            engine = "W2CtoMW RC7 r33", referenceReceipt = receipt, package = package.RootElement });

        void AddReference(string id, string option, string? file = null)
        {
            if (!paths.TryGetValue(id, out string? folder)) return;
            start.ArgumentList.Add(option);
            start.ArgumentList.Add(file == null ? folder : Path.Combine(folder, file));
        }
    }
}
