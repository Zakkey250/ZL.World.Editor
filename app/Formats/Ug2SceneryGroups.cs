using System.Buffers.Binary;
using System.Text;

namespace ZL;

// Layout groups refer to override indices, which in turn address a record in a
// numbered scenery pack. A streaming section can contain several such packs.
internal sealed class Ug2SceneryGroups
{
    private readonly HashSet<(ushort Pack, ushort Record)> eventOnly = [];
    private readonly HashSet<(ushort Pack, ushort Record)> movable = [];
    public bool Movable(ushort pack, int record) =>
        (uint)record <= ushort.MaxValue && movable.Contains((pack, (ushort)record));

    public bool EventOnly(ushort pack, int record) =>
        (uint)record <= ushort.MaxValue && eventOnly.Contains((pack, (ushort)record));

    public void Read(ReadOnlySpan<byte> overrides, ReadOnlySpan<byte> groups)
    {
        if (overrides.Length % 8 != 0) throw new InvalidDataException("UG2 scenery override table");
        var freeRoam = new HashSet<(ushort, ushort)>();
        while (!groups.IsEmpty)
        {
            if (groups.Length < 52) throw new InvalidDataException("UG2 scenery group header");
            var field = groups.Slice(8, 32);
            int end = field.IndexOf((byte)0);
            string name = Encoding.ASCII.GetString(end < 0 ? field : field[..end]);
            int count = BinaryPrimitives.ReadInt32LittleEndian(groups[48..]);
            if (count < 0 || count > (groups.Length - 52) / 2) throw new InvalidDataException("UG2 scenery group size");
            bool race = name.StartsWith("BARRIERS_", StringComparison.OrdinalIgnoreCase) ||
                name.StartsWith("PLAYER_BARRIERS_", StringComparison.OrdinalIgnoreCase);
            for (int i = 0; i < count; i++)
            {
                int offset = 8 * BinaryPrimitives.ReadUInt16LittleEndian(groups[(52 + 2*i)..]);
                if (offset >= overrides.Length) throw new InvalidDataException("UG2 scenery override index");
                var key = (BinaryPrimitives.ReadUInt16LittleEndian(overrides[offset..]),
                    BinaryPrimitives.ReadUInt16LittleEndian(overrides[(offset+2)..]));
                if (race) eventOnly.Add(key);
                else if (name.Equals("FREE_ROAM", StringComparison.OrdinalIgnoreCase)) freeRoam.Add(key);
                else if (name.Equals("SMOKEABLE", StringComparison.OrdinalIgnoreCase)) movable.Add(key);
            }
            int bytes = (52 + 2*count + 3) & ~3;
            if (bytes > groups.Length) throw new InvalidDataException("UG2 scenery group padding");
            groups = groups[bytes..];
        }
        eventOnly.ExceptWith(freeRoam);
    }
}
