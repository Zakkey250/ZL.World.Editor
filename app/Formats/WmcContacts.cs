using System.Buffers.Binary;
using System.Numerics;

namespace ZL;

// WMC stores MW physics coordinates (editor Z, height, editor X).
internal sealed class WmcContacts(byte[] data, IReadOnlySet<int>? omitted = null)
{
    private const uint Leaf = 0x80000000;
    private readonly (int faces, int nodes, int surfaces, int nodeStart, int faceStart) extent = ReadExtent(data);
    private readonly HashSet<int> omittedFaces = ValidateOmission(data, omitted);

    private static HashSet<int> ValidateOmission(byte[] bytes, IReadOnlySet<int>? omitted)
    {
        var result = omitted == null ? new HashSet<int>() : new HashSet<int>(omitted);
        var (faces, _, _, _, start) = ReadExtent(bytes);
        foreach (int face in result)
            if ((uint)face >= faces || Int(bytes, start + face * 44 + 40) != 1)
                throw new InvalidDataException("World のレース障壁除外には既存の壁面だけを指定できます。");
        return result;
    }

    private static int Int(byte[] bytes, int offset) => BinaryPrimitives.ReadInt32LittleEndian(bytes.AsSpan(offset));
    private static float Float(byte[] bytes, int offset) => BitConverter.Int32BitsToSingle(Int(bytes, offset));

    private static (int, int, int, int, int) ReadExtent(byte[] bytes)
    {
        if (bytes.Length < 20 || !bytes.AsSpan(0, 4).SequenceEqual("WMC1"u8) || Int(bytes, 4) != 1)
            throw new InvalidDataException("W2C の接触判定ヘッダーが無効です。");
        int faces = Int(bytes, 8), nodes = Int(bytes, 12), surfaces = Int(bytes, 16);
        if (faces is < 1 or > 4000000 || nodes is < 1 or >= 1000000 || surfaces is < 1 or >= 1000 ||
            bytes.Length != 20L + 80L * surfaces + 32L * nodes + 44L * faces)
            throw new InvalidDataException("W2C の接触判定サイズが無効です。");
        int nodeStart = 20 + 80 * surfaces;
        return (faces, nodes, surfaces, nodeStart, nodeStart + 32 * nodes);
    }

    public bool IsWall(int face)
    {
        if ((uint)face >= extent.faces) throw new InvalidDataException("編集元の接触面が見つかりません。");
        return !omittedFaces.Contains(face) && Int(data, extent.faceStart + face * 44 + 40) == 1;
    }

    public (string Surface, float[] Points) DescribeFace(int face)
    {
        if ((uint)face >= extent.faces) throw new InvalidDataException("編集元の接触面が見つかりません。");
        int offset = extent.faceStart + face * 44, material = Int(data, offset + 36);
        if ((uint)material >= extent.surfaces) throw new InvalidDataException("接触面の材質番号が無効です。");
        string surface = System.Text.Encoding.UTF8.GetString(data, 20 + material * 80, 80).TrimEnd('\0');
        return (surface, Enumerable.Range(0, 9).Select(i => Float(data, offset + i * 4)).ToArray());
    }

    public IEnumerable<List<StockContacts.Face>> TransferContacts()
    {
        var keys=new uint[extent.surfaces];
        for(int i=0;i<keys.Length;i++)
            keys[i]=WorldPhysicsTransfer.BlackBoxSurfaceHash(System.Text.Encoding.UTF8.GetString(data,20+i*80,80).TrimEnd('\0'));
        for(int start=0;start<extent.faces;start+=8192)
        {
            var faces=new List<StockContacts.Face>(Math.Min(8192,extent.faces-start));
            for(int i=start;i<Math.Min(start+8192,extent.faces);i++)
            {
                if (omittedFaces.Contains(i)) continue;
                int row=extent.faceStart+i*44;
                Vector3 Point(int at)=>new(Float(data,at+8),Float(data,at+4),Float(data,at));
                faces.Add(new(Point(row),Point(row+12),Point(row+24),keys[Int(data,row+36)],Int(data,row+40)==1));
            }
            yield return faces;
        }
    }

