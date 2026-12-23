using System.Security.Cryptography;
using System.Text.Json;
using Common.Geometry;
using Common.Lights;
using Common.Scenery;
using Common.Textures;

// Read at original file offsets: the UC readers use absolute alignment.
// Banks are written incrementally, so there is no full-stream object graph.
static class UndercoverExport
{
    const string StreamPath = "TRACKS/STREAML8R_MW2.BUN";
    const string SamplePath = "TRACKS/STREAML8R_FE.BUN";
    static readonly JsonSerializerOptions Json = new() { IncludeFields = true, WriteIndented = true };

    sealed record Range(int? Section, long Offset, int Length, string Sha256);
    static string Hash(byte[] data) => Convert.ToHexStringLower(SHA256.HashData(data));
    static string Key(uint hash) => hash.ToString("x8");

    public static int MaterialChannels(string inventoryPath, string streamPath, string output)
    {
        using var inventory = JsonDocument.Parse(File.ReadAllBytes(inventoryPath));
        using var stream = File.OpenRead(streamPath);
        using var reader = new BinaryReader(stream);
        var expected = inventory.RootElement.GetProperty("files").GetProperty(StreamPath);
        if (stream.Length != expected.GetProperty("bytes").GetInt64() ||
            Convert.ToHexStringLower(SHA256.HashData(stream)) != expected.GetProperty("sha256").GetString())
            throw new InvalidDataException("Material stream fingerprint");
        if (Directory.Exists(output)) throw new IOException("Material export already exists");
        Directory.CreateDirectory(output);
        using var bank = new SourceExport.Container(output, "channels");
        var seen = new Dictionary<uint, HashSet<string>>();
        foreach (var section in inventory.RootElement.GetProperty("sections").EnumerateArray())
        {
            stream.Position = section.GetProperty("offset").GetInt64();
            long end = stream.Position + section.GetProperty("bytes").GetInt64();
            while (stream.Position < end)
            {
                uint kind = reader.ReadUInt32(), length = reader.ReadUInt32();
                long stop = stream.Position + length;
                if (stop > end) throw new InvalidDataException("Material section overrun");
                if (kind == 0x80134000)
                {
                    var solids = new UndercoverSolidListReader().ReadSolidList(reader, length);
                    foreach (var solid in solids.Objects)
                    {
                        var modelDigest = Hash(SourceExport.Model(solid));
                        if (!IsVariant(seen, solid.Hash, modelDigest, out int variant)) continue;
                        var key = VariantKey(solid.Hash, variant);
                        using var data = new MemoryStream();
                        using var writer = new BinaryWriter(data);
                        writer.Write(solid.Materials.Count);
                        foreach (UndercoverMaterial mat in solid.Materials)
                        {
                            var vertices = solid.VertexSets[mat.VertexSetIndex];
                            writer.Write(mat.TextureSlots.Length);
                            writer.Write(vertices.Count > 0 && vertices[0].UndercoverUv1Packed.HasValue ? vertices.Count : 0);
                            foreach (uint hash in mat.TextureSlots) writer.Write(hash);
                            if (vertices.Count > 0 && vertices[0].UndercoverUv1Packed.HasValue)
                                foreach (var v in vertices) writer.Write(v.UndercoverUv1Packed!.Value);
                        }
                        bank.Add(key, data.ToArray(), new { modelDigest });
                    }
                }
                stream.Position = stop;
            }
        }
        Console.WriteLine($"UC material channels: {bank.Count} models");
        return 0;
    }

