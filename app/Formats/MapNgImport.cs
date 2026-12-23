using System.Buffers.Binary;
using System.Text.Json;

namespace ZL;

internal static class MapNgImport
{
    private const int MaxMeshBytes = 90 << 20;

    public static object Read(string[] paths)
    {
        if (paths.Length > 32 || paths.Sum(path => new FileInfo(path).Length) > MaxMeshBytes)
            throw new InvalidDataException("MapNG の GLB は、一度に合計 90 MB 以内で取り込んでください。");
        return paths.Select(path =>
        {
            var bytes = Files.ReadFile(path, MaxMeshBytes);
            Validate(bytes);
            return new { name = Path.GetFileNameWithoutExtension(path), data = Convert.ToBase64String(bytes) };
        }).ToArray();
    }

    private static void Validate(byte[] bytes)
    {
        if (bytes.Length < 20 || !bytes.AsSpan(0, 4).SequenceEqual("glTF"u8) ||
            BinaryPrimitives.ReadUInt32LittleEndian(bytes.AsSpan(4)) != 2 ||
            BinaryPrimitives.ReadUInt32LittleEndian(bytes.AsSpan(8)) != bytes.Length ||
            !bytes.AsSpan(16, 4).SequenceEqual("JSON"u8))
            throw new InvalidDataException("MapNG の詳細設定から GLB 形式で書き出してください。");
        uint length = BinaryPrimitives.ReadUInt32LittleEndian(bytes.AsSpan(12));
        if (length > bytes.Length - 20) throw new InvalidDataException("GLB のヘッダーが破損しています。");
        using var json = JsonDocument.Parse(bytes.AsMemory(20, (int)length));
        var root = json.RootElement;
        if (!root.TryGetProperty("meshes", out var meshes) || meshes.GetArrayLength() == 0)
            throw new InvalidDataException("GLB に 3D メッシュが含まれていません。");
        foreach (string field in new[] { "buffers", "images" })
            if (root.TryGetProperty(field, out var items))
                foreach (var item in items.EnumerateArray())
                    if (item.TryGetProperty("uri", out var uri) && uri.GetString()?.StartsWith("data:", StringComparison.Ordinal) != true)
                        throw new InvalidDataException("GLB にモデルとテクスチャをまとめて書き出してください。");
    }
}
