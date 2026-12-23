using System.Numerics;

namespace ZL;

internal sealed partial class MwWorld
{
    internal int StockMovableCount => areas.Values.Sum(area=>area.Placements.Count(placement=>placement.Movable));
    private bool StockMovableSource => !Source.World && !Source.Ug2 &&
        !Source.Carbon && !Source.Undercover && !Source.Hpr && !Source.Mw2012 &&
        Source.W2cGeneration==null && Source.WorldPortGeneration==null;
    private bool StockMovableLayers => Source.SceneryLayerVersion >= 2 && StockMovableSource;

    // Same join as the proven MW native-prop converter: section + local GUID +
    // source position. Neither a model prefix nor a painted sign material proves
    // that a particular scenery placement belongs to a native prop.
    private static HashSet<(int Pack, int Ordinal)> ReadStockMovables(byte[] data, Area area)
    {
        var chunks = Chunks(data, 0, area.Size).ToArray();
        var scenery = new Dictionary<(uint Section, ushort Guid), List<(int Pack, int Ordinal, uint Model, uint Tree, Vector3 Position)>>();
        foreach (var pack in chunks.Where(c => c.Id == Scenery))
        {
            var parts = ChildChunks(data, pack);
            if (!parts.TryGetValue(0x34101, out var header) || header.Size < 16 ||
                !parts.TryGetValue(0x34102, out var infos) || infos.Size % 72 != 0 ||
                !parts.TryGetValue(0x34103, out var raw) ||
                !parts.TryGetValue(0x34106, out var guids) || guids.Size % 4 != 0) continue;
            var rows = Align(raw, area.Start, 16);
            if (rows.Size % 64 != 0) continue;
            uint section = U32(data, header.Start + 12);
            for (int at = guids.Start; at < guids.End; at += 4)
            {
                ushort guid = U16(data, at), ordinal = U16(data, at + 2);
                if (ordinal >= rows.Size / 64) continue;
                int placement = rows.Start + ordinal * 64;
                int index = (short)U16(data, placement + 62);
                if (index < 0 || index >= infos.Size / 72) continue;
                int info = infos.Start + index * 72;
                uint model = U32(data, info + 24);
                if (model == 0) continue;
                var key = (section, guid);
                if (!scenery.TryGetValue(key, out var matches)) scenery[key] = matches = [];
                matches.Add((pack.Start, ordinal, model, U32(data, info + 64),
                    new(F32(data, placement + 32), F32(data, placement + 36), F32(data, placement + 40))));
            }
        }
        var result = new HashSet<(int, int)>();
        foreach (var chunk in chunks.Where(c => c.Id == 0x34027))
        {
            if (chunk.Size < 24) throw new InvalidDataException("MW movable header is incomplete.");
            uint count = U32(data, chunk.Start + 20);
            if (chunk.Size != 24L + count * 64L) throw new InvalidDataException("MW movable record extent differs.");
            uint section = U16(data, chunk.Start + 16);
            for (int at = chunk.Start + 24; at < chunk.End; at += 64)
            {
                if (U32(data, at + 40) == 0 ||
                    !scenery.TryGetValue((section, U16(data, at + 44)), out var rows)) continue;
                var position = new Vector3(F32(data, at + 24), -F32(data, at + 16), F32(data, at + 20));
                var matches = rows.Where(row => Vector3.DistanceSquared(position, row.Position) < .04f * .04f)
                    .Distinct().ToArray();
                if (matches.Select(row => (row.Model, row.Tree)).Distinct().Count() == 1 && matches.Length == 1)
                    result.Add((matches[0].Pack, matches[0].Ordinal));
            }
        }
        return result;
    }

    private static Layer ClassifyStockPlacement(Placement placement, string name, string texture)
    {
        if (placement.Movable) return Layer.Props;
        var layer = Classify(name, texture, corrected:true);
        if (layer != Layer.Props) return layer;
        name = name.ToUpperInvariant(); texture = texture.ToUpperInvariant();
        if (name.StartsWith("XW_") || texture.Contains("FENCE") || texture.Contains("RAILING")) return Layer.BarrierWalls;
        // The remaining native scenery is fixed structure, not an unrecognised
        // movable. This includes pedestrian overpasses, pylons and sign trusses.
        return Layer.Buildings;
    }
}
