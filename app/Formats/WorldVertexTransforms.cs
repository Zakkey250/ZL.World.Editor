using System.Buffers.Binary;
using System.Numerics;

namespace ZL;

// World stores de-instanced scenery as local vertices plus per-stream ranges.
// The end index is inclusive, matching the original World solid reader.
internal static class WorldVertexTransforms
{
    internal static void Apply(Vector3[] vertices, ReadOnlySpan<byte> ranges, ReadOnlySpan<byte> matrices)
    {
        if (ranges.Length % 16 != 0 || matrices.Length % 64 != 0)
            throw new InvalidDataException("Invalid World vertex transformation extent.");
        static int Int(ReadOnlySpan<byte> bytes, int at) => BinaryPrimitives.ReadInt32LittleEndian(bytes[at..]);
        static float Float(ReadOnlySpan<byte> bytes, int at) => BitConverter.Int32BitsToSingle(Int(bytes, at));
        for (int at = 0; at < ranges.Length; at += 16)
        {
            int start = Int(ranges, at), end = Int(ranges, at + 4), index = Int(ranges, at + 8);
            if (start < 0 || end < start || end >= vertices.Length || index < 0 || index >= matrices.Length / 64)
                throw new InvalidDataException("Invalid World vertex transformation reference.");
            var bytes = matrices.Slice(index * 64, 64);
            for (int n = 0; n < 64; n += 4)
                if (!float.IsFinite(Float(bytes, n))) throw new InvalidDataException("Nonfinite World transformation.");
            var m = new Matrix4x4(Float(bytes,0),Float(bytes,4),Float(bytes,8),Float(bytes,12),
                Float(bytes,16),Float(bytes,20),Float(bytes,24),Float(bytes,28),
                Float(bytes,32),Float(bytes,36),Float(bytes,40),Float(bytes,44),
                Float(bytes,48),Float(bytes,52),Float(bytes,56),Float(bytes,60));
            for (int n = start; n <= end; n++)
            {
                vertices[n] = Vector3.Transform(vertices[n], m);
                if (!float.IsFinite(vertices[n].X) || !float.IsFinite(vertices[n].Y) || !float.IsFinite(vertices[n].Z))
                    throw new InvalidDataException("Nonfinite transformed World vertex.");
            }
        }
    }
}
