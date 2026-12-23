using System.IO.Compression;
using System.Text;
using System.Text.Json;

namespace ZL;

/// <summary>
/// Hot Pursuit Remastered (Seacrest) へ向けた NFSHPRtoMW 変換器。
/// 抽出済みフォルダーの区画メッシュ（zl-world-mesh@1 の page 形式）を、UG2 Bayview で
/// 実証済みの `.zlassembly` 入力へ変換し、既存の MW 書き出し（loader/compile_assembly.py）と
/// `ZL.StockRockport` ランタイムをそのまま使って純正 Rockport へ地区として追加する。
/// 継承元との差は「page -> assembly の原本アダプター」と `compile_assembly.py` の
/// アセンブリ名の分岐だけに留める。
/// </summary>
internal static class HprToMwExport
{
    internal const string ModuleId = "nfs-hpr-to-mw";
    private const string Port = "ZL.StockRockport/";
    private const uint Maps = 0x80000000u;
    private const float RockportEastEdge = 3600f, Clearance = 1000f;
    // Stated east edge of the stock Rockport world plus the requested clearance.
    internal static async Task<JsonElement> Convert(string input, string target, string output, CancellationToken cancel,
        float[]? position = null, int cellSize = 0, bool noCollision = false, string? append = null, string? project = null)
    {
        string folder = Path.GetFullPath(input);
        string worldFile = Path.Combine(folder, "world.json");
        if (!File.Exists(worldFile)) throw new InvalidDataException("抽出結果の world.json が見つかりません。");
        using var document = JsonDocument.Parse(Files.ReadFile(worldFile, 8 << 20));
        var root = document.RootElement;
        if (root.GetProperty("schema").GetInt32() != 1 ||
            root.GetProperty("sourceGame").GetString() != "hpr" ||
            root.GetProperty("format").GetString() != "zl-world-mesh@1")
            throw new InvalidDataException("Hot Pursuit Remastered の抽出結果ではありません。");

        string selected = Path.GetFullPath(target);
        string layout = Directory.Exists(selected) ? Path.Combine(selected, "TRACKS", "L2RA.BUN") :
            Path.GetFileName(selected).Equals("installation.json", StringComparison.OrdinalIgnoreCase) ?
                Path.Combine(Path.GetDirectoryName(Path.GetDirectoryName(selected)!)!, "TRACKS", "L2RA.BUN") : selected;
        string tracks = Path.GetDirectoryName(layout)!;
        string gameRoot = Path.GetDirectoryName(tracks)!;
        if (!Path.GetFileName(layout).Equals("L2RA.BUN", StringComparison.OrdinalIgnoreCase) ||
            !File.Exists(Path.Combine(tracks, "STREAML2RA.BUN")) ||
            !File.Exists(layout))
            throw new InvalidDataException("MW の TRACKS/L2RA.BUN を選択してください。");
        string installation = Path.Combine(gameRoot, "W2CMWPublic", "installation.json");
        HprProjectAddon? addon = null;
        if (project != null)
        {
            if (position != null || noCollision || append != null)
                throw new InvalidDataException("プロジェクトの配置と原本接触を使用してください。");
            addon = HprProjectAddon.Open(project, folder, root, layout, installation);
        }
        else if (File.Exists(installation))
            throw new InvalidDataException("純正 Rockport の TRACKS/L2RA.BUN を移植先に選んでください。");

        var pages = root.GetProperty("pages").EnumerateArray()
            .Select(page => (Id: page.GetProperty("id").GetInt32(), File: page.GetProperty("file").GetString()!)).ToArray();
        if (pages.Length == 0) throw new InvalidDataException("変換する区画がありません。");

        string textures = Path.Combine(folder, "textures");
        var work = Directory.CreateTempSubdirectory("zl-hpr-to-mw-");
        bool keep = Environment.GetEnvironmentVariable("ZL_HPR_KEEP_WORK") is { Length: > 0 };
        try
        {
            // MW packages cap non-Bayview assemblies at 1023 pages, and the compiler
            // cuts one page per cell. Pick a cell size from the converted area unless
            // the caller pins one; a single section keeps the proven 192 m default.
            var meshFiles = pages.Select(page => Path.Combine(folder, page.File.Replace('/', Path.DirectorySeparatorChar))).ToArray();
            int cell = cellSize > 0 ? cellSize : addon != null ? 512 : ChooseCellSize(meshFiles);
            // The catalog carries each section centre in source coordinates; those
            // centres keep one warp target per district even when every page carries
            // the same world-spanning terrain.
            var centres = ReadSectionCentres(folder);
            // One translation for every page preserves the district layout.
            float[]? translation = null;
            if (position != null)
            {
                var (minX, maxX, minY, minZ, maxZ) = WorldBounds(meshFiles);
                if (float.IsFinite(minX))
                {
                    float cx = (minX + maxX) * .5f, cz = (minZ + maxZ) * .5f;
                    translation = [position[0] - cx, position[1] - minY, position[2] - cz];
                }
            }
            else if (addon == null)
            {
                // Rockport keeps its own collision and scenery. The district is placed
                // east of it with a 1 km clearance; the west edge comes from the section
                // centres because page bounds include the world-spanning backdrop.
                var (_, _, minY, _, _) = WorldBounds(meshFiles);
                float west = float.MaxValue;
                foreach (var centre in centres.Values) west = Math.Min(west, centre[0]);
                if (!float.IsFinite(west)) west = float.MinValue;
                if (float.IsFinite(west) && west != float.MinValue)
                    translation = [RockportEastEdge + Clearance - west, 150f - minY, 0f];
            }
            var packages = new List<string>();
            var stats = new List<object>();
            foreach (var page in pages)
            {
                cancel.ThrowIfCancellationRequested();
                string mesh = Path.Combine(folder, page.File.Replace('/', Path.DirectorySeparatorChar));
                if (!File.Exists(mesh)) throw new InvalidDataException("区画メッシュが見つかりません。 " + page.File);
                string package = Path.Combine(work.FullName, $"hpr-{page.Id}.zlassembly");
                float[]? centre = centres.TryGetValue(page.Id, out var value) ? value : null;
                if (addon != null)
                {
                    // The compiler tiles placed geometry in MW render coordinates. Keep source
                    // collision with its section, including cells without a visual triangle.
                    stats.Add(WriteAssembly(mesh, textures, package, $"hpr-{page.Id}", null,
                        null, cell, false, false, cancel, addon));
                    packages.Add(package);
                    continue;
                }
                // The world-spanning base terrain (layer 15) is repeated in every page
                // and forms a giant unlit plane at the district; keep it out of the
                // package entirely so the real geometry is what the player sees.
                foreach (var (cellPackage, cellStats) in SplitSection(mesh, textures, work.FullName, $"hpr-{page.Id}", translation, centre, cell, noCollision, cancel))
                {
                    packages.Add(cellPackage);
                    stats.Add(cellStats);
                }
            }
            string staging = Path.Combine(work.FullName, "Assembly");
            string? context = addon?.WriteContext(work.FullName, folder, meshFiles);
            var report = await GameExport.Compile(LoaderTools(), packages, addon == null ? layout : installation,
                staging, append, context, cancel);
            if (addon != null)
                return addon.Publish(staging, Path.GetFullPath(output), report, root, stats, cell, cancel);
            bool nativeContacts = pages.Any(page => File.Exists(Path.ChangeExtension(
                Path.Combine(folder, page.File.Replace('/', Path.DirectorySeparatorChar)), ".contacts.bin")));
            if (append != null)
            {
                // Appending to an existing world keeps that world intact: the compiler
                // already preserved its pages, textures and (with the merge) collision.
                WriteAppendedWorld(staging, Path.GetFullPath(output));
            }
            else WritePackage(staging, report, Path.GetFullPath(output), stats, cell, layout, nativeContacts, cancel);
            return report;
        }
        finally { if (keep) Console.Error.WriteLine("kept " + work.FullName); else work.Delete(true); }
    }