    public static int Run(string inventoryPath, string output, string mode)
    {
        if (mode is not ("sample" or "world" or "sky"))
            throw new ArgumentException("UC mode must be sample, world or sky.");
        using var inventory = JsonDocument.Parse(File.ReadAllBytes(inventoryPath));
        var definition = inventory.RootElement;
        var root = definition.GetProperty("source").GetString()!;
        if (Directory.Exists(output))
            throw new IOException("UC extraction destination already exists.");
        Directory.CreateDirectory(output);
        using var models = new SourceExport.Container(output, "models");
        using var scenes = new SourceExport.Container(output, "scenes");
        using var textures = new SourceExport.Container(output, "textures");
        using var lights = new SourceExport.Container(output, "lights");
        using var systems = new SourceExport.Container(output, "systems");
        var modelHashes = new Dictionary<uint, HashSet<string>>();
        var textureHashes = new Dictionary<uint, HashSet<string>>();
        var modelRefs = new HashSet<uint>();
        var textureRefs = new HashSet<uint>();
        var errors = new List<object>();
        long placements = 0, vertices = 0, triangles = 0, nonFinitePositions = 0;
        int emptyUvMaterials = 0;
        var inputs = definition.GetProperty("files");
        var inputNames = mode == "sky" ? new[] { "GLOBAL/InGameA.bun" } :
            mode == "sample" ? new[] { SamplePath } : new[]
        {
            StreamPath, "TRACKS/L8R_MW2.BUN",
            "TRACKS/L8R_MW2/MakeSceneryExtra.bin", "TRACKS/L8R_MW2/TroughBoundary.bin",
            "TRACKS/L8R_MW2/MINI_MAP_MW2.bin", "TRACKS/L8R_MW2/WorldMapDistrictView.bin",
        };

        foreach (var path in inputNames)
        {
            var expected = inputs.GetProperty(path);
            using var file = new FileStream(Path.Combine(root, path), FileMode.Open, FileAccess.Read,
                FileShare.Read, 1 << 20);
            using var reader = new BinaryReader(file);
            if (file.Length != expected.GetProperty("bytes").GetInt64())
                throw new InvalidDataException($"UC source length changed: {path}");
            IEnumerable<Range> ranges = path == StreamPath
                ? definition.GetProperty("sections").EnumerateArray().Select(r => new Range(
                    r.GetProperty("section").GetInt32(), r.GetProperty("offset").GetInt64(),
                    r.GetProperty("bytes").GetInt32(), r.GetProperty("sha256").GetString()!))
                : new[] { new Range(null, 0, checked((int)file.Length), expected.GetProperty("sha256").GetString()!) };
            foreach (var range in ranges)
            {
                file.Position = range.Offset;
                if (Hash(reader.ReadBytes(range.Length)) != range.Sha256)
                    throw new InvalidDataException($"UC source hash changed: {path} at {range.Offset:x}");
                file.Position = range.Offset;
                long end = range.Offset + range.Length;
                while (file.Position < end)
                {
                    long offset = file.Position;
                    if (end - offset < 8)
                        throw new InvalidDataException($"Truncated UC chunk at {offset:x}");
                    uint chunk = reader.ReadUInt32(), bytes = reader.ReadUInt32();
                    long payload = file.Position, stop = payload + bytes;
                    if (stop > end)
                        throw new InvalidDataException($"UC chunk exceeds input range at {offset:x}");
                    string key = $"{path}/{offset:x}";
                    var origin = new { path, offset, chunk = Key(chunk), streamSection = range.Section };
                    try
                    {
                        switch (chunk)
                        {
                            case 0x80134000:
                                var solidList = new UndercoverSolidListReader().ReadSolidList(reader, bytes);
                                foreach (var solid in solidList.Objects)
                                {
                                    byte[] data = SourceExport.Model(solid);
                                    if (!IsVariant(modelHashes, solid.Hash, Hash(data), out int variant))
                                        continue;
                                    models.Add(VariantKey(solid.Hash, variant), data, new { origin, solid.Name });
                                    foreach (var set in solid.VertexSets)
                                    {
                                        vertices += set.Count;
                                        nonFinitePositions += set.Count(v => !float.IsFinite(v.Position.X) ||
                                            !float.IsFinite(v.Position.Y) || !float.IsFinite(v.Position.Z));
                                    }
                                    foreach (var material in solid.Materials)
                                    {
                                        triangles += material.Indices.Length / 3;
                                        var set = solid.VertexSets[material.VertexSetIndex];
                                        if (material.DiffuseTextureHash != 0 && material.Indices.Length > 0 &&
                                            material.Indices.All(i => set[i].TexCoords == default))
                                            emptyUvMaterials++;
                                        textureRefs.Add(material.DiffuseTextureHash);
                                        textureRefs.Add(material.NormalTextureHash ?? 0);
                                        textureRefs.Add(material.SpecularTextureHash ?? 0);
                                    }
                                }
                                break;
                            case 0x80034100:
                                var scene = new UndercoverScenery().ReadScenery(reader, bytes);
                                byte[] sceneData = SourceExport.Scene(scene);
                                scenes.Add(key, sceneData, new { origin, scene.SectionNumber,
                                    infos = scene.Infos.Count, placements = scene.Instances.Count });
                                placements += scene.Instances.Count;
                                foreach (var info in scene.Infos)
                                    modelRefs.UnionWith(info.LodKeys);
                                break;
                            case 0xb3300000:
                                var pack = new Version4Tpk().ReadTexturePack(reader, bytes);
                                foreach (var texture in pack.Textures)
                                {
                                    if (texture.Width == 0 || texture.Height == 0 || texture.Format == 0 ||
                                        texture.Data.Length == 0)
                                        throw new InvalidDataException($"Invalid UC texture {texture.TexHash:x8}");
                                    using var image = new MemoryStream();
                                    texture.GenerateImage(image);
                                    byte[] data = image.ToArray();
                                    if (IsVariant(textureHashes, texture.TexHash, Hash(data), out int variant))
                                        textures.Add(VariantKey(texture.TexHash, variant), data,
                                            new { origin, texture = SourceExport.TextureMeta(texture) });
                                }
                                break;
                            case 0x80135000:
                                var packLights = new LightPackReader().ReadLights(reader, bytes);
                                lights.Add(key, JsonSerializer.SerializeToUtf8Bytes(packLights, Json),
                                    new { origin, packLights.ScenerySectionNumber, count = packLights.Lights.Count });
                                break;
                            case 0:
                                break;
                            default:
                                systems.Add(key, reader.ReadBytes(checked((int)bytes)),
                                    new { origin, encoding = "original-chunk-payload" });
                                break;
                        }
                    }
                    catch (Exception ex) when (ex is InvalidDataException or EndOfStreamException or
                                               KeyNotFoundException or ArgumentException or IndexOutOfRangeException)
                    {
                        errors.Add(new { origin, error = ex.Message });
                    }
                    file.Position = stop;
                }
            }
        }
        var result = new
        {
            schema = 1, stage = "source-space-import", mode, source = root,
            inventorySha256 = Hash(File.ReadAllBytes(inventoryPath)), inputs = inputNames,
            models = models.Count, scenes = scenes.Count, textures = textures.Count,
            lightPacks = lights.Count, systemChunks = systems.Count, placements, vertices, triangles,
            nonFinitePositions, emptyUvMaterials,
            modelHashVariants = modelHashes.Count(pair => pair.Value.Count > 1),
            textureHashVariants = textureHashes.Count(pair => pair.Value.Count > 1),
            missingModels = modelRefs.Where(h => h != 0 && !modelHashes.ContainsKey(h)).Order().Select(Key),
            missingTextures = textureRefs.Where(h => h != 0 && !textureHashes.ContainsKey(h)).Order().Select(Key),
            decodeErrors = errors, conversionComplete = false,
        };
        File.WriteAllBytes(Path.Combine(output, "import-summary.json"), JsonSerializer.SerializeToUtf8Bytes(result, Json));
        Console.WriteLine($"UC {mode}: {models.Count} models, {scenes.Count} scenes, {textures.Count} textures, " +
            $"{errors.Count} parser errors.");
        return errors.Count == 0 ? 0 : 2;
    }

    static bool IsVariant(Dictionary<uint, HashSet<string>> seen, uint hash, string digest, out int variant)
    {
        if (!seen.TryGetValue(hash, out var variants))
            seen[hash] = variants = new HashSet<string>();
        variant = variants.Count;
        return variants.Add(digest);
    }

    static string VariantKey(uint hash, int variant) => variant == 0 ? Key(hash) : $"{Key(hash)}/variant/{variant}";
}
