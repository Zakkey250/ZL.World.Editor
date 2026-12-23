using System.IO.Compression;
using System.Numerics;
using System.Text;
using System.Text.Json;

namespace ZL;

internal static class Ug2WorldPages
{
    private const string Root = "models/zl-ug2/";
    private const int CellSize = 256;
    private readonly record struct Face(Vector3 A, Vector3 B, Vector3 C, uint Surface, bool Wall);
    private readonly record struct DrawPage(int Id, Vector3 Min, Vector3 Max);

    internal static JsonElement Write(string destination, ExportPlacedWorld placement, float[]? testCenter,
        string language, string? loader = null, string? license = null)
    {
        if (testCenter != null && (testCenter.Length != 3 || testCenter.Any(v => !float.IsFinite(v))))
            throw new InvalidDataException("試走開始地点の座標が無効です。");
        var world = Ug2PlacedWorld.OpenPalmont(placement);
        var transform = new WorldPhysicsTransfer.Placement(placement.Position, placement.Pivot, placement.Rotation, placement.Scale).Matrix();
        // Convert the editor's Y-up basis to UG2's Z-up basis after applying the saved placement.
        Vector3 Move(Vector3 source)
        {
            var p = Vector3.Transform(source, transform);
            if (!float.IsFinite(p.X) || !float.IsFinite(p.Y) || !float.IsFinite(p.Z))
                throw new InvalidDataException("アセンブリに無効な座標があります。");
            return new(p.X, -p.Z, p.Y);
        }

        var cells = new Dictionary<(int X, int Y), List<int>>();
        var faces = new List<Face>();
        var boundsMin = new Vector3(float.PositiveInfinity);
        var boundsMax = new Vector3(float.NegativeInfinity);
        int outsideStock = 0;
        Vector3 wanted = testCenter == null ? new(placement.Position[0], -placement.Position[2], placement.Position[1]) :
            new(testCenter[0], -testCenter[2], testCenter[1]);
        Vector3 spawn = default;
        float bestSpawn = float.PositiveInfinity;
        foreach (var source in world.ReadPlacedCarbonContacts())
        {
            var a = Move(source.A);
            var b = Move(source.B);
            var c = Move(source.C);
            var cross = Vector3.Cross(b - a, c - a);
            if (cross.LengthSquared() == 0) continue;
            var min = Vector3.Min(a, Vector3.Min(b, c));
            var max = Vector3.Max(a, Vector3.Max(b, c));
            boundsMin = Vector3.Min(boundsMin, min);
            boundsMax = Vector3.Max(boundsMax, max);
            if (min.X < -4096 || min.Y < -4096 || max.X >= 4096 || max.Y >= 4096)
                outsideStock++;

            int id = faces.Count;
            faces.Add(new(a, b, c, source.Surface, source.Wall));
            for (int x = Cell(min.X); x <= Cell(max.X); x++)
                for (int y = Cell(min.Y); y <= Cell(max.Y); y++)
                {
                    if (!cells.TryGetValue((x, y), out var list)) cells.Add((x, y), list = []);
                    list.Add(id);
                }

            if (source.Wall || Math.Abs(cross.Z) < .45f * cross.Length()) continue;
            var position = (a + b + c) / 3;
            // Carbon's ground includes both the generic drivable material and explicit road materials.
            // Where an explicit road material occurs nearby, prefer it to the surrounding ground.
            float distance = Vector3.DistanceSquared(position, wanted);
            if ((source.Surface & 0x1fff) != 3) distance += 400f;
            if (distance < bestSpawn) (bestSpawn, spawn) = (distance, position);
        }
        if (faces.Count == 0 || !float.IsFinite(bestSpawn))
            throw new InvalidDataException("パルモントの走行面が参照元から見つかりません。");

        JsonElement report = default;
        Files.Atomic(destination, output =>
        {
            using var zip = new ZipArchive(output, ZipArchiveMode.Create, leaveOpen: true);
            var pages = new List<DrawPage>();
            var textures = new HashSet<uint>();
            var missingTextures = new List<uint>();
            foreach (var id in world.PlacedCarbonSections().Order())
            {
                using var mesh = world.ReadPlacedCarbonSection(id);
                using var reader = new BinaryReader(mesh);
                int batches = reader.ReadInt32();
                if (batches == 0) continue;
                using var draw = new MemoryStream();
                using var writer = new BinaryWriter(draw);
                writer.Write(batches);
                var min = new Vector3(float.PositiveInfinity);
                var max = new Vector3(float.NegativeInfinity);
                for (int batch = 0; batch < batches; batch++)
                {
                    writer.Write(reader.ReadUInt32()); // Layer
                    uint texture = reader.ReadUInt32();
                    writer.Write(texture);
                    if (texture != 0 && textures.Add(texture))
                    {
                        using var image = world.GetTexture(texture);
                        if (image == null) missingTextures.Add(texture);
                        else
                        {
                            using var entry = zip.CreateEntry(Root + $"texture/{texture:x8}.bin", CompressionLevel.Fastest).Open();
                            image.CopyTo(entry);
                        }
                    }
                    int vertices = reader.ReadInt32(), indices = reader.ReadInt32();
                    writer.Write(vertices);
                    writer.Write(indices);
                    for (int vertex = 0; vertex < vertices; vertex++)
                    {
                        var p = Move(new(reader.ReadSingle(), reader.ReadSingle(), reader.ReadSingle()));
                        min = Vector3.Min(p, min);
                        max = Vector3.Max(p, max);
                        WritePoint(writer, p);
                        writer.Write(reader.ReadSingle());
                        writer.Write(reader.ReadSingle());
                    }
                    for (int index = 0; index < indices; index++) writer.Write(reader.ReadUInt32());
                }
                if (!float.IsFinite(min.X)) throw new InvalidDataException($"描画区画 {id} に頂点がありません。");
                draw.Position = 0;
                using var page = zip.CreateEntry(Root + $"draw/{id}.bin", CompressionLevel.Fastest).Open();
                draw.CopyTo(page);
                pages.Add(new(id, min, max));
            }
            if (pages.Count == 0) throw new InvalidDataException("パルモントの描画区画が見つかりません。");
            foreach (var ((x, y), ids) in cells)
            {
                using var writer = Open(zip, FormattableString.Invariant($"contact/{x}_{y}.bin"));
                foreach (int id in ids)
                {
                    var face = faces[id];
                    writer.Write(id);
                    WritePoint(writer, face.A);
                    WritePoint(writer, face.B);
                    WritePoint(writer, face.C);
                    writer.Write(face.Surface);
                    writer.Write(face.Wall ? 1u : 0u);
                }
            }
            using (var index = Open(zip, "world.bin"))
            {
                index.Write("ZLUG2W01"u8);
                index.Write(CellSize);
                index.Write(faces.Count);
                index.Write(cells.Count);
                index.Write(pages.Count);
                foreach (var ((x, y), ids) in cells)
                {
                    index.Write(x);
                    index.Write(y);
                    index.Write(ids.Count);
                }
                foreach (var page in pages)
                {
                    index.Write(page.Id);
                    WritePoint(index, page.Min);
                    WritePoint(index, page.Max);
                }
            }
            if (loader != null && license != null)
            {
                zip.CreateEntryFromFile(loader, "scripts/FRSWorldLoader.asi");
                zip.CreateEntryFromFile(license, "FRS-LICENSE.txt");
            }
            using (var pose = new StreamWriter(zip.CreateEntry("test-pose.txt").Open()))
                pose.WriteLine(FormattableString.Invariant($"pose {spawn.X:F6} {spawn.Y:F6} {spawn.Z:F6} 0"));
            report = JsonSerializer.SerializeToElement(new
            {
                target = "ug2", format = "ZLUG2W01", status = "preview", pages = pages.Count, contactFaces = faces.Count,
                contactCells = cells.Count, outsideStock, textures = textures.Count - missingTextures.Count, missingTextures,
                min = Coordinates(boundsMin), max = Coordinates(boundsMax), spawn = Coordinates(spawn),
                placement = new { placement.Game, placement.Position, placement.Pivot, placement.Rotation, placement.Scale }
            });
            using (var manifest = zip.CreateEntry("export-report.json").Open())
            using (var json = new Utf8JsonWriter(manifest))
                report.WriteTo(json);
            using var instructions = new StreamWriter(zip.CreateEntry(EditorLanguage.Text("導入方法.txt", language)).Open());
            instructions.WriteLine(EditorLanguage.Text("UG2 アセンブリの試験データです。描画と車両物理への接続は未対応です。", language));
        });
        return report;
    }

    private static int Cell(float position) => checked((int)Math.Floor((double)position / CellSize));
    private static float[] Coordinates(Vector3 p) => [p.X, p.Y, p.Z];
    private static BinaryWriter Open(ZipArchive zip, string path) =>
        new(zip.CreateEntry(Root + path, CompressionLevel.Fastest).Open(), Encoding.UTF8);
    private static void WritePoint(BinaryWriter writer, Vector3 point)
    {
        writer.Write(point.X);
        writer.Write(point.Y);
        writer.Write(point.Z);
    }
}
