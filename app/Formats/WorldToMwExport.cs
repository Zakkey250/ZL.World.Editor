using System.IO.Compression;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace ZL;

internal static class WorldToMwExport
{
    internal const string ModuleId = "world-to-mw";
    internal const string United = "world-united";
    private const string WorldMaster = "b5da10495563992a107fe73cc3e65ab7ffea76ae942e11e2f1927abc5bb6677d";
    private const string UnitedMaster = "e8bdc07661d7e8161b3c4008171ace062ec489feb16974f21964b163e2448ac2";
    private const string BundledRoad = "update/TRACKS/L2RA.BUN";
    private const string Port = "ZL.World.Loader/WorldPort/";
    private static readonly string[] SwayFiles = ["models.bin", "placements.bin", "suppression.bin", "sway.json"];
    private static readonly string[] LightSurfaceFiles = ["models.bin", "surfaces.bin", "surfaces.json"];

    private sealed record RuntimeFile(string Path, long Bytes, string Sha256);
    private sealed record Generation(int Schema, string SourceVariant, string SourceMasterSha256,
        string TargetMasterSha256, string TargetRoadSha256, string TargetExecutableSha256,
        string BuildId, int Pages, int NativePlacements, RuntimeFile[] Files, string? BaseOriginalWorldMasterSha256 = null, bool OmitSanJuan = false);

    internal static string RequestVariant(JsonElement root)
    {
        var games = root.GetProperty("games");
        string? variant = root.TryGetProperty("sourceVariant", out var value) ? value.GetString() : null;
        if (variant == null)
        {
            // Older CLI requests selected the RC7 path by supplying games.w2c.
            if (games.TryGetProperty("w2c", out _)) return "w2c";
            if (!games.TryGetProperty("world", out _) && games.TryGetProperty(United, out _))
                throw new InvalidDataException("United の書き出しには sourceVariant に world-united を指定してください。");
            return "world";
        }
        if (variant is not ("world" or United or "w2c"))
            throw new InvalidDataException("WorldtoMW の sourceVariant が無効です。");
        if (!games.TryGetProperty(variant, out var path) || path.ValueKind != JsonValueKind.String ||
            string.IsNullOrWhiteSpace(path.GetString()))
            throw new InvalidDataException($"games.{variant} に選択した原本ファイルを指定してください。");
        return variant;
    }

    private static Generation ReadGeneration(string path) =>
        JsonSerializer.Deserialize<Generation>(Files.ReadFile(path, 128 << 10),
            new JsonSerializerOptions { PropertyNameCaseInsensitive = true })
        ?? throw new InvalidDataException("WorldtoMW 世代が無効です。");

    private static string ReceiptSetting(string variant, bool omitSanJuan) =>
        PersonalSettings.ResolveFile(variant == United
            ? omitSanJuan ? "united-without-san-juan-generation.txt" : "united-generation.txt"
            : "world-generation.txt");

    internal static void RememberReceipt(string variant, bool omitSanJuan, string receipt) =>
        Files.Atomic(ReceiptSetting(variant, omitSanJuan), stream => stream.Write(System.Text.Encoding.UTF8.GetBytes(receipt)));

    private static string TargetRoot(string targetBase) =>
        Path.GetDirectoryName(Path.GetDirectoryName(Path.GetFullPath(targetBase)))!;