    public void WriteWindow(BinaryWriter output, ReadOnlySpan<float> center, float radius, float height)
    {
        const int faceLimit = 16000;
        float x = center[2], y = center[1], z = center[0];
        float x0 = x - radius, x1 = x + radius, y0 = y - height, y1 = y + height, z0 = z - radius, z1 = z + radius;
        bool InRange(int at) => Float(data, at) <= x1 && Float(data, at + 12) >= x0 &&
            Float(data, at + 4) <= y1 && Float(data, at + 16) >= y0 &&
            Float(data, at + 8) <= z1 && Float(data, at + 20) >= z0;
        float Distance(int node)
        {
            int at = extent.nodeStart + 32 * node;
            float dx = Math.Max(0, Math.Max(Float(data, at) - x, x - Float(data, at + 12)));
            float dz = Math.Max(0, Math.Max(Float(data, at + 8) - z, z - Float(data, at + 20)));
            return dx * dx + dz * dz;
        }

        long header = output.BaseStream.Position;
        output.Write(0);
        output.Write(extent.surfaces);
        output.Write(data.AsSpan(20, extent.surfaces * 80));
        var pending = new PriorityQueue<int, float>();
        pending.Enqueue(0, 0);
        int count = 0, visited = 0;
        while (count < faceLimit && pending.TryDequeue(out int node, out _))
        {
            if ((uint)node >= extent.nodes || ++visited > extent.nodes)
                throw new InvalidDataException("W2C の接触判定索引が無効です。");
            int at = extent.nodeStart + node * 32;
            if (!InRange(at)) continue;
            int left = Int(data, at + 24), right = Int(data, at + 28);
            if ((right & Leaf) == 0)
            {
                foreach (int child in new[] { left, right })
                {
                    if ((uint)child >= extent.nodes) throw new InvalidDataException("W2C の接触判定索引が無効です。");
                    if (InRange(extent.nodeStart + child * 32)) pending.Enqueue(child, Distance(child));
                }
                continue;
            }
            int length = right & int.MaxValue;
            if (left < 0 || length < 1 || length > extent.faces - left)
                throw new InvalidDataException("W2C の接触判定索引が無効です。");
            for (int face = left; face < left + length && count < faceLimit; face++)
            {
                if (omittedFaces.Contains(face)) continue;
                int offset = extent.faceStart + face * 44;
                float ax = Float(data, offset), bx = Float(data, offset + 12), cx = Float(data, offset + 24);
                float ay = Float(data, offset + 4), by = Float(data, offset + 16), cy = Float(data, offset + 28);
                float az = Float(data, offset + 8), bz = Float(data, offset + 20), cz = Float(data, offset + 32);
                if (Math.Min(ax, Math.Min(bx, cx)) > x1 || Math.Max(ax, Math.Max(bx, cx)) < x0 ||
                    Math.Min(ay, Math.Min(by, cy)) > y1 || Math.Max(ay, Math.Max(by, cy)) < y0 ||
                    Math.Min(az, Math.Min(bz, cz)) > z1 || Math.Max(az, Math.Max(bz, cz)) < z0) continue;
                int surface = Int(data, offset + 36), wall = Int(data, offset + 40);
                if ((uint)surface >= extent.surfaces || (uint)wall > 1)
                    throw new InvalidDataException("W2C の接触面の種類が無効です。");
                output.Write(face);
                output.Write(surface | (wall << 16));
                output.Write(az); output.Write(ay); output.Write(ax);
                output.Write(bz); output.Write(by); output.Write(bx);
                output.Write(cz); output.Write(cy); output.Write(cx);
                count++;
            }
        }
        long end = output.BaseStream.Position;
        output.BaseStream.Position = header;
        output.Write(count);
        output.BaseStream.Position = end;
    }
}
