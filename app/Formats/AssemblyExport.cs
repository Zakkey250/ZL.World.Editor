using System.IO.Compression;
using System.Text.Json;

namespace ZL;

internal static class AssemblyExport
{
    public static void Write(string path, MwWorld source, string id, float[] position, float[] angles, float scale,bool separateVisual=false)
    {
        if (position.Length != 3 || angles.Length != 3 || position.Concat(angles).Any(value => !float.IsFinite(value)) ||
            !float.IsFinite(scale) || scale <= 0)
            throw new InvalidDataException("アセンブリの配置座標が無効です。");
        Files.Atomic(path, output =>
        {
            using var package = new ZipArchive(output, ZipArchiveMode.Create, leaveOpen: true);
            using (var manifest = package.CreateEntry("placement.json").Open())
                JsonSerializer.Serialize(manifest, new { schema = 1, assembly = id, position, angles, scale, separateVisual });
            using var mesh = source.GetAssembly();
            using (var entry = package.CreateEntry("mesh.bin", CompressionLevel.Fastest).Open()) mesh.CopyTo(entry);
            mesh.Position = 0;
            using var reader = new BinaryReader(mesh);
            var materials = new HashSet<uint>();
            int count = reader.ReadInt32();
            for (int i = 0; i < count; i++)
            {
                reader.ReadUInt32();
                uint hash = reader.ReadUInt32();
                int vertices = reader.ReadInt32(), indices = reader.ReadInt32();
                mesh.Seek(vertices * 20L + indices * 4L, SeekOrigin.Current);
                if (hash == 0 || !materials.Add(hash)) continue;
                using var texture = source.GetTexture(hash);
                if (texture == null) continue;
                using var entry = package.CreateEntry($"textures/{hash:x8}.bin", CompressionLevel.Fastest).Open();
                texture.CopyTo(entry);
            }
            using var collision = source.GetAssemblyCollision();
            using var ground = package.CreateEntry("collision.bin", CompressionLevel.Fastest).Open();
            collision.CopyTo(ground);
            ground.Dispose();
            using var routing = package.CreateEntry("carp.json", CompressionLevel.Fastest).Open();
            JsonSerializer.Serialize(routing,source.GetAssemblyCarp());
        });
    }
}
