using System.Diagnostics;
using System.Text;
using System.Text.Json;

namespace ZL;

internal sealed partial class WorldModules
{
    internal sealed record Module(string Kind, string Id, string Name, string? SourceGame, string? TargetGame,
        string? Format, bool RequiresTarget, string Executable, bool RequiresProject = false, string Requirements = "[]", bool Managed = false, bool ProjectExport = false);
    private sealed record Issue(string File, string Message);

    private static readonly string[] Kinds = ["unpacker", "converter"];
    private static readonly string[] PluginKind = ["plugin"];
    private static readonly UTF8Encoding Utf8 = new(false, true);
    internal string Root { get; }
    internal string PluginsRoot { get; }

    internal WorldModules(string root)
    {
        Root = Path.GetFullPath(root);
        PluginsRoot = Path.Combine(Path.GetDirectoryName(Root)!, "plugins");
    }

    internal object List(Func<string, string>? translate = null)
    {
        var (modules, issues) = Discover();
        object Describe(Module module) => new
        {
            id = module.Id, name = module.Name, sourceGame = module.SourceGame, targetGame = module.TargetGame,
            format = module.Format, requiresTarget = module.RequiresTarget,projectExport=module.ProjectExport,
            requirements = Requirements(module).Select(requirement => new
            { id = requirement.Id, name = requirement.Name, required = requirement.Required,
                purpose = requirement.Purpose, sourceVariants = requirement.SourceVariants, alternatives = requirement.Alternatives.Select(alternative => new
                { id = alternative.Id, name = alternative.Name, kind = alternative.Kind }) })
        };
        return new
        {
            root = Root,
            unpackers = modules.Where(module => module.Kind == "unpacker").Select(Describe).ToArray(),
            converters = modules.Where(module => module.Kind == "converter").Select(Describe).ToArray(),
            issues = issues.Select(issue => new { file = issue.File, message = translate?.Invoke(issue.Message) ?? issue.Message }).ToArray()
        };
    }

    internal object ListPlugins(Func<string, string>? translate = null)
    {
        var (plugins, issues) = Discover(plugins: true);
        return new
        {
            root = PluginsRoot,
            plugins = plugins.Select(plugin => new { id = plugin.Id, name = plugin.Name, requiresProject = plugin.RequiresProject }).ToArray(),
            issues = issues.Select(issue => new { file = issue.File, message = translate?.Invoke(issue.Message) ?? issue.Message }).ToArray()
        };
    }

    internal Module Find(string kind, string id) => Discover(plugins: kind == "plugin").Modules.SingleOrDefault(m => m.Kind == kind && m.Id == id)
        ?? throw new InvalidDataException($"モジュール {id} が見つかりません。一覧を更新してください。");