    // 1023 pages at the chosen cell size; 900 leaves headroom for geometry that
    // straddles cell edges. Seacrest spans about 17.7 x 17.5 km, which needs 640 m.
    private static (float MinX, float MaxX, float MinY, float MinZ, float MaxZ) WorldBounds(IReadOnlyList<string> pages)
    {
        float minX = float.MaxValue, maxX = float.MinValue, minY = float.MaxValue, maxY = float.MinValue, minZ = float.MaxValue, maxZ = float.MinValue;
        foreach (string page in pages)
        {
            var (x0, x1, y0, z0, z1) = PageBounds(page);
            minX = Math.Min(minX, x0); maxX = Math.Max(maxX, x1);
            minY = Math.Min(minY, y0);
            minZ = Math.Min(minZ, z0); maxZ = Math.Max(maxZ, z1);
        }
        return (minX, maxX, minY, minZ, maxZ);
    }

    private static int ChooseCellSize(IReadOnlyList<string> pages)
    {
        var (minX, maxX, _, minZ, maxZ) = WorldBounds(pages);
        if (!float.IsFinite(minX) || !float.IsFinite(minZ)) return 192;
        double area = Math.Max(1, (double)maxX - minX) * Math.Max(1, (double)maxZ - minZ);
        int cell = (int)Math.Ceiling(Math.Sqrt(area / 900));
        cell = Math.Max(192, (cell + 63) / 64 * 64);
        // Page bounds include the world-spanning backdrop, so the area estimate can
        // run far above the district itself. 512 m keeps streaming granularity
        // reasonable; the compiler splits any cell that still exceeds its budget.
        return Math.Min(512, cell);
    }

