using System.Buffers.Binary;
using System.Numerics;
using System.Text;

namespace ZL;

internal static class StockContacts
{
    internal readonly record struct Face(Vector3 A, Vector3 B, Vector3 C, uint Surface, bool Wall);
    internal readonly record struct Row(uint Id, Face Face);

    public static List<Face> Criterion(byte[] data,bool fairhaven)
    {
        var faces=new List<Face>();
        int pointerSize=fairhaven?4:8;
        int Pointer(int at)=>fairhaven?CriterionBundle.I32(data,at):CriterionBundle.Ptr(data,at);
        if (!CriterionBundle.Fits(data,0,fairhaven?48:64)) return faces;
        int first=Pointer(32), count=CriterionBundle.I32(data,32+2*pointerSize);
        if (count is < 1 or > 65535 || !CriterionBundle.Fits(data,first,count*pointerSize)) return faces;
        const float granularity=500f/32768;
        for(int i=0;i<count;i++)
        {
            int soup=Pointer(first+i*pointerSize);
            if (!CriterionBundle.Fits(data,soup,2*pointerSize+8)) continue;
            int info=soup+2*pointerSize, polygons=Pointer(soup), vertices=Pointer(soup+pointerSize);
            int quads=data[info+5], polygonCount=data[info+6], vertexCount=data[info+7];
            if (quads>polygonCount || !CriterionBundle.Fits(data,polygons,polygonCount*12) ||
                !CriterionBundle.Fits(data,vertices,vertexCount*6)) continue;
            var origin=new Vector3((sbyte)data[info+2],(sbyte)data[info+3],(sbyte)data[info+4])*500;
            Vector3 Point(int index)
            {
                int p=vertices+index*6;
                return origin+new Vector3(UShort(data,p),UShort(data,p+2),UShort(data,p+4))*granularity;
            }
            void Triangle(Vector3 a,Vector3 b,Vector3 c,uint surface)
            {
                var n=Vector3.Cross(b-a,c-a);
                Add(faces,a,b,c,surface,n.Y*n.Y<=.4f*n.LengthSquared());
            }
            for(int j=0;j<polygonCount;j++)
            {
                int p=polygons+12*j, a=data[p+4],b=data[p+5],c=data[p+6],d=data[p+7];
                if(a>=vertexCount || b>=vertexCount || c>=vertexCount) continue;
                uint surface=UInt(data,p);
                var pa=Point(a);var pb=Point(b);var pc=Point(c);
                Triangle(pa,pb,pc,surface);
                if(j<quads && d<vertexCount) Triangle(pa,pc,Point(d),surface);
            }
        }
        return faces;
    }

    public static List<Face> Underground2(byte[] data)
    {
        var faces = new List<Face>();
        if (data.Length % 32 != 0) return faces;
        for (int at = 0; at < data.Length; at += 32)
        {
            if (data[at] != 0) continue;
            byte flags = data[at + 3];
            Vector3 Point(int i) => new(Short(data, at + 8 + i * 2) / 8f,
                Short(data, at + 4) + Short(data, at + 24 + i * 2) / 256f,
                -Short(data, at + 16 + i * 2) / 8f);
            var a = Point(0); var b = Point(1); var c = Point(2);
            bool wall = (flags & 2) != 0 || Short(data, at + 24) == -32512 && Short(data, at + 26) == 32512 &&
                Short(data, at + 28) == 32512 && Short(data, at + 30) == -32512;
            Add(faces, a, b, c, data[at + 2], wall);
            if ((flags & 16) != 0) Add(faces, a, c, Point(3), data[at + 2], wall);
        }
        return faces;
    }

