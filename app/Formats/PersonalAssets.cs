using System.Buffers.Binary;
using System.Text;
using System.Text.Json.Nodes;

namespace ZL;

internal static class PersonalAssets
{
    private const int AssetLimit = 40 * 1024 * 1024;
    private const uint GlbMagic = 0x46546C67, GlbJson = 0x4E4F534A;
    private static readonly UTF8Encoding Utf8 = new(false, true);
    private static readonly HashSet<string> Models = new(StringComparer.OrdinalIgnoreCase) { ".glb", ".gltf", ".obj" };
    private static readonly Dictionary<string,string> ImageMime = new(StringComparer.OrdinalIgnoreCase)
    {
        [".png"]="image/png", [".jpg"]="image/jpeg", [".jpeg"]="image/jpeg", [".webp"]="image/webp",
        [".avif"]="image/avif", [".bmp"]="image/bmp", [".gif"]="image/gif"
    };
    private static readonly HashSet<string> TextureSlots = new(StringComparer.OrdinalIgnoreCase)
        { "map_kd", "map_ks", "map_ke", "norm", "map_bump", "bump", "disp", "map_d" };
    private static readonly Dictionary<string,int> TextureOptions = new(StringComparer.OrdinalIgnoreCase)
        { ["-bm"]=1, ["-mm"]=2, ["-s"]=3, ["-o"]=3 };

    public static object List()
    {
        string root = PersonalSettings.Assets;
        CheckOrdinaryPath(root);
        var options = new EnumerationOptions
            { RecurseSubdirectories = true, IgnoreInaccessible = true, AttributesToSkip = FileAttributes.ReparsePoint };
        return Directory.EnumerateFiles(root,"*",options)
            .Where(path => Models.Contains(Path.GetExtension(path)))
            .Select(path => new { id = Path.GetRelativePath(root,path).Replace('\\','/'), name = Path.GetFileNameWithoutExtension(path) })
            .OrderBy(item => item.name,StringComparer.CurrentCultureIgnoreCase)
            .ThenBy(item => item.id,StringComparer.OrdinalIgnoreCase).ToArray();
    }

    public static object Read(string? id)
    {
        string root = PersonalSettings.Assets;
        string path = Resolve(root,root,id ?? "");
        string extension = Path.GetExtension(path).ToLowerInvariant();
        if (!Models.Contains(extension)) throw new InvalidDataException("個人アセットは GLB、glTF、OBJ に対応しています。");
        var package = new AssetPackage(root);
        byte[] data = package.Read(path);
        string name = Path.GetFileNameWithoutExtension(path);
        if (extension == ".obj")
        {
            string text = Utf8.GetString(data).TrimStart('\uFEFF');
            var materials = ObjMaterials(package,path,text);
            return new { name, format = "obj", data = Convert.ToBase64String(data), materials };
        }
        byte[] model = EmbedGltf(package,path,data,extension == ".glb");
        return new { name, format = "glb", data = Convert.ToBase64String(model) };
    }

