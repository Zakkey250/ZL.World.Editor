using System.Text.Json;

namespace ZL;

internal sealed partial class MwWorld
{
    // A .mesh batch is keyed by diffuse texture and layer. This is insufficient
    // for UC. Separate models can share a diffuse map but bind different masks.
    private sealed record UndercoverDraw(int Index, uint Effect, Material Run, int Stream,
        int Stride, int Uv, bool FloatUv, int Indices, uint[] Slots, uint[] Direct);

    private sealed record UndercoverMaterial(uint model, int index, uint texture, string name,
        uint source, int faces, uint effect, uint[] slots, string[] names, uint[] direct,
        string kind, uint mask, string maskName, long uvOffset, int nativeUv);

    /// <summary>
    /// Emit the extra UC channels alongside an existing ZL Native extraction.
    /// The caller supplies the same section IDs as the .mesh export, or null
    /// for the full world. Nothing in the original pages is reassigned.
    /// </summary>
    internal void WriteUndercoverMaterials(string directory, IEnumerable<int>? sections = null,
        bool legacyPages = false)
    {
        if (!Source.Undercover || Installed != null)
            throw new InvalidOperationException("Undercover source streams required.");
        string textureDir = Directory.CreateDirectory(Path.Combine(directory, "textures")).FullName;
        var selected = sections?.ToHashSet();
        var models = areas.Values.Where(a => selected == null || selected.Contains(a.Id))
            .SelectMany(a => a.Placements).Select(p => p.Hash).ToHashSet();
        if (selected == null || selected.Contains(-1))
            models.UnionWith(backdrop.Placements.Select(p => p.Hash));
        var rows = new List<UndercoverMaterial>();
        const string uvFile = "undercover-uv.bin";
        using (var input = OpenStream())
        using (var output = new BinaryWriter(File.Create(Path.Combine(directory, uvFile))))
        {
            foreach (var solid in solids.Values.Where(s => models.Contains(s.Hash)).OrderBy(s => s.Offset))
            {
                if (solid.Size > 16 << 20) continue;
                input.Position = solid.Offset;
                var bytes = new byte[solid.Size];
                input.ReadExactly(bytes);
                var fields = ChildChunks(bytes, new Chunk(0, 0, bytes.Length));
                var mesh = fields.GetValueOrDefault(0x80134100u);
                var refs = fields.GetValueOrDefault(0x134012u);
                ReadUndercoverMesh(bytes, mesh, refs, solid.Offset, solid.Name, draw =>
                {
                    var names = draw.Slots.Select(s => TextureName(s) ?? "").ToArray();
                    bool Is(int i, string suffix) => i < names.Length &&
                        names[i].EndsWith(suffix, StringComparison.OrdinalIgnoreCase);
                    // Original UC material layouts. The two packed UV pairs
                    // start at byte 20. The tunnel variant includes a lighting
                    // map before the paint mask. Other _M maps include surface
                    // properties and must not be used as opacity indiscriminately.
                    bool terrain = draw.Effect is 0x923f903c or 0x266e34fe or 0xe6e487ce &&
                        Is(0, "_B") && Is(1, "_D") && Is(3, "_D");
                    bool road = draw.Effect is 0x2d3b0296 or 0x1ad21fd4 or 0x19729193 or 0x7dac986f or
                        0xcc72efc6 or 0x64b9573b or 0x24be0f6e or 0x35aa265b or 0xfddf0f66 or
                        0x0cad599e or 0x698bb218 or 0x97745fa6 or 0x97875314 or 0xbfd62731 && Is(1, "_D");
                    int paint = draw.Effect is 0x64b9573b or 0x0cad599e ? 3 : 2;
                    bool hasPaint = road && Is(0, "_D") && Is(paint, "_M") &&
                        !names[0].Contains("TRANSPARENT", StringComparison.OrdinalIgnoreCase);
                    int opacity = UndercoverMaskSlot(draw.Effect);
                    if (opacity < 0 || !Is(0, "_D") || !Is(opacity, "_O")) opacity = -1;
                    bool shadow = draw.Run.VertexShadow;
                    bool matte = !shadow && draw.Effect == 0xf2e790ae;
                    int slot = shadow ? -1 : terrain ? 0 : road ? (hasPaint ? paint : -1) : opacity;
                    string kind = shadow ? "shadow" : matte ? "matte" : terrain ? "terrain" : road ? "road" :
                        slot < 0 ? "diffuse" : draw.Effect is 0xee3e7019 or 0x170e6ebf ? "blend" : "opacity";
                    long uvOffset = -1;
                    if (terrain || road || matte)
                    {
                        if (draw.FloatUv || draw.Stride < 28 || draw.Uv is not (20 or 24))
                            throw new InvalidDataException($"Unexpected dual UV layout {draw.Effect:x8}.");
                        uvOffset = output.BaseStream.Position;
                        for (int i = 0; i < draw.Run.Count; i++)
                        {
                            int p = draw.Stream + U16(bytes, draw.Indices + i * 2) * draw.Stride;
                            output.Write(F32(bytes, p));
                            output.Write(F32(bytes, p + 4));
                            output.Write(F32(bytes, p + 8));
                            for (int j = 20; j < (matte ? 24 : 28); j += 2)
                                output.Write((short)U16(bytes, p + j) / 1024f);
                            if (matte)
                            {
                                // Preview 36 interpreted every matte draw as a
                                // shadow. Retain its old pair for exact matching
                                // to saved pages without rewriting their IDs.
                                output.Write((1 - bytes[p + 18] / 255f) * (bytes[p + 19] / 255f));
                                output.Write(0f);
                            }
                        }
                    }
                    uint texture = legacyPages && matte ? 0 : draw.Run.Texture;
                    uint source = undercoverCutouts.TryGetValue(draw.Run.Texture, out var pair)
                        ? pair.Source : draw.Run.Texture;
                    rows.Add(new(solid.Hash, draw.Index, texture, TextureName(source) ?? "", source,
                        draw.Run.Count / 3, draw.Effect, draw.Slots, names, draw.Direct, kind,
                        slot >= 0 ? draw.Slots[slot] : 0, slot >= 0 ? names[slot] : "",
                        uvOffset, uvOffset < 0 ? -1 : legacyPages && matte ? 1 : (draw.Uv - 20) / 4));
                }, legacyPages);
            }
        }
        // Keep only unambiguous recipes in the texture-level map. For a
        // mixed-use diffuse map consumers must join the model and run index.
        var groups = rows.Where(r => r.texture != 0).GroupBy(r => r.texture).ToArray();
        var materials = groups.Where(g => g.All(r => r.kind == "opacity") &&
                g.Select(r => r.mask).Distinct().Count() == 1)
            .Select(g => g.First()).OrderBy(r => r.texture).ToArray();
        var requested = rows.SelectMany(r => r.slots).Where(t => t != 0).Distinct().Order().ToArray();
        var missing = new List<uint>();
        foreach (uint hash in requested)
        {
            using var source = GetTexture(hash);
            if (source == null) { missing.Add(hash); continue; }
            using var target = File.Create(Path.Combine(textureDir, hash + ".texture"));
            source.CopyTo(target);
        }
        // Instance numbering follows the first occurrence of each placement
        // that produced a draw, exactly as in the editor's .models.json audit.
        var rendered = rows.Select(r => r.model).ToHashSet();
        var mirrors = areas.Values.Where(a => selected == null || selected.Contains(a.Id))
            .SelectMany(a => a.Placements.Where(p => rendered.Contains(p.Hash)).Distinct()
                .Select((p, i) => (id: $"{a.Id}:{i}", mirror: p.Transform.GetDeterminant() < 0)))
            .Where(p => p.mirror).Select(p => p.id).ToArray();
        File.WriteAllText(Path.Combine(directory, "mirrors.json"), JsonSerializer.Serialize(mirrors));
        var manifest = new {
            schema = 1, sourceGame = "undercover", uvFile, legacyPages,
            layout = "model XYZ, UV0, UV1 (matte: legacy shadow UV). float32 LE per triangle corner before placement mirroring",
            stats = new { models = models.Count, textures = requested.Length - missing.Count,
                kinds = rows.GroupBy(r => r.kind).ToDictionary(g => g.Key, g => g.Count()) },
            missing, materials, modelMaterials = rows
        };
        using var json = File.Create(Path.Combine(directory, "undercover-materials.json"));
        JsonSerializer.Serialize(json, manifest);
    }
}