    // catalog.json carries one entry per section with the source-coordinate centre.
    private static Dictionary<int, float[]> ReadSectionCentres(string folder)
    {
        var result = new Dictionary<int, float[]>();
        string catalog = Path.Combine(folder, "catalog.json");
        if (!File.Exists(catalog)) return result;
        using var document = JsonDocument.Parse(Files.ReadFile(catalog, 32 << 20));
        if (!document.RootElement.TryGetProperty("sections", out var sections)) return result;
        foreach (var section in sections.EnumerateArray())
        {
            if (!section.TryGetProperty("id", out var id) || !section.TryGetProperty("x", out var x) ||
                !section.TryGetProperty("z", out var z)) continue;
            result[id.GetInt32()] = [x.GetSingle(), z.GetSingle()];
        }
        return result;
    }
    private static (float MinX, float MaxX, float MinY, float MinZ, float MaxZ) PageBounds(string mesh)
    {
        using var source = File.OpenRead(mesh);
        using var reader = new BinaryReader(source);
        float minX = float.MaxValue, maxX = float.MinValue, minY = float.MaxValue, maxY = float.MinValue, minZ = float.MaxValue, maxZ = float.MinValue;
        int count = reader.ReadInt32();
        for (int i = 0; i < count; i++)
        {
            uint flags = reader.ReadUInt32(), texture = reader.ReadUInt32();
            int vertexCount = reader.ReadInt32(), indexCount = reader.ReadInt32();
            bool maps = (flags & Maps) != 0;
            if (maps) source.Seek(36, SeekOrigin.Current);
            for (int v = 0; v < vertexCount; v++)
            {
                float x = reader.ReadSingle();
                float y = reader.ReadSingle();
                float z = reader.ReadSingle();
                source.Seek(8 + (maps ? 8 : 0), SeekOrigin.Current);
                minX = Math.Min(minX, x); maxX = Math.Max(maxX, x);
                minY = Math.Min(minY, y);
                minZ = Math.Min(minZ, z); maxZ = Math.Max(maxZ, z);
            }
            source.Seek(indexCount * 4L, SeekOrigin.Current);
        }
        return (minX, maxX, minY, minZ, maxZ);
    }

    // Original Criterion contact triangles exported by the extractor
    // (pages/<id>.contacts.bin): u32 count, then 9 floats + wall + surface per face.
    // The stock loader queries the added bank everywhere, so each page keeps only the
    // faces around its own section centre; HPR repeats world-spanning base terrain in
    // every page and that duplicate would shadow Rockport streets with Seacrest floors.
    private static byte[] BuildNativeCollision(string file, CancellationToken cancel, float[]? centre = null)
    {
        using var source = File.OpenRead(file);
        using var reader = new BinaryReader(source);
        int count = reader.ReadInt32();
        if (count <= 0 || count > 4_000_000) throw new InvalidDataException("接触データの件数が範囲外です。 " + count);
        // HPR repeats a world-spanning base-terrain contact page in every section.
        // Those faces have kilometre-long edges and the stock collision query aborted
        // on them, so only faces that fit a local street scale are kept.
        // Diagnostic switch: ZL_HPR_NO_EDGE_FILTER removes the 200 m cap for comparison.
        float MaxEdge = Environment.GetEnvironmentVariable("ZL_HPR_NO_EDGE_FILTER") is { Length: > 0 } ? float.MaxValue : 200f;
        var faces = new List<(float[] Points, uint Wall)>(count);
        for (int i = 0; i < count; i++)
        {
            cancel.ThrowIfCancellationRequested();
            var p = new float[9];
            for (int v = 0; v < 9; v++) p[v] = reader.ReadSingle();
            uint flags = reader.ReadUInt32();
            reader.ReadUInt32(); // original surface id is not used by the MW bank yet
            float longest = 0f;
            for (int edge = 0; edge < 3; edge++)
            {
                int a = edge * 3, b = ((edge + 1) % 3) * 3;
                float dx = p[b] - p[a], dy = p[b + 1] - p[a + 1], dz = p[b + 2] - p[a + 2];
                longest = Math.Max(longest, MathF.Sqrt(dx * dx + dy * dy + dz * dz));
            }
            if (!float.IsFinite(longest) || longest > MaxEdge) continue;
            if (centre != null)
            {
                float fx = (p[0] + p[3] + p[6]) / 3f, fz = (p[2] + p[5] + p[8]) / 3f;
                float dx = fx - centre[0], dz = fz - centre[1];
                if (dx * dx + dz * dz > 1600f * 1600f) continue;
            }
            faces.Add((p, flags & 1u));
        }
        var output = new MemoryStream(12 + faces.Count * 40);
        using (var writer = new BinaryWriter(output, Encoding.UTF8, leaveOpen: true))
        {
            writer.Write("ZLHP"u8.ToArray());
            writer.Write(1);
            writer.Write(faces.Count);
            foreach (var face in faces)
                for (int v = 0; v < 3; v++)
                {
                    writer.Write(face.Points[v * 3 + 0]);
                    writer.Write(face.Points[v * 3 + 2]);
                    writer.Write(-face.Points[v * 3 + 1]);
                }
            foreach (var face in faces) writer.Write(face.Wall);
        }
        return output.ToArray();
    }
    // Synthetic contact triangles from the page mesh. The extractor does not export
    // HPR's native contact pages yet, so the district needs this stand-in to keep a
    // teleported vehicle from falling through the world.
    private static byte[] BuildCollision(string mesh, CancellationToken cancel)
    {
        var triangles = new List<(float[] Points, bool Wall)>();
        using (var source = File.OpenRead(mesh))
        using (var reader = new BinaryReader(source))
        {
            int count = reader.ReadInt32();
            for (int i = 0; i < count; i++)
            {
                cancel.ThrowIfCancellationRequested();
                uint flags = reader.ReadUInt32(), texture = reader.ReadUInt32();
                int vertexCount = reader.ReadInt32(), indexCount = reader.ReadInt32();
                bool maps = (flags & 0x80000000u) != 0;
                if (maps) source.Seek(36, SeekOrigin.Current);
                var positions = new float[vertexCount * 3];
                for (int v = 0; v < vertexCount; v++)
                {
                    float x = reader.ReadSingle(), y = reader.ReadSingle(), z = reader.ReadSingle();
                    reader.ReadSingle(); reader.ReadSingle();
                    if (maps) source.Seek(8, SeekOrigin.Current);
                    positions[v * 3] = x; positions[v * 3 + 1] = z; positions[v * 3 + 2] = -y;
                }
                var indices = new int[indexCount];
                for (int k = 0; k < indexCount; k++) indices[k] = (int)reader.ReadUInt32();
                for (int k = 0; k + 2 < indexCount; k += 3)
                {
                    int a = indices[k], b = indices[k + 1], c = indices[k + 2];
                    if (a < 0 || b < 0 || c < 0 || a >= vertexCount || b >= vertexCount || c >= vertexCount) continue;
                    float ax = positions[a * 3], ay = positions[a * 3 + 1], az = positions[a * 3 + 2];
                    float bx = positions[b * 3], by = positions[b * 3 + 1], bz = positions[b * 3 + 2];
                    float cx = positions[c * 3], cy = positions[c * 3 + 1], cz = positions[c * 3 + 2];
                    float ux = bx - ax, uy = by - ay, uz = bz - az;
                    float vx = cx - ax, vy = cy - ay, vz = cz - az;
                    float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
                    float length = MathF.Sqrt(nx * nx + ny * ny + nz * nz);
                    if (length < 1e-6f) continue;
                    // Assembly space keeps world up along -z, so a floor has a large |nz|.
                    bool wall = MathF.Abs(nz) / length < 0.35f;
                    triangles.Add(([ax, ay, az, bx, by, bz, cx, cy, cz], wall));
                }
            }
        }
        var output = new MemoryStream(12 + triangles.Count * 40);
        using (var writer = new BinaryWriter(output, Encoding.UTF8, leaveOpen: true))
        {
            writer.Write("ZLHP"u8.ToArray());
            writer.Write(1);
            writer.Write(triangles.Count);
            foreach (var (points, wall) in triangles)
            {
                foreach (float value in points) writer.Write(value);
                writer.Write(wall ? 1u : 0u);
            }
        }
        return output.ToArray();
    }
    private static string LoaderTools()
    {
        string? configured = Environment.GetEnvironmentVariable("ZL_LOADER_TOOLS");
        string tools = configured is { Length: > 0 } ? configured : Path.Combine(AppContext.BaseDirectory, "loader");
        if (!File.Exists(Path.Combine(tools, "compile_assembly.py")))
            throw new FileNotFoundException("MW 書き出し用の loader ツールが見つかりません。", tools);
        return tools;
    }

