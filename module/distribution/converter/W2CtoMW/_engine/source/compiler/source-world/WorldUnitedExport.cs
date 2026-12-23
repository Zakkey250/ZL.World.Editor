using System.Text.Json;
using Common;
using Common.Geometry.Data;
using Common.Textures.Data;

static class WorldUnitedExport
{
    const uint SolidBank = 0x80134000;
    const uint TextureBank = 0xb3300000;
    const int MaxInput = 128 * 1024 * 1024;

    internal static int Run(string selectionPath)
    {
        using var selection = JsonDocument.Parse(File.ReadAllBytes(selectionPath));
        var models = Hashes(selection.RootElement.GetProperty("models"));
        var textures = Hashes(selection.RootElement.GetProperty("textures"));
        using var input = new BinaryReader(Console.OpenStandardInput());
        using var output = new BinaryWriter(Console.OpenStandardOutput());
        while (true)
        {
            int size = input.ReadInt32();
            if (size == 0)
                return 0;
            if (size < 8 || size > MaxInput)
                throw new InvalidDataException("World United input frame length");
            var packet = input.ReadBytes(size);
            if (packet.Length != size)
                throw new EndOfStreamException("World United input frame");
            using var payload = new MemoryStream(packet, writable: false);
            var chunks = new ChunkManager(GameDetector.Game.World, kind =>
                (kind == SolidBank && models.Count != 0) || (kind == TextureBank && textures.Count != 0));
            chunks.Read(payload);
            foreach (var chunk in chunks.Chunks)
            {
                if (chunk.Resource is SolidList list)
                    foreach (var solid in list.Objects.Where(s => models.Contains(s.Hash)))
                        Write(output, SolidBank, solid.Hash, new { solid.Name }, SourceExport.Model(solid));
                if (chunk.Resource is TexturePack pack)
                    foreach (var texture in pack.Textures.Where(t => textures.Contains(t.TexHash)))
                    {
                        using var dds = new MemoryStream();
                        texture.GenerateImage(dds);
                        Write(output, TextureBank, texture.TexHash, SourceExport.TextureMeta(texture), dds.ToArray());
                    }
            }
            output.Write(0u);
            output.Flush();
        }
    }

    static HashSet<uint> Hashes(JsonElement array) =>
        array.EnumerateArray().Select(value => Convert.ToUInt32(value.GetString(), 16)).ToHashSet();

    static void Write(BinaryWriter output, uint kind, uint hash, object metadata, byte[] payload)
    {
        var header = JsonSerializer.SerializeToUtf8Bytes(metadata);
        output.Write(kind);
        output.Write(hash);
        output.Write(header.Length);
        output.Write(payload.Length);
        output.Write(header);
        output.Write(payload);
    }
}
