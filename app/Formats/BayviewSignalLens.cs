using System.Numerics;

namespace ZL;

internal sealed partial class MwWorld
{
    // UG2 SFX_BLINKORANGELIGHT and SFX_TRAFFICLIGHTYELLOW.
    internal const uint BayviewWarningLens = 0x9ed8f353;
    private const uint BayviewSignalAtlas = 0x81792362;
    private readonly Dictionary<uint,Vector3> bayviewSignalMarkers = [];

    private void ReadBayviewSignalMarker(byte[] data, Chunk model, long sectionOffset, Solid solid)
    {
        var markers = Align(Chunks(data,model.Start,model.End).FirstOrDefault(c => c.Id == 0x13401a),sectionOffset,16);
        if (markers.Size != 80 || U32(data,markers.Start+4) != 3 ||
            !Matrix4x4.Invert(solid.Transform,out var inverse)) return;
        var origin = new Vector3(F32(data,markers.Start+64),F32(data,markers.Start+68),F32(data,markers.Start+72));
        bayviewSignalMarkers.Add(solid.Hash,Vector3.Transform(origin,inverse));
    }

    private static Mesh BayviewSignalLens(Mesh mesh, Vector3 marker)
    {
        // The UG2 marker is just in front of the centre vertex of the amber lens.
        // Only its triangle fan receives the animated lens material. All three
        // visors and the two unmarked lenses share the original housing atlas.
        var vertices = mesh.Vertices.ToList();
        var indices = new List<int>(mesh.Indices.Length);
        var materials = new List<Material>();
        foreach (var material in mesh.Materials)
        {
            int start = indices.Count;
            var lens = new List<int>();
            for (int i = material.FirstIndex; i < material.FirstIndex+material.Count; i += 3)
            {
                var triangle = mesh.Indices.AsSpan(i,3);
                bool marked = false;
                if (material.Texture == BayviewSignalAtlas)
                    foreach (int index in triangle)
                    {
                        var v = mesh.Vertices[index];
                        marked |= Vector3.DistanceSquared(marker,new(v.X,v.Y,v.Z)) < .02f*.02f;
                    }
                foreach (int index in triangle) (marked ? lens : indices).Add(index);
            }
            if (indices.Count > start)
                materials.Add(material with { FirstIndex=start, Count=indices.Count-start });
            if (lens.Count == 0) continue;
            var ring = lens.Distinct().ToArray();
            var radius = ring.Max(i => MathF.Max(MathF.Abs(mesh.Vertices[i].Y-marker.Y),MathF.Abs(mesh.Vertices[i].Z-marker.Z)));
            if (!float.IsFinite(radius) || radius <= .02f) throw new InvalidDataException("Invalid UG2 signal lens");
            var remap = new Dictionary<int,int>();
            foreach (int i in ring)
            {
                var v = mesh.Vertices[i];
                remap.Add(i,vertices.Count);
                vertices.Add(v with { U=.5f+(v.Y-marker.Y)/(2*radius), V=.5f-(v.Z-marker.Z)/(2*radius), Color=uint.MaxValue });
            }
            materials.Add(new(BayviewWarningLens,indices.Count,lens.Count));
            foreach (int index in lens) indices.Add(remap[index]);
        }
        return new(vertices.ToArray(),indices.ToArray(),materials.ToArray());
    }
}