    private static byte[] EmbedGltf(AssetPackage package,string path,byte[] data,bool binary)
    {
        int offset = 0, length = data.Length;
        if (binary)
        {
            if (data.Length < 20 || ReadUInt(data,0) != GlbMagic || ReadUInt(data,4) != 2 || ReadUInt(data,8) != data.Length ||
                ReadUInt(data,16) != GlbJson || ReadUInt(data,12) > data.Length-20 || (ReadUInt(data,12)&3) != 0)
                throw new InvalidDataException("個人アセットの GLB ヘッダーが無効です。");
            offset = 20;
            length = (int)ReadUInt(data,12);
        }
        var json = JsonNode.Parse(Utf8.GetString(data,offset,length).TrimStart('\uFEFF'))?.AsObject()
            ?? throw new InvalidDataException("個人アセットの glTF データが無効です。");
        if (json["asset"]?["version"]?.GetValue<string>() != "2.0")
            throw new InvalidDataException("個人アセットの glTF バージョンは 2.0 を指定してください。");
        bool changed = false;
        foreach (string collection in new[] { "buffers", "images" })
        {
            if (json[collection] is not JsonArray entries) continue;
            foreach (var entry in entries)
            {
                if (entry?["uri"] is not JsonNode uriNode) continue;
                string uri = uriNode.GetValue<string>();
                if (uri.StartsWith("data:",StringComparison.OrdinalIgnoreCase)) continue;
                entry["uri"] = package.DataUri(path,Uri.UnescapeDataString(uri),collection == "images");
                changed = true;
            }
        }
        if (binary && !changed) return data;

        byte[] encoded = Utf8.GetBytes(json.ToJsonString());
        int aligned = (encoded.Length + 3) & ~3;
        var suffix = data.AsSpan(offset+length);
        var output = new byte[checked(20 + aligned + suffix.Length)];
        WriteUInt(output,0,GlbMagic);
        WriteUInt(output,4,2);
        WriteUInt(output,8,(uint)output.Length);
        WriteUInt(output,12,(uint)aligned);
        WriteUInt(output,16,GlbJson);
        encoded.CopyTo(output,20);
        output.AsSpan(20+encoded.Length,aligned-encoded.Length).Fill(32);
        suffix.CopyTo(output.AsSpan(20+aligned));
        return output;
    }

    private static string[] ObjMaterials(AssetPackage package,string path,string obj)
    {
        var materials = new List<string>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (string line in Lines(obj))
        {
            var (key,value) = SplitDirective(line);
            if (!key.Equals("mtllib",StringComparison.OrdinalIgnoreCase) || value.Length == 0) continue;
            string reference = value.Trim('"');
            string material = package.Reference(path,reference);
            foreach (string candidate in File.Exists(material) ? [material] : MaterialNames(reference).Select(name => package.Reference(path,name)))
            {
                if (!seen.Add(candidate)) continue;
                if (!Path.GetExtension(candidate).Equals(".mtl",StringComparison.OrdinalIgnoreCase))
                    throw new InvalidDataException("OBJ の関連ファイルは MTL を指定してください。");
                var prepared = new StringBuilder();
                foreach (string materialLine in Lines(Utf8.GetString(package.Read(candidate)).TrimStart('\uFEFF')))
                {
                    var (directive,tail) = SplitDirective(materialLine);
                    if (directive.Length == 0 || directive[0]=='#') continue;
                    prepared.Append(directive).Append(' ');
                    if (TextureSlots.Contains(directive))
                    {
                        var (flags,texture) = TextureReference(tail);
                        if (flags.Length > 0) prepared.Append(flags).Append(' ');
                        prepared.Append(package.DataUri(candidate,texture,image:true));
                    }
                    else prepared.Append(tail);
                    prepared.Append('\n');
                }
                materials.Add(prepared.ToString());
            }
        }
        return materials.ToArray();
    }

    private static IEnumerable<string> MaterialNames(string names)
    {
        int start = 0;
        foreach (string token in names.Split((char[]?)null,StringSplitOptions.RemoveEmptyEntries))
        {
            int end = names.IndexOf(token,start,StringComparison.Ordinal) + token.Length;
            if (!token.TrimEnd('"').EndsWith(".mtl",StringComparison.OrdinalIgnoreCase)) continue;
            yield return names[start..end].Trim().Trim('"');
            start = end;
        }
        if (start == 0 || names[start..].Trim().Length != 0)
            throw new InvalidDataException("OBJ の関連ファイルを読み込めません。");
    }

