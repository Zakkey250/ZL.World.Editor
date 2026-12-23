using System.Text.Json;

namespace ZL;

internal static class MwSceneryLayerPolicy
{
    internal static MwSource? OpenProject(MwSource? source, string scene)
    {
        if (source == null || source.SceneryLayerVersion >= 2 || source.World || source.Ug2 || source.Carbon ||
            source.Undercover || source.Hpr || source.Mw2012 || source.W2cGeneration != null ||
            source.WorldPortGeneration != null) return source;
        using var document = JsonDocument.Parse(scene);
        if (document.RootElement.TryGetProperty("meshPatches", out var patches))
        {
            if (patches.ValueKind != JsonValueKind.Array) return source;
            foreach (var patch in patches.EnumerateArray())
            {
                // Existing raw Rockport face IDs depend on the original layer
                // and material batch. Keep that version for authored edits.
                if (!patch.TryGetProperty("key", out var key) || key.GetString() is not { } text ||
                    !(text.StartsWith("object:", StringComparison.Ordinal) || text.StartsWith("world:", StringComparison.Ordinal)))
                    return source;
            }
        }
        return source with { SceneryLayerVersion = 2 };
    }
}
