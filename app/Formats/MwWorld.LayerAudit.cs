using System.Numerics;

namespace ZL;

internal sealed partial class MwWorld
{
    internal sealed record SceneryLayerRun(uint Model, string Name, uint Texture, string TextureName,
        string Layer, int FirstFace, int Faces, float[] Bounds, bool Movable, string Instance, string AutomaticLayer,
        int Batch = -1, int Cluster = -1);

    // Read-only provenance for the exact batches consumed by the editor.
    // The audit uses the normal decoder and does not rewrite source banks.
    internal SceneryLayerRun[] AuditSceneryLayers(int section)
    {
        if(Installed!=null)return Installed.AuditSceneryLayers(section);
        if(hpr!=null)return hpr.AuditSceneryLayers(section);
        using var geometry=AuditSceneryGeometry(section,out var runs);
        return runs;
    }
    internal Stream AuditSceneryGeometry(int section,out SceneryLayerRun[] runs)
    {
        if (!areas.TryGetValue(section, out var area)) throw new InvalidDataException("Unknown scenery section.");
        var result = new List<SceneryLayerRun>();
        var instances = new Dictionary<Placement,int>();
        var mesh = BuildBatches(area.Placements, indexRun: (layer, texture, first, count, placement, _) =>
        {
            var solid = solids[placement.Hash];
            if(!instances.TryGetValue(placement,out int instance))instances[placement]=instance=instances.Count;
            var min = new Vector3(float.PositiveInfinity);
            var max = new Vector3(float.NegativeInfinity);
            for (int i = 0; i < 8; i++)
            {
                var p = Vector3.Transform(new((i & 1) == 0 ? solid.Min.X : solid.Max.X,
                    (i & 2) == 0 ? solid.Min.Y : solid.Max.Y,
                    (i & 4) == 0 ? solid.Min.Z : solid.Max.Z), placement.Transform);
                var rendered = new Vector3(p.X, p.Z, -p.Y);
                min = Vector3.Min(min, rendered); max = Vector3.Max(max, rendered);
            }
            result.Add(new(placement.Hash, solid.Name, texture, textures.GetValueOrDefault(texture)?.Name ?? "",
                layer.ToString(), first, count, [min.X, min.Y, min.Z, max.X, max.Y, max.Z], placement.Movable,
                $"{section}:{instance}", AutomaticSceneryLayer(placement,solid.Name,
                    textures.GetValueOrDefault(texture)?.Name??"",layer).ToString()));
        });
        runs=[..result];
        return mesh;
    }
    private Layer AutomaticSceneryLayer(Placement placement,string name,string texture,Layer storageLayer)
    {
        if(storageLayer is Layer.Shadows or Layer.RaceBarriers or Layer.AssetLibrary or Layer.PlacementGround)
            return storageLayer;
        // World PROPS/DEINST names describe baked draw batches, including ground
        // and building faces. Keep the storage layout/face IDs for saved edits,
        // but classify each material run using its actual structural surface.
        if(Source.World)return ClassifyWorldPlacement(placement,name,texture);
        return StockMovableSource?ClassifyStockPlacement(placement,name,texture):storageLayer;
    }
}