    // Page mesh -> assembly mesh.bin. The compiler's placement() expects the Z-up
    // assembly space used by the editor, so HPR (x, y, z) becomes (x, z, -y).
    private static object WriteAssembly(string mesh, string textures, string package, string id, float[]? translation,
        float[]? centre, int cellSize, bool baseTerrain, bool noCollision, CancellationToken cancel, HprProjectAddon? addon = null)
    {
        // The seat comes from the native contact surface: a large flat face with open sky
        // above it. Contact data is the real drivable floor, unlike decorative meshes.
        float contactY = float.MinValue; float[]? flatSeat = null;
        if (centre != null)
        {
            string nativeContacts = Path.ChangeExtension(mesh, ".contacts.bin");
            if (File.Exists(nativeContacts))
            {
                var faces = new List<(float[] P, bool Wall, float Area, float X, float Y, float Z)>();
                using (var contacts = File.OpenRead(nativeContacts))
                using (var contactReader = new BinaryReader(contacts))
                {
                    int count2 = contactReader.ReadInt32();
                    for (int i = 0; i < count2; i++)
                    {
                        var p9 = new float[9];
                        for (int v = 0; v < 9; v++) p9[v] = contactReader.ReadSingle();
                        bool wall = (contactReader.ReadUInt32() & 1u) != 0;
                        contactReader.ReadUInt32();
                        float e1 = (p9[3] - p9[0]) * (p9[8] - p9[2]), e2 = (p9[6] - p9[0]) * (p9[5] - p9[2]);
                        float area = Math.Abs(e1 - e2) * .5f;
                        faces.Add((p9, wall, area, (p9[0] + p9[3] + p9[6]) / 3f, (p9[1] + p9[4] + p9[7]) / 3f, (p9[2] + p9[5] + p9[8]) / 3f));
                    }
                }
                float px = centre[0], pz = centre[1];
                float best = float.MaxValue, bestOpen = float.MaxValue; float[]? openSeat = null;
                foreach (var face in faces)
                {
                    if (face.Wall || face.Area < 20f) continue;
                    float distance = (face.X - px) * (face.X - px) + (face.Z - pz) * (face.Z - pz);
                    if (distance >= best) continue;
                    // Open sky: no other face sits above this spot within 40 m.
                    bool open = true;
                    foreach (var other in faces)
                    {
                        if (ReferenceEquals(other.P, face.P)) continue;
                        if (Math.Abs(other.X - face.X) > 8f || Math.Abs(other.Z - face.Z) > 8f) continue;
                        if (other.Y > face.Y + 2f && other.Y < face.Y + 40f) { open = false; break; }
                    }
                    best = distance;
                    flatSeat = [face.X, face.Y, face.Z];
                    if (open && distance < bestOpen) { bestOpen = distance; openSeat = flatSeat; }
                    contactY = Math.Max(contactY, face.Y);
                }
                // Prefer the open candidate; fall back to the nearest flat face.
                if (openSeat != null) flatSeat = openSeat;
            }
        }
        var raw = new MemoryStream();
        int batches = 0, vertices = 0, indices = 0;
        var used = new HashSet<uint>();
        var excluded = addon?.ExcludedFaces(mesh);
        float minX = float.MaxValue, maxX = float.MinValue, minY = float.MaxValue, maxY = float.MinValue, minZ = float.MaxValue, maxZ = float.MinValue;
        float seatY = float.MinValue, seat48 = float.MinValue, seat128 = float.MinValue, seat512 = float.MinValue;
        float road128 = float.MinValue, road512 = float.MinValue;
        using (var source = File.OpenRead(mesh))
        using (var reader = new BinaryReader(source))
        using (var writer = new BinaryWriter(raw, Encoding.UTF8, leaveOpen: true))
        {
            int count = reader.ReadInt32();
            writer.Write(0); // patched with the kept batch count
            for (int i = 0; i < count; i++)
            {
                cancel.ThrowIfCancellationRequested();
                uint flags = reader.ReadUInt32(), texture = reader.ReadUInt32();
                int vertexCount = reader.ReadInt32(), indexCount = reader.ReadInt32();
                bool maps = (flags & Maps) != 0;
                if (maps) source.Seek(36, SeekOrigin.Current);
                int sourceIndexCount = indexCount;
                var excludedRanges = excluded?.GetValueOrDefault(i) ?? [];
                foreach (var (_, countFaces) in excludedRanges) indexCount -= countFaces * 3;
                if (indexCount < 0) throw new InvalidDataException("HPR model face range.");
                if (indexCount == 0)
                {
                    source.Seek(vertexCount * (20L + (maps ? 8 : 0)) + sourceIndexCount * 4L, SeekOrigin.Current);
                    continue;
                }
                uint layer = flags & 0xFFu;
                // Only ground layers place the warp seat. Roofs, backdrop panels and
                // props put the target metres above the road, which left the vehicle
                // falling and the camera inside the geometry.
                bool ground = layer is 0u or 1u or 10u;
                writer.Write(layer);
                writer.Write(texture);
                writer.Write(vertexCount);
                writer.Write(indexCount);
                for (int v = 0; v < vertexCount; v++)
                {
                    float x = reader.ReadSingle(), y = reader.ReadSingle(), z = reader.ReadSingle();
                    float u = reader.ReadSingle(), w = reader.ReadSingle();
                    if (maps) source.Seek(8, SeekOrigin.Current);
                    writer.Write(x); writer.Write(z); writer.Write(-y);
                    writer.Write(u); writer.Write(w);
                    minX = Math.Min(minX, x); maxX = Math.Max(maxX, x);
                    minY = Math.Min(minY, y); maxY = Math.Max(maxY, y); minZ = Math.Min(minZ, z); maxZ = Math.Max(maxZ, z);
                    if (ground && centre != null)
                    {
                        // The section centre can sit off the road, so widen the search
                        // until a ground-layer vertex is found instead of dropping to minY.
                        float dx0 = Math.Abs(x - centre[0]), dz0 = Math.Abs(z - centre[1]);
                        if (dx0 <= 48f && dz0 <= 48f) seat48 = Math.Max(seat48, y);
                        // Prefer an actual road surface for the warp seat.
                        if (layer == 1u && dx0 <= 512f && dz0 <= 512f) road512 = Math.Max(road512, y);
                        if (layer == 1u && dx0 <= 128f && dz0 <= 128f) road128 = Math.Max(road128, y);
                        if (dx0 <= 128f && dz0 <= 128f) seat128 = Math.Max(seat128, y);
                        if (dx0 <= 512f && dz0 <= 512f) seat512 = Math.Max(seat512, y);
                    }
                        seatY = Math.Max(seatY, y);
                }
                int consumed = 0;
                foreach (var (first, countFaces) in excludedRanges)
                {
                    if (first * 3 < consumed || (first + countFaces) * 3 > sourceIndexCount)
                        throw new InvalidDataException("HPR model face range.");
                    while (consumed < first * 3) { writer.Write(reader.ReadUInt32()); consumed++; }
                    source.Seek(countFaces * 12L, SeekOrigin.Current);
                    consumed += countFaces * 3;
                }
                while (consumed < sourceIndexCount) { writer.Write(reader.ReadUInt32()); consumed++; }
                if (texture != 0) used.Add(texture);
                batches++; vertices += vertexCount; indices += indexCount;
            }
            writer.Flush();
            raw.Position = 0;
            var buffer = raw.ToArray();
            BitConverter.GetBytes(batches).CopyTo(buffer, 0);
            raw = new MemoryStream(buffer);
        }
        foreach (uint texture in used)
        {
            string file = Path.Combine(textures, texture + ".texture");
            if (!File.Exists(file)) throw new InvalidDataException($"テクスチャ {texture:X8} が抽出結果にありません。");
        }
        using (var archive = new ZipArchive(File.Create(package), ZipArchiveMode.Create))
        {
            using (var entry = archive.CreateEntry("mesh.bin", CompressionLevel.Fastest).Open()) raw.CopyTo(entry);
            using (var entry = archive.CreateEntry("placement.json").Open())
            {
                var manifest = new Dictionary<string, object>
                {
                    ["schema"] = 1, ["assembly"] = id,
                    ["position"] = translation ?? new[] { 0f, 0f, 0f },
                    ["angles"] = new[] { 0f, 0f, 0f }, ["scale"] = 1f, ["separateVisual"] = false,
                    ["cellSize"] = cellSize,
                    // A shared translation keeps every page of the district aligned.
                    ["pivot"] = new[] { 0f, 0f, 0f },
                };
                // Every assembly registers its own seat point; the stock runtime walks
                // this list in package order when Del is pressed.
                // The extractor writes a road-segment hint when it can; prefer it so the
                // warp lands on a drivable road instead of a cliff hollow.
                float[]? hint = null;
                string hintFile = Path.ChangeExtension(mesh, ".seat.json");
                if (File.Exists(hintFile))
                    try { hint = JsonSerializer.Deserialize<float[]>(File.ReadAllText(hintFile)); } catch { hint = null; }
                float seatX = (flatSeat != null ? flatSeat[0] : hint != null && hint.Length == 3 ? hint[0] : centre != null ? centre[0] : (minX + maxX) * .5f) + (translation?[0] ?? 0f);
                float seatZ = (flatSeat != null ? flatSeat[2] : hint != null && hint.Length == 3 ? hint[2] : centre != null ? centre[1] : (minZ + maxZ) * .5f) + (translation?[2] ?? 0f);
                // The ground-layer sampling of the page keeps the seat on the road surface.
                // The mesh ground layer is what is drawn; the contact data can belong to a
                // lower level (tunnel). Prefer the mesh surface for the seat.
                seatY = road128 > float.MinValue ? road128 : road512 > float.MinValue ? road512
                    : seat48 > float.MinValue ? seat48 : seat128 > float.MinValue ? seat128 : seat512 > float.MinValue ? seat512 : seatY;
                float seatYHint = flatSeat != null ? flatSeat[1]
                    : (hint != null && hint.Length == 3 && float.IsFinite(hint[1]) ? hint[1] : float.MinValue);
                float groundY = seatYHint > float.MinValue ? seatYHint
                    : (float.IsFinite(seatY) && seatY > float.MinValue ? seatY : minY);
                manifest["safehouse"] = new[] { seatX, groundY + 1.2f + (translation?[1] ?? 0f), seatZ };
                manifest["safehouseForward"] = new[] { 0f, 1f };
                if (addon != null)
                {
                    manifest["position"] = addon.AssemblyPosition;
                    manifest["pivot"] = addon.AssemblyPivot;
                    manifest["angles"] = new[] { 0f, 0f, -addon.Placement.Rotation };
                    manifest["scale"] = addon.Placement.Scale;
                    manifest["hprProjectPlacement"] = addon.Id;
                    manifest.Remove("safehouse");
                    manifest.Remove("safehouseForward");
                }
                JsonSerializer.Serialize(entry, manifest);
            }
            using (var entry = archive.CreateEntry("collision.bin").Open())
            {
                if (!noCollision && (addon == null || File.Exists(Path.ChangeExtension(mesh, ".contacts.bin"))))
                {
                    string native = Path.ChangeExtension(mesh, ".contacts.bin");
                    var collision = File.Exists(native) ? BuildNativeCollision(native, cancel, centre) : BuildCollision(mesh, cancel);
                    entry.Write(collision);
                }
            }
            using (var entry = archive.CreateEntry("carp.json").Open()) entry.Write("[]"u8);
            foreach (uint texture in used)
            {
                cancel.ThrowIfCancellationRequested();
                archive.CreateEntryFromFile(Path.Combine(textures, texture + ".texture"), $"textures/{texture:x8}.bin",
                    addon == null ? CompressionLevel.Optimal : CompressionLevel.NoCompression);
            }
        }
        return new { id, batches, vertices, triangles = indices / 3, textures = used.Count,
            seat = float.IsFinite(seatY) ? seatY : minY, meshMinY = minY, meshMaxY = maxY, minY, maxY };
    }