    public static List<Face> Carp(byte[] data, bool undercover, IReadOnlySet<ushort>? inactiveWallGroups = null,
        IReadOnlySet<ushort>? inactiveGroups = null)
    {
        var faces = new List<Face>();
        int marker = data.AsSpan(0, Math.Min(128, data.Length)).IndexOf("PRAC"u8);
        if (marker < 0) return faces;
        var articles = new Dictionary<ushort, List<Face>>();
        var instances = new List<(int Start, int Count)>();
        int stride = undercover ? 68 : 64, articleType = undercover ? 0x686b : 0x6361;
        for (int at = marker + 16; at < marker + 4096 && at <= data.Length - 16; at += 16)
        {
            uint tag = UInt(data, at);
            if (tag == 0xAAAAAAAA) break;
            uint kind = tag >> 16;
            if (kind != articleType && kind != 0x6369) continue;
            uint descriptor = UInt(data, at + 4), count = UInt(data, at + 8), offset = UInt(data, at + 12);
            int size = (int)(descriptor >> 8);
            if ((descriptor & 255) != 3 || offset > data.Length - at || size > data.Length - at - offset) continue;
            int start = at + (int)offset;
            if (kind == articleType)
                articles.TryAdd((ushort)tag, undercover ? UndercoverArticle(data, start, size) : Article(data, start, size));
            else if (size == (long)stride * count) instances.Add((start, (int)count));
        }

        foreach (var (start, count) in instances)
        for (int at = start; at < start + count * stride; at += stride)
        {
            ushort group = UShort(data, at + 24);
            if ((!undercover && (data[at + 18] & 6) != 0) || inactiveGroups?.Contains(group) == true ||
                !articles.TryGetValue(UShort(data, at + 26), out var article)) continue;
            var x = Vector(data, at); var z = Vector(data, at + stride - 32); var origin = Vector(data, at + stride - 16);
            if (!Valid(origin) || MathF.Abs(x.LengthSquared() - 1) >= .015f ||
                MathF.Abs(z.LengthSquared() - 1) >= .015f || MathF.Abs(Vector3.Dot(x, z)) >= .015f) continue;
            var y = Vector3.Cross(z, x);
            bool inactiveWalls = inactiveWallGroups?.Contains(group) == true;
            Vector3 Editor(Vector3 point)
            {
                var d = point - origin;
                var world = d.X * x + d.Y * y + d.Z * z;
                return new(world.Z, world.Y, world.X);
            }
            foreach (var f in article)
            {
                if (inactiveWalls && f.Wall) continue;
                var a = Editor(f.A); var b = Editor(f.B); var c = Editor(f.C);
                var normal = Vector3.Cross(b - a, c - a);
                bool wall = undercover ? normal.Y * normal.Y <= .4f * normal.LengthSquared() : f.Wall;
                Add(faces, a, b, c, f.Surface, wall);
            }
        }
        return faces;
    }

    // Undercover's version 16 pack files carry a numeric class signature and local pointer fixups.
    // The mesh subpart storage contains float4 vertices, ushort[4] triangles and material indices.
    private static List<Face> UndercoverArticle(byte[] data, int start, int size)
    {
        var faces = new List<Face>();
        if (size < 48 || UInt(data, start) != 0x67e0e067 || UInt(data, start + 4) != 0x20c0c020 ||
            UInt(data, start + 12) != 16 || UInt(data, start + 16) != 0x01000104)
            return faces;
        uint section = UInt(data, start + 32), local = UInt(data, start + 36);
        uint classes = UInt(data, start + 40), end = UInt(data, start + 44);
        if (section > size || local > classes || classes > end || end > size - section) return faces;
        int body = start + (int)section;
        var pointers = new Dictionary<uint, uint>();
        for (int at = body + (int)local; at <= body + (int)classes - 8; at += 8)
        {
            uint from = UInt(data, at), to = UInt(data, at + 4);
            if (from < local && to < local) pointers.TryAdd(from, to);
        }
        for (int at = body + (int)classes; at <= body + (int)end - 8; at += 8)
        {
            if (UInt(data, at + 4) != 0x23418529) continue;
            uint origin = UInt(data, at);
            if (origin >= local || local - origin < 64 ||
                !Array(8, 16, out int vertices, out int vertexCount) ||
                !Array(20, 2, out int indices, out int indexCount) ||
                !Array(44, 1, out int materialIndices, out int materialIndexCount) ||
                !Array(56, 4, out int materials, out int materialCount) ||
                indexCount % 4 != 0 || materialIndexCount != indexCount / 4) continue;
            for (int i = 0; i < materialIndexCount; i++)
            {
                int point = indices + i * 8;
                int a = UShort(data, point), b = UShort(data, point + 2), c = UShort(data, point + 4);
                int material = data[materialIndices + i];
                if (a >= vertexCount || b >= vertexCount || c >= vertexCount || material >= materialCount) continue;
                Add(faces, Vector(data, vertices + a * 16), Vector(data, vertices + b * 16),
                    Vector(data, vertices + c * 16), UInt(data, materials + material * 4), false);
            }
            bool Array(uint offset, int stride, out int address, out int count)
            {
                address = count = 0;
                uint field = origin + offset;
                if (!pointers.TryGetValue(field, out uint target)) return false;
                uint length = UInt(data, body + (int)field + 4);
                if (length > (local - target) / stride) return false;
                address = body + (int)target; count = (int)length;
                return true;
            }
        }
        return faces;
    }

