using System.IO.Compression;
using System.Text;
using System.Text.Json;

namespace ZL;

internal sealed record SourceData(string Name, byte[] Bytes);
internal static class Files
{
    internal const int MaxSource = 768 * 1024 * 1024;
    internal const int MaxScene = 128 * 1024 * 1024;
    public static byte[] ReadFile(string path, int max)
    {
        using var input = File.OpenRead(path);
        if (input.Length > max) throw new InvalidDataException("ファイルがサイズ上限を超えています。");
        var data = new byte[(int)input.Length]; input.ReadExactly(data); return data;
    }
    public static void Atomic(string path, Action<Stream> write)
    {
        string temporary = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try {
            using (var stream = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write, FileShare.None)) { write(stream); stream.Flush(true); }
            File.Move(temporary, path, true);
        } finally { if (File.Exists(temporary)) File.Delete(temporary); }
    }
    public static void Save(string path, string scene, SourceData? source, MwSource? mw = null)
    {
        byte[] document = Encoding.UTF8.GetBytes(scene);
        if (document.Length > MaxScene) throw new InvalidDataException("シーンがサイズ上限を超えています。");
        Atomic(path, output => {
            using var archive = new ZipArchive(output, ZipArchiveMode.Create, true);
            using (var dest = archive.CreateEntry("scene.json").Open()) dest.Write(document);
            if (mw != null)
            {
                using var dest = archive.CreateEntry("source/mw-stream.json").Open();
                JsonSerializer.Serialize(dest, mw);
            }
            if (source == null) return;
            using (var dest = archive.CreateEntry("source/name").Open()) dest.Write(Encoding.UTF8.GetBytes(source.Name));
            using (var dest = archive.CreateEntry("source/original", CompressionLevel.Fastest).Open()) dest.Write(source.Bytes);
        });
    }
    public static (string scene, SourceData? source, MwSource? mw) Open(string path)
    {
        using var zip = ZipFile.OpenRead(path);
        byte[] Read(string name, int limit)
        {
            var entry = zip.GetEntry(name) ?? throw new InvalidDataException($"欠落した項目 {name}");
            if (entry.Length > limit) throw new InvalidDataException("サイズ上限を超えています。");
            var data = new byte[(int)entry.Length]; using var input = entry.Open(); input.ReadExactly(data); return data;
        }
        var scene = Encoding.UTF8.GetString(Read("scene.json", MaxScene));
        SourceData? source = zip.GetEntry("source/name") == null ? null : new(Encoding.UTF8.GetString(Read("source/name",1024)), Read("source/original", MaxSource));
        var mw = zip.GetEntry("source/mw-stream.json") == null ? null :
            JsonSerializer.Deserialize<MwSource>(Read("source/mw-stream.json", 32768));
        return (scene, source, MwSceneryLayerPolicy.OpenProject(mw, scene));
    }
    public static MwSource? WorldReference(string path)
    {
        using var zip=ZipFile.OpenRead(path);
        var entry=zip.GetEntry("source/mw-stream.json");
        if(entry==null)return null;
        if(entry.Length>32768)throw new InvalidDataException("ワールド参照が無効です。");
        using var input=entry.Open();return JsonSerializer.Deserialize<MwSource>(input);
    }

    public static object Frs(byte[] data, string? pageName = null)
    {
        using var stream = new MemoryStream(data, false);
        using var reader = new BinaryReader(stream, Encoding.UTF8);
        if (reader.ReadUInt32() != 0x57535246 || reader.ReadUInt32() != 1) throw new InvalidDataException("FRSW v1 のファイルを指定してください。");
        uint count = reader.ReadUInt32();
        if (count > 100000) throw new InvalidDataException("FRS 項目数が範囲外です。");
        List<string> roads = new();
        List<string> entries = new();
        for (int i = 0; i < count; i++)
        {
            uint len = reader.ReadUInt32();
            if (len > 16384 || stream.Length-stream.Position < len+8) throw new InvalidDataException("FRS 項目名が破損しています。");
            string name = Encoding.UTF8.GetString(reader.ReadBytes((int)len));
            ulong size = reader.ReadUInt64();
            if (size > (ulong)(stream.Length-stream.Position)) throw new InvalidDataException("FRS 項目が途中で切れています。");
            int at = (int)stream.Position;
            if (pageName != null && name == pageName && name.EndsWith(".w2p",StringComparison.OrdinalIgnoreCase)) {
                if(size>64*1024*1024)throw new InvalidDataException("セクションがサイズ上限を超えています。");
                return Convert.ToBase64String(data,at,(int)size);
            }
            if (pageName == null && size >= 10 && data.AsSpan(at,9).SequenceEqual("FRSROADS "u8))
                roads.Add(Encoding.UTF8.GetString(data,at,(int)size));
            entries.Add(name);
            stream.Position += (long)size;
        }
        if (stream.Position != stream.Length) throw new InvalidDataException("FRS 末尾が一致しません。");
        if(pageName!=null)throw new InvalidDataException("指定したセクションがありません。");
        return new { roads, entries };
    }
}