    private (Module[] Modules, List<Issue> Issues) Discover(bool plugins = false)
    {
        var modules = new List<(Module Module, string File)>();
        var issues = new List<Issue>();
        string root = plugins ? PluginsRoot : Root;
        if (!Directory.Exists(root)) return ([], issues);
        if (IsLink(root))
        {
            issues.Add(new(Path.GetFileName(root), "リンク先のモジュールフォルダーは読み込めません。"));
            return ([], issues);
        }
        foreach (string kind in plugins ? PluginKind : Kinds)
        {
            string directory = plugins ? root : Path.Combine(root, kind);
            if (!Directory.Exists(directory)) continue;
            if (IsLink(directory))
            {
                issues.Add(new(kind, "リンク先のモジュールフォルダーは読み込めません。"));
                continue;
            }
            var options = new EnumerationOptions
            {
                RecurseSubdirectories = true, IgnoreInaccessible = false,
                AttributesToSkip = FileAttributes.ReparsePoint
            };
            try
            {
                string extension = kind switch { "unpacker" => ".unp", "converter" => ".cnv", _ => ".zlplugin" };
                foreach (string file in Directory.EnumerateFiles(directory, "*", options)
                             .Where(file => Path.GetExtension(file).Equals(extension, StringComparison.OrdinalIgnoreCase))
                             .Order(StringComparer.OrdinalIgnoreCase))
                {
                    try { modules.Add((ReadModule(kind, file), file)); }
                    catch (Exception ex) when (ex is IOException or JsonException or UnauthorizedAccessException or
                        ArgumentException or DecoderFallbackException or InvalidOperationException or InvalidDataException)
                    { issues.Add(new(Path.GetRelativePath(root, file), ex.Message)); }
                }
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            { issues.Add(new(kind, ex.Message)); }
        }
        var available = new List<Module>();
        foreach (var group in modules.GroupBy(row => (row.Module.Kind, row.Module.Id)))
        {
            if (group.Count() == 1) available.Add(group.Single().Module);
            else foreach (var row in group)
                issues.Add(new(Path.GetRelativePath(root, row.File), $"モジュール ID {row.Module.Id} が重複しています。"));
        }
        return ([..available], issues);
    }

    private Module ReadModule(string kind, string file)
    {
        using var document = ReadJson(file, 64 << 10);
        var json = document.RootElement;
        CheckSchema(json);
        var id = ReadId(json, "id");
        if (!id.Equals(Path.GetFileNameWithoutExtension(file), StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("モジュール ID とファイル名を一致させてください。");
        var name = ReadString(json, "name");
        bool plugin = kind == "plugin";
        var source = plugin ? null : ReadId(json, "sourceGame");
        var format = plugin ? null : ReadFormat(json);
        var target = kind == "converter" ? ReadId(json, "targetGame") : null;
        bool requiresTarget = kind == "converter" && json.TryGetProperty("requiresTarget", out var need) && need.GetBoolean();
        bool requiresProject = plugin && (!json.TryGetProperty("requiresProject", out var project) || project.GetBoolean());
        bool managed=json.TryGetProperty("managedAssembly",out _);
        bool projectExport=kind=="converter"&&json.TryGetProperty("projectExport",out var export)&&export.GetBoolean();
        var relative = ReadString(json, managed?"managedAssembly":"executable", 512);
        var parts = RelativeParts(relative);
        if (!Path.GetExtension(parts[^1]).Equals(managed?".dll":".exe", StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("モジュールの実行ファイルには .exe を指定してください。");
        string executable = managed ? Root : Path.GetDirectoryName(file)!;
        foreach (string part in parts)
        {
            executable = Path.Combine(executable, part);
            if (IsLink(executable)) throw new InvalidDataException("モジュールの実行ファイルにリンクを使用できません。");
        }
        if (!File.Exists(executable)) throw new FileNotFoundException("モジュールの実行ファイルが見つかりません。", relative);
        string requirements = json.TryGetProperty("requirements", out var dependencies) ? dependencies.GetRawText() : "[]";
        ParseRequirements(requirements);
        if (kind != "converter" && ParseRequirements(requirements).Any(requirement => requirement.SourceVariants.Length != 0))
            throw new InvalidDataException("原本別の追加参照要件には変換用の sourceVariant が必要です。");
        return new(kind, id, name, source, target, format, requiresTarget, executable, requiresProject, requirements,managed,projectExport);
    }

    private static JsonDocument ReadJson(string file, int max)
    {
        var bytes = Files.ReadFile(file, max);
        int offset = bytes.AsSpan().StartsWith(Encoding.UTF8.GetPreamble()) ? 3 : 0;
        return JsonDocument.Parse(Utf8.GetString(bytes, offset, bytes.Length - offset), new JsonDocumentOptions { MaxDepth = 16 });
    }

    private static void CheckSchema(JsonElement json)
    {
        if (json.ValueKind != JsonValueKind.Object || !json.TryGetProperty("schema", out var schema) ||
            schema.ValueKind != JsonValueKind.Number || !schema.TryGetInt32(out int version) || version != 1)
            throw new InvalidDataException("モジュール形式の schema は 1 を指定してください。");
    }

    private static string ReadString(JsonElement json, string property, int max = 128)
    {
        if (!json.TryGetProperty(property, out var value) || value.ValueKind != JsonValueKind.String ||
            value.GetString() is not { } text || string.IsNullOrWhiteSpace(text) || text.Length > max || text.Any(char.IsControl))
            throw new InvalidDataException($"モジュールの {property} を確認してください。");
        return text;
    }

    private static string ReadId(JsonElement json, string property)
    {
        var value = ReadString(json, property, 64);
        if (!char.IsAsciiLetterOrDigit(value[0]) || value.Any(c => c is not (>= 'a' and <= 'z' or >= '0' and <= '9' or '-' or '_')))
            throw new InvalidDataException($"モジュールの {property} に使用できる文字は英小文字、数字、ハイフン、アンダースコアです。");
        return value;
    }

    private static string ReadFormat(JsonElement json)
    {
        string format = ReadString(json, "format");
        if (format.Any(c => !char.IsAsciiLetterOrDigit(c) && c is not ('.' or '-' or '_' or '@')))
            throw new InvalidDataException("モジュールの format を確認してください。");
        return format;
    }

    private static string[] RelativeParts(string path)
    {
        var parts = path.Split(['/', '\\']);
        if (parts.Any(part => part.Length == 0 || part.EndsWith('.') || part.EndsWith(' ') ||
            part.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0))
            throw new InvalidDataException("モジュール内の相対パスを指定してください。");
        return parts;
    }

    private static bool IsLink(string path)
    {
        try { return File.GetAttributes(path).HasFlag(FileAttributes.ReparsePoint); }
        catch (Exception ex) when (ex is FileNotFoundException or DirectoryNotFoundException) { return false; }
    }

    private static string ResolvedDirectory(string path)
    {
        string root = Path.GetPathRoot(path)!;
        var current = new DirectoryInfo(root);
        foreach (string segment in path[root.Length..].Split(['/', '\\'], StringSplitOptions.RemoveEmptyEntries))
        {
            current = new DirectoryInfo(Path.Combine(current.FullName, segment));
            if (IsLink(current.FullName) && current.ResolveLinkTarget(returnFinalTarget: true) is { } resolved)
                current = new DirectoryInfo(resolved.FullName);
        }
        return current.FullName;
    }

    private static void ValidateWorld(Module module, string directory)
    {
        string file = Path.Combine(directory, "world.json");
        if (IsLink(file)) throw new InvalidDataException("world.json にリンクを使用できません。");
        using var document = ReadJson(file, 8 << 20);
        var json = document.RootElement;
        CheckSchema(json);
        if (module.SourceGame!="any"&&ReadId(json, "sourceGame") != module.SourceGame || ReadFormat(json) != module.Format)
            throw new InvalidDataException("抽出結果の原本または形式が変換器と一致しません。");
        foreach (string field in new[] { "extractorVersion", "coordinateSystem", "units" }) ReadString(json, field);
        if (!json.TryGetProperty("sourceHashes", out var hashes) || hashes.ValueKind != JsonValueKind.Object ||
            !hashes.EnumerateObject().Any() || !json.TryGetProperty("missing", out var missing) ||
            missing.ValueKind != JsonValueKind.Array || missing.EnumerateArray().Any(row => row.ValueKind != JsonValueKind.String ||
                string.IsNullOrWhiteSpace(row.GetString())))
            throw new InvalidDataException("world.json の原本ハッシュと未抽出項目を確認してください。");
        foreach (var hash in hashes.EnumerateObject())
        {
            RelativeParts(hash.Name);
            if (hash.Value.ValueKind != JsonValueKind.String || hash.Value.GetString() is not { Length: 64 } digest ||
                digest.Any(c => !char.IsAsciiHexDigit(c)))
                throw new InvalidDataException("world.json の原本ハッシュは SHA-256 で記録してください。");
        }
    }

    internal async Task<object> Run(Module module, string? input, string? target, string parent, CancellationToken cancellation,
        IReadOnlyDictionary<string, string>? references = null, string? placementProject = null)
    {
        if (module.RequiresTarget != (target != null))
            throw new InvalidDataException("移植先ゲームのフォルダーを確認してください。");
        bool plugin = module.Kind == "plugin";
        bool unpack = module.Kind == "unpacker";
        if ((!plugin || module.RequiresProject) != (input != null))
            throw new InvalidDataException("モジュールの入力を確認してください。");
        if (input != null) input = Path.GetFullPath(input);
        if (target != null) target = Path.GetFullPath(target);
        parent = Path.GetFullPath(parent);
        if ((!plugin && !Directory.Exists(input)) || !Directory.Exists(parent) || (target != null && !Directory.Exists(target)))
            throw new DirectoryNotFoundException("選択したフォルダーが見つかりません。");
        if (plugin && input != null && (!Path.GetExtension(input).Equals(".zlworld", StringComparison.OrdinalIgnoreCase) || !File.Exists(input)))
            throw new FileNotFoundException("選択した ZL World Editor プロジェクトが見つかりません。", input);

        static bool Contains(string directory, string path)
        {
            string relative = Path.GetRelativePath(directory, path);
            return !Path.IsPathRooted(relative) && relative != ".." && !relative.StartsWith("..\\", StringComparison.Ordinal);
        }
        string resolvedParent = ResolvedDirectory(parent);
        if ((!plugin && Contains(ResolvedDirectory(input!), resolvedParent)) ||
            (target != null && Contains(ResolvedDirectory(target), resolvedParent)) ||
            Contains(ResolvedDirectory(Root), resolvedParent) || Contains(ResolvedDirectory(PluginsRoot), resolvedParent))
            throw new InvalidDataException("原本、移植先、モジュールとは別のフォルダーに出力してください。");
        parent = resolvedParent;

        if (!plugin && !unpack)
        {
            if (Path.GetFileName(Path.TrimEndingDirectorySeparator(input!)).StartsWith(".zlmodule-", StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("完了した抽出結果を選択してください。");
            ValidateWorld(module, input!);
        }
        var current = Find(module.Kind, module.Id);
        if (current != module) throw new InvalidDataException("モジュールが変更されました。一覧を更新してください。");
        var sourceVariant = SourceVariant(module, input);
        var verifiedReferences = await ValidateReferences(module, references, cancellation, sourceVariant).ConfigureAwait(false);
        if (verifiedReferences.Any(reference => Contains(ResolvedDirectory(reference.Path), resolvedParent)))
            throw new InvalidDataException("追加参照元とは別のフォルダーに出力してください。");
        cancellation.ThrowIfCancellationRequested();
        string tag = Guid.NewGuid().ToString("N")[..12];
        string temporary = Path.Combine(parent, $".zlmodule-{module.Id}-{tag}");
        string output = Path.Combine(parent, $"{module.Id}-{DateTime.Now:yyyyMMdd-HHmmss}-{tag}");
        Directory.CreateDirectory(temporary);
        try
        {
            using var projectReadLock = plugin && input != null ? File.Open(input, FileMode.Open, FileAccess.Read, FileShare.Read) : null;
            var start = new ProcessStartInfo(module.Executable)
            {
                WorkingDirectory = Path.GetDirectoryName(module.Executable)!, UseShellExecute = false, CreateNoWindow = true,
                RedirectStandardOutput = true, RedirectStandardError = true
            };
            if (input != null)
            {
                start.ArgumentList.Add(plugin ? "--project" : unpack ? "--source" : "--input");
                start.ArgumentList.Add(input);
            }
            if (placementProject != null)
            {
                if (module.Id != HprToMwExport.ModuleId || !File.Exists(placementProject))
                    throw new InvalidDataException("HPR 配置プロジェクトを選択してください。");
                start.ArgumentList.Add("--project");
                start.ArgumentList.Add(Path.GetFullPath(placementProject));
            }
            start.ArgumentList.Add("--output");
            start.ArgumentList.Add(temporary);
            if (target != null)
            {
                start.ArgumentList.Add("--target");
                start.ArgumentList.Add(target);
            }
            foreach (var reference in verifiedReferences)
            {
                start.ArgumentList.Add("--reference");
                start.ArgumentList.Add(reference.Id + "=" + reference.Path);
            }
            if(module.Managed)await ExecuteManaged(module,start.ArgumentList.ToArray(),cancellation).ConfigureAwait(false);
            else await Execute(start, cancellation).ConfigureAwait(false);
            CheckOutput(temporary);
            if (unpack) ValidateWorld(module, temporary);
            if (Requirements(module).Length != 0)
                await WriteReferenceReceipt(temporary, module, verifiedReferences, cancellation, sourceVariant).ConfigureAwait(false);
            cancellation.ThrowIfCancellationRequested();
            Directory.Move(temporary, output);
        }
        catch (Exception ex)
        {
            if (!Directory.Exists(temporary)) throw;
            if (!IsLink(temporary) && !Directory.EnumerateFileSystemEntries(temporary).Any())
            {
                Directory.Delete(temporary);
                throw;
            }
            string reason = ex is OperationCanceledException ? "操作を中止しました。" : ex.Message;
            throw new InvalidOperationException($"{reason}\n未完了の出力を {temporary} に保存しました。", ex);
        }
        return new { path = output, kind = module.Kind, id = module.Id, sourceGame = module.SourceGame,
            targetGame = module.TargetGame, format = module.Format };
    }

    private static void CheckOutput(string output)
    {
        var directories = new Stack<string>([output]);
        bool hasFile = false;
        while (directories.TryPop(out string? directory))
        {
            if (IsLink(directory)) throw new InvalidDataException("出力フォルダーやファイルにリンクを使用できません。");
            foreach (var item in Directory.EnumerateFileSystemEntries(directory))
            {
                var attributes = File.GetAttributes(item);
                if (attributes.HasFlag(FileAttributes.ReparsePoint))
                    throw new InvalidDataException("出力フォルダーやファイルにリンクを使用できません。");
                if (attributes.HasFlag(FileAttributes.Directory)) directories.Push(item);
                else hasFile = true;
            }
        }
        if (!hasFile) throw new InvalidDataException("モジュールに出力ファイルがありません。");
    }

    private static async Task Execute(ProcessStartInfo start, CancellationToken cancellation)
    {
        using var process = Process.Start(start) ?? throw new InvalidOperationException("モジュールを起動できませんでした。");
        using var job = WorldModuleJob.Attach(process);
        using var drain = new CancellationTokenSource();
        var stdout = CaptureTail(process.StandardOutput, drain.Token);
        var stderr = CaptureTail(process.StandardError, drain.Token);
        try { await process.WaitForExitAsync(cancellation).ConfigureAwait(false); }
        finally
        {
            job?.Dispose();
            if (!process.HasExited)
            {
                try { process.Kill(entireProcessTree: true); } catch (InvalidOperationException) when (process.HasExited) { }
                await process.WaitForExitAsync().WaitAsync(TimeSpan.FromSeconds(10)).ConfigureAwait(false);
            }
            if (cancellation.IsCancellationRequested) drain.Cancel();
        }

        try { await Task.WhenAll(stdout, stderr).WaitAsync(TimeSpan.FromSeconds(2)).ConfigureAwait(false); }
        catch (TimeoutException) { drain.Cancel(); }
        if (process.ExitCode != 0)
        {
            string error = stderr.IsCompletedSuccessfully ? stderr.Result.Trim() : "";
            string detail = error.Length == 0 && stdout.IsCompletedSuccessfully ? stdout.Result.Trim() : error;
            throw new InvalidDataException($"モジュールが終了コード {process.ExitCode} を返しました。\n{detail}".Trim());
        }
    }

    private static async Task<string> CaptureTail(StreamReader reader, CancellationToken cancellation)
    {
        var tail = new StringBuilder();
        var buffer = new char[2048];
        try
        {
            int count;
            while ((count = await reader.ReadAsync(buffer.AsMemory(), cancellation).ConfigureAwait(false)) > 0)
            {
                tail.Append(buffer, 0, count);
                if (tail.Length > 4096) tail.Remove(0, tail.Length - 4096);
            }
        }
        catch (Exception ex) when (ex is IOException or ObjectDisposedException ||
            (ex is OperationCanceledException && cancellation.IsCancellationRequested)) { }
        return tail.ToString();
    }
}