    private static List<Face> Article(byte[] data, int start, int size)
    {
        var faces = new List<Face>();
        if (size < 16) return faces;
        int strips = UShort(data, start), stripBytes = UShort(data, start + 2);
        int edges = UShort(data, start + 4), edgeBytes = UShort(data, start + 6), surfaces = data[start + 9];
        if (data[start + 8] != 0 || strips * 16 > stripBytes || edges * 32 != edgeBytes ||
            surfaces == 0 || UShort(data, start + 10) != surfaces * 4 || 16 + stripBytes + edgeBytes + surfaces * 4 > size)
            return faces;
        int stripStart = start + 16, edgeStart = stripStart + stripBytes, surfaceStart = edgeStart + edgeBytes;
        for (int i = 0; i < strips; i++)
        {
            int header = stripStart + i * 16, offset = UShort(data, header + 14);
            if (offset < strips * 16 || offset > stripBytes - 8) continue;
            int first = stripStart + offset, count = data[first + 6];
            if (count < 3 || offset + count * 8 > stripBytes) continue;
            var center = Vector(data, header);
            if (!Valid(center)) continue;
            Vector3 Point(int v) => center + new Vector3(Short(data, first + v * 8), Short(data, first + v * 8 + 2),
                Short(data, first + v * 8 + 4)) / 128f;
            var a = Point(0); var b = Point(1);
            for (int v = 2; v < count; v++)
            {
                var c = Point(v);
                int surface = data[first + v * 8 + 6];
                if (surface < surfaces && (data[first + v * 8 + 7] & 128) == 0)
                    Add(faces, (v & 1) == 0 ? a : b, (v & 1) == 0 ? b : a, c,
                        UInt(data, surfaceStart + surface * 4), false);
                a = b; b = c;
            }
        }
        for (int at = edgeStart; at < surfaceStart; at += 32)
        {
            int surface = data[at + 12];
            if (surface >= surfaces) continue;
            uint key = UInt(data, surfaceStart + surface * 4);
            var a = Vector(data, at); var c = Vector(data, at + 16);
            Add(faces, a, new(c.X, a.Y, c.Z), c, key, true);
            Add(faces, a, c, new(a.X, c.Y, a.Z), key, true);
        }
        return faces;
    }

    public static Stream WriteWindow(byte[] bank, IEnumerable<Row> source, uint[] materials, bool ug2)
    {
        var rows = source.Take(16000).ToArray();
        var slots = materials.Select((key, i) => (key, i)).ToDictionary(m => m.key, m => m.i);
        var stream = new MemoryStream();
        using var writer = new BinaryWriter(stream, Encoding.UTF8, leaveOpen: true);
        writer.Write(1); writer.Write(bank); writer.Write(rows.Length); writer.Write(materials.Length);
        foreach (uint key in materials)
        {
            var name = ug2 ? $"UG2:{key:D3}" : $"0x{key:X8}";
            Span<byte> label = new byte[80];
            Encoding.UTF8.GetBytes(name, label);
            writer.Write(label);
        }
        foreach (var (id, face) in rows)
        {
            writer.Write(id); writer.Write(slots[face.Surface] | (face.Wall ? 1 << 16 : 0));
            Write(face.A); Write(face.B); Write(face.C);
        }
        stream.Position = 0;
        return stream;
        void Write(Vector3 v) { writer.Write(v.X); writer.Write(v.Y); writer.Write(v.Z); }
    }

    private static void Add(List<Face> faces, Vector3 a, Vector3 b, Vector3 c, uint surface, bool wall)
    {
        if (!Valid(a) || !Valid(b) || !Valid(c)) return;
        var normal = Vector3.Cross(b - a, c - a);
        if (normal.LengthSquared() < 1e-10f) return;
        if (!wall && normal.Y < 0) (b, c) = (c, b);
        faces.Add(new(a, b, c, surface, wall));
    }

    private static bool Valid(Vector3 v) => MathF.Abs(v.X) < 100000 && MathF.Abs(v.Y) < 100000 && MathF.Abs(v.Z) < 100000;
    private static ushort UShort(byte[] d, int i) => BinaryPrimitives.ReadUInt16LittleEndian(d.AsSpan(i));
    private static short Short(byte[] d, int i) => BinaryPrimitives.ReadInt16LittleEndian(d.AsSpan(i));
    private static uint UInt(byte[] d, int i) => BinaryPrimitives.ReadUInt32LittleEndian(d.AsSpan(i));
    private static float Float(byte[] d, int i) => BitConverter.UInt32BitsToSingle(UInt(d, i));
    private static Vector3 Vector(byte[] d, int i) => new(Float(d, i), Float(d, i + 4), Float(d, i + 8));
}