    private static (string Receipt, string Payload)? FindGeneration(string targetBase, string variant, bool omitSanJuan)
    {
        if (variant is not ("world" or United)) return null;
        bool Matches(string? path)
        {
            if (!File.Exists(path)) return false;
            var generation = ReadGeneration(path);
            return generation.Schema == 1 && generation.SourceVariant == variant && generation.OmitSanJuan == omitSanJuan;
        }

        string? configured = Environment.GetEnvironmentVariable("ZL_WORLD_TO_MW_GENERATION");
        if (omitSanJuan)
            configured = Environment.GetEnvironmentVariable("ZL_WORLD_TO_MW_WITHOUT_SAN_JUAN_GENERATION") ??
                (configured == null ? null : Path.Combine(Path.GetDirectoryName(Path.GetFullPath(configured))!, "without-san-juan", "generation.json"));
        if (Matches(configured)) return (configured!, Path.GetDirectoryName(Path.GetFullPath(configured!))!);

        if (!omitSanJuan)
        {
            string payload = TargetRoot(targetBase);
            string published = Path.Combine(AppContext.BaseDirectory, "module", "converter", ModuleId, "generations", variant + ".json");
            if (File.Exists(published) && File.Exists(Path.Combine(payload, Port + "mount.json")))
            {
                var generation = ReadGeneration(published);
                // The mount does not distinguish every runtime overlay. Check the loader and map as well.
                string[] identity = [Port + "mount.json", "ZL.World.Loader.asi", Port + "Native/world-map.json"];
                if (generation.SourceVariant == variant && identity.All(name =>
                    generation.Files.SingleOrDefault(file => file.Path == name) is { } file &&
                    File.Exists(Path.Combine(payload, name)) &&
                    Hash(Path.Combine(payload, name)).Equals(file.Sha256, StringComparison.OrdinalIgnoreCase)))
                    return (published, payload);
            }
        }

        string setting = ReceiptSetting(variant, omitSanJuan);
        if (!File.Exists(setting)) return null;
        string remembered = System.Text.Encoding.UTF8.GetString(Files.ReadFile(setting, 32 << 10)).Trim();
        return Matches(remembered) ? (remembered, Path.GetDirectoryName(Path.GetFullPath(remembered))!) : null;
    }

    internal static bool HasGeneration(string targetBase, string variant, bool omitSanJuan) =>
        FindGeneration(targetBase, variant, omitSanJuan) != null;

    private static string Hash(string file)
    {
        using var stream = File.OpenRead(file);
        return Convert.ToHexString(SHA256.HashData(stream));
    }

