using System.Security.Cryptography;
using System.Text.Json;

namespace ZL;

// Project input and receipt for the existing HPR section converter.
internal sealed record HprProjectAddon(string Id, WorldPhysicsTransfer.Placement Placement, string ProjectHash,
    string SourcePath, string SourceHash, string Generation, ModelClassificationRule[] Classification)
{
    internal float[] AssemblyPosition => AssemblyPoint(Placement.Position);
    internal float[] AssemblyPivot => AssemblyPoint(Placement.Pivot);
    private static float[] AssemblyPoint(float[] point) => [point[0], point[2], -point[1]];
    private static string Hash(string file)
    {
        using var input = File.OpenRead(file);
        return Convert.ToHexString(SHA256.HashData(input)).ToLowerInvariant();
    }

    internal static HprProjectAddon Open(string project, string folder, JsonElement world, string layout, string installation)
    {
        var (scene, source, attached) = Files.Open(project);
        using var document = JsonDocument.Parse(scene);
        using var target = JsonDocument.Parse(Files.ReadFile(installation, 1 << 20));
        string generation = target.RootElement.GetProperty("generation").GetString()!;
        if (attached?.W2cGeneration != generation || source == null ||
            !SHA256.HashData(source.Bytes).AsSpan().SequenceEqual(SHA256.HashData(Files.ReadFile(layout, 32 << 20))) ||
            attached.Length != new FileInfo(Path.Combine(Path.GetDirectoryName(layout)!, attached.StreamName)).Length)
            throw new InvalidDataException("プロジェクトの W2C 世代、配置バンクまたはストリームが移植先と一致しません。");
        var root = document.RootElement;
        if (root.GetProperty("format").GetString() != "zl-world")
            throw new InvalidDataException("ZL ワールドのプロジェクトを選択してください。");
        foreach (var field in root.EnumerateObject())
        {
            if (field.Name is "worldAssemblies" or "modelClassifications") continue;
            if ((field.Value.ValueKind == JsonValueKind.Array && field.Value.GetArrayLength() > 0) ||
                (field.Value.ValueKind == JsonValueKind.Object && field.Value.EnumerateObject().Any()) ||
                (field.Name == "groundMaterial" && field.Value.ValueKind != JsonValueKind.Null))
                throw new InvalidDataException("Seacrest 追加地区で未対応のプロジェクト編集: " + field.Name);
        }
        var placements = root.GetProperty("worldAssemblies");
        if (placements.GetArrayLength() != 1 || placements[0].GetProperty("game").GetString() != "hpr")
            throw new InvalidDataException("HPR ワールドの配置を 1 件含むプロジェクトを指定してください。");
        var item = placements[0];
        if (item.TryGetProperty("hidden", out var hidden) && hidden.GetBoolean())
            throw new InvalidDataException("HPR の配置が非表示です。");
        var placement = new WorldPhysicsTransfer.Placement(item.GetProperty("p").Deserialize<float[]>()!,
            item.GetProperty("pivot").Deserialize<float[]>()!, item.GetProperty("rotation").GetSingle(), item.GetProperty("scale").GetSingle());
        placement.Matrix(); // Use the editor's placement validation.
        var extracted = JsonSerializer.Deserialize<MwSource>(Files.ReadFile(Path.Combine(folder, "source.json"), 32768));
        string saved = item.GetProperty("file").GetString()!;
        long bytes = item.GetProperty("bytes").GetInt64();
        if (extracted?.Hpr != true || extracted.Length != bytes || bytes <= 0 ||
            !Path.GetFileName(saved).Equals("PVS.BNDL", StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("抽出結果の PVS 原本参照がプロジェクトと一致しません。");
        // A saved drive path belongs to the machine owning the installation. On SMB
        // resolve it against the user-selected game share, even if this PC has E:.
        string canonical = saved;
        string share = Path.GetPathRoot(layout)!;
        if (share.StartsWith(@"\\") && !saved.StartsWith(@"\\"))
        {
            var parts = saved[Path.GetPathRoot(saved)!.Length..].Split(Path.DirectorySeparatorChar);
            if (parts.Length < 2 || !share.TrimEnd('\\').Split('\\')[^1].Equals(parts[0], StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("プロジェクトの HPR 原本ドライブを選択したゲーム共有と照合できません。");
            canonical = Path.Combine(share, Path.Combine(parts[1..]));
        }
        string digest = world.GetProperty("sourceHashes").GetProperty("PVS.BNDL").GetString()!;
        if (new FileInfo(canonical).Length != bytes || !Hash(canonical).Equals(digest, StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("プロジェクトの PVS.BNDL のバイト数または SHA-256 と抽出結果が一致しません。");
        var rules = root.TryGetProperty("modelClassifications", out var classifications) ?
            classifications.Deserialize<ModelClassificationRule[]>()! : [];
        return new(item.GetProperty("id").GetString()!, placement, Hash(project), canonical, digest.ToLowerInvariant(), generation, rules);
    }

    internal Dictionary<int, (int First, int Count)[]> ExcludedFaces(string mesh)
    {
        var runs = JsonSerializer.Deserialize<MwWorld.SceneryLayerRun[]>(Files.ReadFile(Path.ChangeExtension(mesh, ".models.json"), 32 << 20))!;
        return runs.Where(run => (ModelClassificationDatabase.Find(Classification, "hpr", run.Name)?.Layer ?? run.Layer)
                .ToLowerInvariant() is "backdrop" or "sky")
            .GroupBy(run => run.Batch).ToDictionary(group => group.Key,
                group => group.OrderBy(run => run.FirstFace).Select(run => (run.FirstFace, run.Faces)).ToArray());
    }

    internal string WriteContext(string work, string input, string[] meshes)
    {
        var hints = new List<float[]>();
        foreach (string mesh in meshes)
        {
            string path = Path.ChangeExtension(mesh, ".seat.json");
            if (File.Exists(path)) hints.Add(JsonSerializer.Deserialize<float[]>(Files.ReadFile(path, 1024))!);
        }
        using var catalog = JsonDocument.Parse(Files.ReadFile(Path.Combine(input, "catalog.json"), 32 << 20));
        string context = Path.Combine(work, "seacrest-project.json");
        File.WriteAllText(context, JsonSerializer.Serialize(new { id = Id, projectSha256 = ProjectHash, sourceSha256 = SourceHash,
            pivot = Placement.Pivot, roads = catalog.RootElement.GetProperty("mapLines"), hints }));
        return context;
    }

    internal JsonElement Publish(string staging, string output, JsonElement report, JsonElement world, List<object> sections,
        int cellSize, CancellationToken cancel)
    {
        Directory.CreateDirectory(output);
        if (Directory.EnumerateFileSystemEntries(output).Any())
            throw new IOException("Seacrest 追加地区の出力先には空のフォルダーを指定してください。");
        string destination = Path.Combine(output, "W2CMWPublic", "AddOns", "Seacrest");
        Directory.CreateDirectory(destination);
        // Publish the mount last so an interrupted write cannot register a partial bank.
        foreach (var file in Directory.EnumerateFiles(staging, "*", SearchOption.AllDirectories)
                     .OrderBy(path => Path.GetFileName(path) == "mount.json"))
        {
            cancel.ThrowIfCancellationRequested();
            string target = Path.Combine(destination, Path.GetRelativePath(staging, file));
            Directory.CreateDirectory(Path.GetDirectoryName(target)!);
            File.Move(file, target);
        }
        var receipt = JsonSerializer.SerializeToElement(new { schema = 1, mode = "hpr-w2c-addon", source = "hpr",
            baseBuildId = Generation, buildId = report.GetProperty("buildId"), projectSha256 = ProjectHash,
            sourcePvs = SourcePath, sourcePvsSha256 = SourceHash, placementId = Id, placement = Placement,
            pages = report.GetProperty("pages"), triangles = report.GetProperty("triangles"), textures = report.GetProperty("textures"),
            collision = report.GetProperty("collision"), destination = report.GetProperty("destination"),
            sourcePages = world.GetProperty("pages").GetArrayLength(), sourceContacts = world.GetProperty("contactFaces"),
            extractorMissing = world.GetProperty("missing"), missingSections = world.GetProperty("missingSections"),
            cellSize, sections, limitations = new[] { "HPR sky/backdrop excluded", "Contact edges over 200 m excluded",
                "Criterion surface IDs use generic MW ground/wall materials", "Base colour and first UV set only",
                "No HPR vehicle traffic, AI road network, radar, movable or destructible runtime behaviour, animation or environment effects" } });
        File.WriteAllText(Path.Combine(output, "export-report.json"), receipt.GetRawText());
        return receipt;
    }
}