    private static (string Flags,string Texture) TextureReference(string value)
    {
        string tail = value.TrimStart();
        var flags = new List<string>();
        while (tail.StartsWith('-'))
        {
            var (flag,remainder) = SplitDirective(tail);
            if (!TextureOptions.TryGetValue(flag,out int count))
                throw new InvalidDataException("MTL のテクスチャ設定に対応していません。");
            flags.Add(flag.ToLowerInvariant());
            tail = remainder;
            for (int i=0;i<count;i++)
            {
                var (number,rest) = SplitDirective(tail);
                if (number.Length == 0) throw new InvalidDataException("MTL のテクスチャ設定が無効です。");
                flags.Add(number);
                tail = rest;
            }
        }
        return (string.Join(' ',flags),tail.Trim('"'));
    }

    private static (string Key,string Value) SplitDirective(string line)
    {
        string content = line.Trim();
        int end = content.IndexOfAny([' ', '\t']);
        return end < 0 ? (content,"") : (content[..end],content[(end+1)..].Trim());
    }

    private static IEnumerable<string> Lines(string text)
    {
        using var reader = new StringReader(text);
        while (reader.ReadLine() is { } line)
        {
            if (!line.EndsWith('\\')) { yield return line; continue; }
            var merged = new StringBuilder();
            while (line.EndsWith('\\'))
            {
                merged.Append(line.AsSpan(0,line.Length-1));
                line = reader.ReadLine() ?? "";
            }
            yield return merged.Append(line).ToString();
        }
    }

    private static string Resolve(string root,string basis,string reference)
    {
        if (string.IsNullOrWhiteSpace(reference) || Path.IsPathRooted(reference) || reference.Contains(':') ||
            reference.StartsWith('\\') || reference.StartsWith('/'))
            throw new InvalidDataException("個人アセットの関連ファイルは Assets 内に置いてください。");
        string relative = reference.Replace('\\',Path.DirectorySeparatorChar);
        string path = Path.GetFullPath(Path.Combine(basis,relative));
        string prefix = Path.TrimEndingDirectorySeparator(root)+Path.DirectorySeparatorChar;
        if (!path.StartsWith(prefix,StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("個人アセットの関連ファイルは Assets 内に置いてください。");
        return path;
    }

    private static void CheckOrdinaryPath(string path)
    {
        if ((File.GetAttributes(path)&FileAttributes.ReparsePoint) != 0)
            throw new InvalidDataException("個人アセットのリンク先ファイルは読み込めません。");
    }

    private sealed class AssetPackage(string root)
    {
        private readonly Dictionary<string,byte[]> files = new(StringComparer.OrdinalIgnoreCase);
        private int loaded;
        private int embedded;

        public byte[] Read(string path)
        {
            if (files.TryGetValue(path,out var existing)) return existing;
            CheckOrdinaryPath(root);
            string current = root;
            foreach (string part in Path.GetRelativePath(root,path).Split(Path.DirectorySeparatorChar))
            {
                current = Path.Combine(current,part);
                CheckOrdinaryPath(current);
            }
            byte[] data = Files.ReadFile(path,AssetLimit-loaded);
            loaded += data.Length;
            files.Add(path,data);
            return data;
        }

        public string Reference(string source,string reference) => Resolve(root,Path.GetDirectoryName(source)!,reference);

        public string DataUri(string source,string reference,bool image)
        {
            string mime = image ? ImageMime.GetValueOrDefault(Path.GetExtension(reference))
                ?? throw new InvalidDataException("個人アセットの画像形式に対応していません。") : "application/octet-stream";
            byte[] data = Read(Reference(source,reference));
            if (data.Length > AssetLimit-embedded) throw new InvalidDataException("ファイルがサイズ上限を超えています。");
            embedded += data.Length;
            return "data:"+mime+";base64,"+Convert.ToBase64String(data);
        }
    }

    private static uint ReadUInt(byte[] bytes,int offset) => BinaryPrimitives.ReadUInt32LittleEndian(bytes.AsSpan(offset));
    private static void WriteUInt(byte[] bytes,int offset,uint value) => BinaryPrimitives.WriteUInt32LittleEndian(bytes.AsSpan(offset),value);
}
