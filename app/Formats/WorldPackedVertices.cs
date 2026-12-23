using System.Numerics;

namespace ZL;

internal sealed partial class MwWorld
{
    // World CarShader/CARNORMALMAP use SHORT4N positions scaled by eight,
    // signed fixed-point UVs and a packed color. They are not float XYZ/UV.
    // Keep the arithmetic identical to the shared source-world reader.
    private static Vector3 WorldVertexPosition(byte[] data, int at, uint effect) => effect is 8 or 9
        ? new((short)U16(data, at) * 0.0000305185f * 8f,
              (short)U16(data, at + 2) * 0.0000305185f * 8f,
              (short)U16(data, at + 4) * 0.0000305185f * 8f)
        : new(F32(data, at), F32(data, at + 4), F32(data, at + 8));
}
