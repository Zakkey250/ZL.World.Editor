namespace ZL;

internal sealed class WorldSceneryGroups
{
    private readonly Dictionary<ushort, List<(ushort Section, ushort Ordinal)>> dormantCandidates = new();
    private readonly Dictionary<(ushort Section, ushort Ordinal), uint> originalModels = new();
    internal HashSet<ushort> ResolvedBarrierWalls { get; } = new();

    internal void ObserveModel(ushort section, ushort ordinal, uint hash)
    {
        var key = (section, ordinal);
        if (originalModels.TryGetValue(key, out uint previous) && previous != hash)
            throw new InvalidDataException("World scenery reference has conflicting original models.");
        originalModels[key] = hash;
    }

    internal void ResolveDormantBarriers(Func<uint, bool> isRaceBarrier)
    {
        foreach (var (group, references) in dormantCandidates)
        {
            if (InactiveWalls.Contains(group) || references.Count == 0) continue;
            if (!references.All(reference => originalModels.TryGetValue(reference, out uint model) && isRaceBarrier(model))) continue;
            InactiveWalls.Add(group);
            ResolvedBarrierWalls.Add(group);
        }
    }
    private const uint Winter = 0x246874f1, Halloween = 0x2de506c2, Normal = 0xe7f447e4;
    private static readonly uint[] EmbeddedHolidayTextures = [0x3f6b34d5, 0x3f6b3916, 0xa657a9f6];
    private readonly HashSet<(ushort Section, ushort Ordinal)> seasonal = [];
    private readonly HashSet<(ushort Section, ushort Ordinal)> normal = [];
    public HashSet<ushort> SeasonalContacts { get; } = [];
    public HashSet<ushort> InactiveWalls { get; } = [];

    internal static IReadOnlyList<uint> HiddenNormalSeasonTextures => EmbeddedHolidayTextures;

    internal static bool IsEmbeddedHolidayTexture(uint texture) => Array.IndexOf(EmbeddedHolidayTextures, texture) >= 0;

    public static bool TryRead(ReadOnlySpan<byte> records, ReadOnlySpan<byte> references, out WorldSceneryGroups? scenery)
    {
        scenery = null;
        var result = new WorldSceneryGroups();
        var seen = new HashSet<ushort>();
        if (references.Length % 6 != 0) return false;
        static ushort U16(ReadOnlySpan<byte> bytes, int at) =>
            System.Buffers.Binary.BinaryPrimitives.ReadUInt16LittleEndian(bytes[at..]);
        static uint U32(ReadOnlySpan<byte> bytes, int at) =>
            System.Buffers.Binary.BinaryPrimitives.ReadUInt32LittleEndian(bytes[at..]);

        for (int at = 0; at < records.Length;)
        {
            if (records.Length - at < 20 || U32(records, at) != U32(records, at + 4))
                return false;
            uint name = U32(records, at + 8);
            ushort group = U16(records, at + 12);
            int count = U16(records, at + 14);
            int end = at + 20 + 2 * count;
            int next = end + 4 - (end & 3);
            if (next > records.Length || !seen.Add(group))
                return false;
            bool specialSeason = name is Winter or Halloween;
            if (specialSeason) result.SeasonalContacts.Add(group);
            bool dormantWall = count != 0 && records[at + 16] is 0x40 or 0x60;
            var candidate = dormantWall ? new List<(ushort Section, ushort Ordinal)>() : null;
            for (int index = at + 20; index < end; index += 2)
            {
                int reference = U16(records, index) * 6;
                if (reference >= references.Length)
                    return false;
                var placement = (U16(references, reference), U16(references, reference + 2));
                candidate?.Add(placement);
                if (specialSeason) result.seasonal.Add(placement);
                if (name == Normal) result.normal.Add(placement);
                dormantWall &= U16(references, reference + 4) == 0xd8;
            }
            if (dormantWall) result.InactiveWalls.Add(group);
            if (candidate != null) result.dormantCandidates.Add(group, candidate);
            at = next;
        }
        if (result.SeasonalContacts.Count != 2 || result.normal.Count == 0) return false;
        scenery = result;
        return true;
    }

    public bool Visible(ushort section, ushort ordinal, uint flags)
    {
        var placement = (section, ordinal);
        return normal.Contains(placement) || (!seasonal.Contains(placement) && (flags & 0x3a) == 0);
    }
}