    // A source section can span 12-16 km, which no MW page can stream. Split the
    // section mesh into cell-sized pieces so each assembly becomes a normal page,
    // keeping the material grouping and (when present) the native contacts.
    private static List<(string Package, object Stats)> SplitSection(string mesh, string textures,
        string workDir, string id, float[]? translation, float[]? centre, int cellSize, bool noCollision,
        CancellationToken cancel)
    {
        const int vertexStride = 20;
        var batches = new List<(uint Flags, uint Texture, byte[] Maps, List<(float X, float Y, float Z, byte[] Bytes)> Vertices, List<uint> Indices)>();
        // Backdrop and sky shells make the camera sit inside a wall at this scale,
        // so the extractor marks their batches for exclusion.
        var skipBatches = new HashSet<int>();
        string skipFile = Path.ChangeExtension(mesh, ".skip.json");
        if (File.Exists(skipFile))
            try { foreach (int b in JsonSerializer.Deserialize<int[]>(File.ReadAllText(skipFile)) ?? Array.Empty<int>()) skipBatches.Add(b); } catch { }
        using (var source = File.OpenRead(mesh))
        using (var reader = new BinaryReader(source))
        {
            int count = reader.ReadInt32();
            for (int i = 0; i < count; i++)
            {
                int batchOrdinal = i;
                uint flags = reader.ReadUInt32();
                uint texture = reader.ReadUInt32();
                int vertexCount = reader.ReadInt32(), indexCount = reader.ReadInt32();
                bool maps = (flags & 0x80000000u) != 0;
                byte[] mapsBytes = maps ? reader.ReadBytes(36) : Array.Empty<byte>();
                int stride = maps ? 28 : 20;
                var vertices = new List<(float, float, float, byte[])>(vertexCount);
                for (int v = 0; v < vertexCount; v++)
                {
                    byte[] raw = reader.ReadBytes(stride);
                    float x = BitConverter.ToSingle(raw, 0), y = BitConverter.ToSingle(raw, 4), z = BitConverter.ToSingle(raw, 8);
                    vertices.Add((x, y, z, raw));
                }
                var indices = new List<uint>(indexCount);
                for (int k = 0; k < indexCount; k++) indices.Add(reader.ReadUInt32());
                if (!skipBatches.Contains(batchOrdinal)) batches.Add((flags, texture, mapsBytes, vertices, indices));
            }
        }
        var result = new List<(string, object)>();
        cancel.ThrowIfCancellationRequested();
        // Bin triangles by the cell of their centroid; vertices are re-indexed per cell.
        var cells = new Dictionary<(int X, int Z), List<(int Batch, int K)>>();
        for (int batchIndex = 0; batchIndex < batches.Count; batchIndex++)
        {
            var batch = batches[batchIndex];
            for (int k = 0; k + 2 < batch.Indices.Count; k += 3)
            {
                uint a = batch.Indices[k], b = batch.Indices[k + 1], c = batch.Indices[k + 2];
                if (a >= batch.Vertices.Count || b >= batch.Vertices.Count || c >= batch.Vertices.Count) continue;
                float cx = (batch.Vertices[(int)a].X + batch.Vertices[(int)b].X + batch.Vertices[(int)c].X) / 3f;
                float cz = (batch.Vertices[(int)a].Z + batch.Vertices[(int)b].Z + batch.Vertices[(int)c].Z) / 3f;
                var key = ((int)Math.Floor(cx / cellSize), (int)Math.Floor(cz / cellSize));
                if (!cells.TryGetValue(key, out var list)) cells[key] = list = new List<(int, int)>();
                list.Add((batchIndex, k));
            }
        }
        foreach (var (cell, ranges) in cells)
        {
            cancel.ThrowIfCancellationRequested();
            if (ranges.Count == 0) continue;
            string piece = Path.Combine(workDir, $"{id}-{cell.X}_{cell.Z}.mesh");
            var cellCentre = new[] { (cell.X + .5f) * cellSize, 0f, (cell.Z + .5f) * cellSize };
            var groups = new List<(uint Flags, uint Texture, byte[] Maps, List<byte[]> Vertices, List<uint> Indices)>();
            for (int batchIndex = 0; batchIndex < batches.Count; batchIndex++)
            {
                var batch = batches[batchIndex];
                var remap = new Dictionary<uint, uint>();
                var verts = new List<byte[]>();
                var indices = new List<uint>();
                foreach (var (rangeBatch, k) in ranges)
                {
                    if (rangeBatch != batchIndex) continue;
                    for (int n = 0; n < 3; n++)
                    {
                        uint index = batch.Indices[k + n];
                        if (!remap.TryGetValue(index, out uint mapped))
                        {
                            mapped = (uint)verts.Count;
                            remap[index] = mapped;
                            verts.Add(batch.Vertices[(int)index].Bytes);
                        }
                        indices.Add(mapped);
                    }
                }
                if (indices.Count != 0) groups.Add((batch.Flags, batch.Texture, batch.Maps, verts, indices));
            }
            using (var output = File.Create(piece))
            using (var writer = new BinaryWriter(output))
            {
                writer.Write(groups.Count);
                foreach (var group in groups)
                {
                    writer.Write(group.Flags);
                    writer.Write(group.Texture);
                    writer.Write(group.Vertices.Count);
                    writer.Write(group.Indices.Count);
                    if (group.Maps.Length == 36) writer.Write(group.Maps);
                    foreach (byte[] bytes in group.Vertices) writer.Write(bytes);
                    foreach (uint index in group.Indices) writer.Write(index);
                }
            }
            WriteCellContacts(mesh, piece, cell, cellSize);
            string package = Path.Combine(workDir, $"{id}-{cell.X}_{cell.Z}.zlassembly");
            // Only native contacts are a trustworthy floor. Cells without them would
            // otherwise synthesise km-scale collision from decorative meshes and blow
            // the bank budget, so they ship without collision.
            bool cellHasContacts = File.Exists(Path.ChangeExtension(piece, ".contacts.bin"));
            var stats = WriteAssembly(piece, textures, package, $"{id}-{cell.X}_{cell.Z}", translation,
                cellCentre, cellSize, false, noCollision || !cellHasContacts, cancel);
            result.Add((package, stats));
        }
        return result;
    }