    private static void RequireHash(string file, string hash)
    {
        if (!Hash(file).Equals(hash, StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("WorldtoMW の参照ファイルが一致しません。 " + Path.GetFileName(file));
    }

    internal static void RequireUneditedSource(GameExportRequest request)
    {
        if (!string.IsNullOrEmpty(request.Scene) || request.Assemblies.Length != 0 || request.PlacedWorlds?.Length > 0 ||
            request.FrsRoads != null || request.Carp != null || request.Contacts?.Length > 0 || request.NativeContacts?.Length > 0 || request.RemovedWorldFaces?.Length > 0)
            throw new InvalidDataException("この WorldtoMW 世代では、原本をベースワールドとして開いた状態で書き出してください。配置変更・メッシュ・接触面の編集を含むプロジェクトは未対応です。");
    }

    internal static JsonElement Write(string output, string targetBase, string source, GameExportRequest request,
        CancellationToken cancellation, string sourceVariant = "world")
    {
        bool authored = request.FrsRoads != null;
        if(authored)
        {
            if(sourceVariant!=United || string.IsNullOrEmpty(request.Scene) ||
               request.Scene.Length > 180_000_000)
                throw new InvalidDataException("World United の作成道路が無効です。");
            RequireUneditedSource(request with {Scene=null,FrsRoads=null});
        }
        else RequireUneditedSource(request);
        bool united = sourceVariant == United;

        if (request.OmitSanJuan && !united)
            throw new InvalidDataException("サンフアン島の削除は World United のみ選択できます。");
        var sourceGeneration = request.WorldGenerationReceipt is { } explicitReceipt
            ? (File.Exists(explicitReceipt) ? (explicitReceipt, Path.GetDirectoryName(Path.GetFullPath(explicitReceipt))!) : ((string, string)?)null)
            : FindGeneration(targetBase, sourceVariant, request.OmitSanJuan);
        if (sourceGeneration is not (var receipt, var directory))
            throw new InvalidDataException(request.OmitSanJuan
                ? "サンフアン島を除外した World United の変換済み世代がありません。"
                : "WorldtoMW の変換済み世代を指定してください。");
        var generation = ReadGeneration(receipt);
        if (generation.Schema != 1 || sourceVariant is not ("world" or United) ||
            generation.SourceVariant != sourceVariant || generation.OmitSanJuan != request.OmitSanJuan || generation.Files is not { Length: > 0 } ||
            generation.Pages <= 0 || generation.NativePlacements <= 0)
            throw new InvalidDataException("WorldtoMW 世代が無効です。");

        if (!GameLibrary.Get(sourceVariant).Matches(source) || !Path.GetFileName(targetBase).Equals("L2RA.BUN", StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("NFS World の原本と MW Sandbox の TRACKS/L2RA.BUN を指定してください。");
        string targetRoot = TargetRoot(targetBase);
        if (united)
        {
            if (!UnitedMaster.Equals(generation.SourceMasterSha256, StringComparison.OrdinalIgnoreCase) ||
                !WorldMaster.Equals(generation.BaseOriginalWorldMasterSha256, StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("World United の原本または基底の世代が一致しません。");
            string original = WorldTracks.ModNetBase(source)
                ?? throw new InvalidDataException("World United は基底の Tracks がある .data 内の L5RA.BUN を選択してください。");
            RequireHash(original, WorldMaster);
        }
        RequireHash(source, generation.SourceMasterSha256);
        RequireHash(targetBase, generation.TargetMasterSha256);
        RequireHash(Path.Combine(targetRoot, "speed.exe"), generation.TargetExecutableSha256);
        if (!united)
            RequireHash(Path.Combine(targetRoot, "update", "TRACKS", "L2RA.BUN"), generation.TargetRoadSha256);

        var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var item in generation.Files)
        {
            if (item == null || string.IsNullOrWhiteSpace(item.Path) || !(Allowed(item.Path) || united && item.Path == BundledRoad) ||
                !names.Add(item.Path) || item.Bytes <= 0 || item.Sha256 is not { Length: 64 })
                throw new InvalidDataException("WorldtoMW のファイル一覧が無効です。");
            var file = new FileInfo(Path.Combine(directory, item.Path));
            if (file.Length != item.Bytes) throw new InvalidDataException("WorldtoMW のファイルサイズが一致しません。 " + item.Path);
        }
        foreach (string required in new[] { "ZL.World.Loader.asi", Port + "mount.json",
            Port + "World/L5RA.w2i", Port + "World/L5RA.w2m", Port + "World/STREAML5RA.w2d",
            Port + "Native/OriginalWorld/manifest.json", Port + "Native/OriginalWorld/prop-mask.bin" })
            if (!names.Contains(required)) throw new InvalidDataException("WorldtoMW の必須ファイルがありません。 " + required);
        if (united)
        {
            // This road is part of the package. The streaming copy below verifies its actual bytes.
            var road = generation.Files.SingleOrDefault(item => item.Path == BundledRoad);
            if (road == null || !road.Sha256.Equals(generation.TargetRoadSha256, StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("World United の同梱道路と世代の SHA-256 が一致しません。");
            const string districts = Port + "Native/OriginalWorld/districts.json";
            if (!names.Contains(districts))
                throw new InvalidDataException("World United の変換時に照合した Carbon と Carbon.w2pack の記録がありません。");
            using var document = JsonDocument.Parse(Files.ReadFile(Path.Combine(directory, districts), 128 << 10));
            var proof = document.RootElement;
            if (proof.GetProperty("sourceVariant").GetString() != United ||
                !UnitedMaster.Equals(proof.GetProperty("sourceMasterSha256").GetString(), StringComparison.OrdinalIgnoreCase) ||
                !"8bfe992c1d01badd9ae2b92bddad724043ac242213d480a50670d6b1e2601050".Equals(
                    proof.GetProperty("carbonAttributesSha256").GetString(), StringComparison.OrdinalIgnoreCase) ||
                !"9e9218833ac3ae7c0863d273fdfc8a773f5329ae45349a94db8e3484ac66ba5a".Equals(
                    proof.GetProperty("carbonPackSha256").GetString(), StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("World United の地名データの原本、Carbon、または Carbon.w2pack が一致しません。");
        }
        int swayCount = SwayFiles.Count(name => names.Contains(Port + "Native/Sway/" + name));
        if (swayCount != 0 && swayCount != SwayFiles.Length)
            throw new InvalidDataException("WorldtoMW の植生アニメーション用ファイルが揃っていません。");
        int lampFileCount = LightSurfaceFiles.Count(name => names.Contains(Port + "Native/LightSurfaces/" + name));
        if (lampFileCount != 0 && lampFileCount != LightSurfaceFiles.Length)
            throw new InvalidDataException("WorldtoMW の灯面材質ファイルが揃っていません。");

        if(authored) return WriteAuthored(output,targetBase,directory,generation,request,cancellation);

        var report = JsonSerializer.SerializeToElement(new { target = "mw", mode = "world-to-mw", sourceVariant,
            buildId = generation.BuildId, pages = generation.Pages, nativePlacements = generation.NativePlacements,
            omitSanJuan = generation.OmitSanJuan,
            runtimeFiles = generation.Files });
        Files.Atomic(output, stream =>
        {
            using var archive = new ZipArchive(stream, ZipArchiveMode.Create, true);
            foreach (var item in generation.Files)
            {
                cancellation.ThrowIfCancellationRequested();
                using var input = File.OpenRead(Path.Combine(directory, item.Path));
                using var destination = archive.CreateEntry(item.Path, CompressionLevel.NoCompression).Open();
                using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
                byte[] buffer = new byte[1 << 20];
                int size;
                while ((size = input.Read(buffer)) != 0)
                {
                    cancellation.ThrowIfCancellationRequested();
                    hash.AppendData(buffer, 0, size);
                    destination.Write(buffer, 0, size);
                }
                if (input.Length != item.Bytes || !Convert.ToHexString(hash.GetHashAndReset()).Equals(item.Sha256, StringComparison.OrdinalIgnoreCase))
                    throw new InvalidDataException("WorldtoMW のファイルが変換済み世代と一致しません。 " + item.Path);
            }
            using var metadata = archive.CreateEntry("export-report.json").Open();
            JsonSerializer.Serialize(metadata, report);
        });
        return report;
    }

    // Use the same prepared generation as the unedited port, and append only the ZL-authored scene.
    private static JsonElement WriteAuthored(string output,string targetBase,string directory,Generation generation,
        GameExportRequest request,CancellationToken cancellation)
    {
        var previous=Path.Combine(directory,Port);
        if(File.Exists(Path.Combine(previous,"Native","contact-omission.json")))
            throw new InvalidDataException("既設接触面の除外を保持できる世代を選択してください。");
        foreach(var file in generation.Files)
        {
            cancellation.ThrowIfCancellationRequested();
            RequireHash(Path.Combine(directory,file.Path),file.Sha256);
        }

        string work=Path.Combine(Path.GetDirectoryName(Path.GetFullPath(output))!, ".zl-frs-roads-"+Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(work);
        try
        {
            string scene=Path.Combine(work,"roads.glb"), staged=Path.Combine(work,"port");
            File.WriteAllBytes(scene,Convert.FromBase64String(request.Scene!));
            string tools=Path.Combine(AppContext.BaseDirectory,"loader");
            var compiled=GameExport.Compile(tools,[scene],targetBase,staged,previous,cancellation:cancellation).GetAwaiter().GetResult();
            var priorMount=JsonNode.Parse(File.ReadAllText(Path.Combine(previous,"mount.json")))!;
            var mount=JsonNode.Parse(File.ReadAllText(Path.Combine(staged,"mount.json")))!;
            string oldBuild=priorMount["buildId"]!.GetValue<string>(), oldIndex=priorMount["indexSha256"]!.GetValue<string>();
            string newBuild=mount["buildId"]!.GetValue<string>(), newIndex=mount["indexSha256"]!.GetValue<string>();

            using var symbols=JsonDocument.Parse(Files.ReadFile(Path.Combine(previous,"World","L5RA.symbols.json"),32<<20));
            float[] offset=symbols.RootElement.GetProperty("worldDefinition").GetProperty("worldToRockport").Deserialize<float[]>()!;
            if(offset.Length!=3||offset.Any(v=>!float.IsFinite(v)))
                throw new InvalidDataException("World United の座標登録が無効です。");
            var roads=JsonNode.Parse(request.FrsRoads!.Value.GetRawText())!;
            void Translate(JsonNode point)
            {
                point[0]=point[0]!.GetValue<float>()+offset[0];
                point[1]=point[1]!.GetValue<float>()+offset[2];
                point[2]=point[2]!.GetValue<float>()-offset[1];
            }
            foreach(var node in roads["nodes"]!.AsArray()) Translate(node!["position"]!);
            foreach(var road in roads["roads"]!.AsArray()){Translate(road!["c1"]!);Translate(road["c2"]!);}
            string layout=Path.Combine(work,"L2RA.BUN");
            var carp=FrsRoadBuilder.ExportCarp(JsonSerializer.SerializeToElement(roads),Path.Combine(directory,BundledRoad),layout);
            mount["roadMasterSha256"]=Hash(layout).ToLowerInvariant();
            string mountFile=Path.Combine(staged,"mount.json");
            File.WriteAllText(mountFile,mount.ToJsonString());

            var replacements=new Dictionary<string,string>(StringComparer.Ordinal){{BundledRoad,layout},{Port+"mount.json",mountFile}};
            foreach(string name in new[]{"L5RA.w2i","L5RA.w2m","STREAML5RA.w2d","L5RA.symbols.json"})
                replacements.Add(Port+"World/"+name,Path.Combine(staged,"World",name));

            // Rebind only exact references to the prior parent generation. Child bank identities and payloads stay intact.
            foreach(var item in generation.Files.Where(f=>f.Path.StartsWith(Port+"Native/",StringComparison.Ordinal)&&f.Path.EndsWith(".json",StringComparison.Ordinal)))
            {
                var content=File.ReadAllText(Path.Combine(directory,item.Path));
                string rebound=content.Replace("\""+oldBuild+"\"","\""+newBuild+"\"",StringComparison.Ordinal)
                    .Replace("\""+oldIndex+"\"","\""+newIndex+"\"",StringComparison.Ordinal);
                if(rebound==content)continue;
                string path=Path.Combine(work,"metadata",item.Path);
                Directory.CreateDirectory(Path.GetDirectoryName(path)!);
                File.WriteAllText(path,rebound);
                replacements.Add(item.Path,path);
            }
            var files=generation.Files.Select(item=>replacements.TryGetValue(item.Path,out var path)?
                new RuntimeFile(item.Path,new FileInfo(path).Length,Hash(path).ToLowerInvariant()):item).ToArray();
            var report=JsonSerializer.SerializeToElement(new {target="mw",mode="world-to-mw",sourceVariant=United,
                buildId=newBuild,pages=compiled.GetProperty("pages").GetInt32(),preservedPages=generation.Pages,omitSanJuan=generation.OmitSanJuan,
                nativePlacements=generation.NativePlacements,frsCarp=carp,collision=compiled.GetProperty("collision"),runtimeFiles=files});
            Files.Atomic(output,stream=>{
                using var archive=new ZipArchive(stream,ZipArchiveMode.Create,true);
                foreach(var file in files)
                {
                    cancellation.ThrowIfCancellationRequested();
                    archive.CreateEntryFromFile(replacements.GetValueOrDefault(file.Path)??Path.Combine(directory,file.Path),
                        file.Path,CompressionLevel.NoCompression);
                }
                using var entry=archive.CreateEntry("export-report.json").Open();
                JsonSerializer.Serialize(entry,report);
            });
            return report;
        }
        finally {Directory.Delete(work,true);}
    }

    private static bool Allowed(string path)
    {
        if (path == "ZL.World.Loader.asi" || path == Port + "mount.json") return true;
        if (!path.StartsWith(Port, StringComparison.Ordinal) || path.Contains('\\') || path.Contains(':') ||
            path.Split('/').Any(part => part is "" or "." or ".." || part.EndsWith('.') || part.EndsWith(' '))) return false;
        var relative = path[Port.Length..].Split('/');
        if (relative.Length == 2 && relative[0] == "Native" && relative[1] is
            "world-map.bin" or "world-map.json" or "world-radar.bin" or "world-radar.json" or "pursuit-markers.bin" or "contact-omission.json" or "drawbridge.json"
            or "mw-tolls.bin" or "mw-toll-textures.bin") return true;
        if (relative.Length == 3 && relative[0] == "Native" && relative[1] == "Sway")
            return SwayFiles.Contains(relative[2], StringComparer.Ordinal);
        if (relative.Length == 3 && relative[0] == "Native" && relative[1] == "LightSurfaces")
            return LightSurfaceFiles.Contains(relative[2], StringComparer.Ordinal);
        return (relative.Length == 2 && relative[0] == "World" && relative[1] is "L5RA.w2i" or "L5RA.w2m" or "L5RA.symbols.json" or "STREAML5RA.w2d") ||
            (relative.Length == 3 && relative[0] == "Native" && relative[1] is "OriginalWorld" or "AnimatedTextures" or "Illumination" or "Emitters" or "Motions" &&
             Path.GetExtension(relative[2]) is ".json" or ".bin" or ".w2i" or ".w2m" or ".w2d");
    }
}