    // Contacts drive the MW collision bank; a cell keeps only the faces whose
    // centroid falls inside it, so collision stays aligned with the drawn page.
    private static void WriteCellContacts(string mesh, string piece, (int X, int Z) cell, int cellSize)
    {
        string native = Path.ChangeExtension(mesh, ".contacts.bin");
        string target = Path.ChangeExtension(piece, ".contacts.bin");
        if (!File.Exists(native)) return;
        using var source = File.OpenRead(native);
        using var reader = new BinaryReader(source);
        int faces = reader.ReadInt32();
        var kept = new List<byte[]>(faces);
        for (int i = 0; i < faces; i++)
        {
            byte[] raw = reader.ReadBytes(44);
            float ax = BitConverter.ToSingle(raw, 0), az = BitConverter.ToSingle(raw, 8);
            float bx = BitConverter.ToSingle(raw, 12), bz = BitConverter.ToSingle(raw, 20);
            float cx = BitConverter.ToSingle(raw, 24), cz = BitConverter.ToSingle(raw, 32);
            float mx = (ax + bx + cx) / 3f, mz = (az + bz + cz) / 3f;
            if ((int)Math.Floor(mx / cellSize) != cell.X || (int)Math.Floor(mz / cellSize) != cell.Z) continue;
            kept.Add(raw);
        }
        if (kept.Count == 0) return;
        using var output = File.Create(target);
        using var writer = new BinaryWriter(output);
        writer.Write(kept.Count);
        foreach (byte[] raw in kept) writer.Write(raw);
    }
    // The module contract writes into the empty --output work folder, so the package is
    // laid out ready to copy into a game root instead of being zipped.
    private static void WriteAppendedWorld(string staging, string output)
    {
        Directory.CreateDirectory(output);
        foreach (string file in Directory.GetFiles(staging, "*", SearchOption.AllDirectories))
        {
            string relative = Path.GetRelativePath(staging, file);
            string destination = Path.Combine(output, relative);
            Directory.CreateDirectory(Path.GetDirectoryName(destination)!);
            File.Copy(file, destination, true);
        }
        File.WriteAllText(Path.Combine(output, "append-report.json"),
            "{\"schema\":1,\"mode\":\"appended-world\"}");
    }    private static void WritePackage(string staging, JsonElement report, string output, List<object> stats,
        int cellSize, string targetLayout, bool nativeContacts, CancellationToken cancel)
    {
        string? loader = Environment.GetEnvironmentVariable("ZL_MW_STOCK_LOADER");
        if (loader is { Length: > 0 } && !File.Exists(loader)) loader = null;
        Directory.CreateDirectory(output);
        string port = Path.Combine(output, Port.Replace('/', Path.DirectorySeparatorChar));
        foreach (string file in Directory.EnumerateFiles(staging, "*", SearchOption.AllDirectories))
        {
            cancel.ThrowIfCancellationRequested();
            string destination = Path.Combine(port, Path.GetRelativePath(staging, file));
            Directory.CreateDirectory(Path.GetDirectoryName(destination)!);
            File.Copy(file, destination, true);
        }
        // The stock Rockport runtime always reads the road override receipt. Seacrest
        // keeps the original roads, so the override is byte-identical to the base.
        byte[] baseRoads = Files.ReadFile(targetLayout, 32 << 20);
        string roadsHash = System.Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(baseRoads)).ToLowerInvariant();
        string update = Path.Combine(output, "update", "TRACKS");
        Directory.CreateDirectory(update);
        File.WriteAllBytes(Path.Combine(update, "L2RA.BUN"), baseRoads);
        File.WriteAllText(Path.Combine(port, "road-overlay.json"), JsonSerializer.Serialize(new
        {
            schema = 1, build = report.GetProperty("buildId").GetString(), chunk = 0, end = 0, added = 0,
            edits = Array.Empty<int[]>(), result = roadsHash,
        }));
        if (loader != null) File.Copy(loader, Path.Combine(output, "ZL.World.Loader.asi"), true);
        var summary = new { target = "mw", mode = "hpr-stock-package", source = "hpr", cellSize,
            pages = report.GetProperty("pages").GetInt32(), triangles = report.GetProperty("triangles").GetInt32(),
            buildId = report.GetProperty("buildId").GetString(), loader = loader != null, assemblies = stats,
            collision = report.GetProperty("collision"),
            contacts = nativeContacts ? "criterion-native" : "mesh-derived",
            missing = nativeContacts ? Array.Empty<string>() : new[] { "native-physics-conversion" } };
        File.WriteAllText(Path.Combine(output, "export-report.json"), JsonSerializer.Serialize(summary));
        File.WriteAllText(Path.Combine(output, "導入方法.txt"),
            "Hot Pursuit Remastered (Seacrest) → Most Wanted (2005)\n" +
            "この世代を含む検証用ゲームフォルダーを使用してください。\n" +
            "ゲーム終了後、既存の ZL.StockRockport フォルダーを退避してから展開します。\n" +
            (loader == null ? "ZL.World.Loader.asi は別途配置してください。\n" : "") +
            "\n", new UTF8Encoding(false));
    }
}
