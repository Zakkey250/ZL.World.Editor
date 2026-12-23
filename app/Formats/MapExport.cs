using System.Buffers.Binary;
using System.IO.Compression;
using System.Text.Json;

namespace ZL;

internal static class MapExport
{
    public static void Write(string path,JsonElement input)
    {
        var size=input.GetProperty("size").GetInt32();
        var template=input.GetProperty("template").GetString();
        var bounds=input.GetProperty("bounds");
        var images=input.GetProperty("images").EnumerateObject().ToArray();
        if(size is not (512 or 1024 or 2048 or 4096)||images.Length is <1 or >2||
           template is not ("mw" or "ug2" or "carbon" or "undercover" or "world"))
            throw new InvalidDataException("マップの書き出し設定が無効です。");
        if(!(bounds.GetProperty("xMin").GetDouble()<bounds.GetProperty("xMax").GetDouble()&&
             bounds.GetProperty("zMin").GetDouble()<bounds.GetProperty("zMax").GetDouble()))
            throw new InvalidDataException("マップの座標範囲が無効です。");
        Files.Atomic(path,output=>{
            using var zip=new ZipArchive(output,ZipArchiveMode.Create,true);
            foreach(var image in images)
            {
                var name=image.Name switch {"world"=>"world-map.png","radar"=>"radar-map.png",_=>throw new InvalidDataException()};
                var encoded=image.Value.GetString()??"";
                if(encoded.Length>(24<<20))throw new InvalidDataException("PNG のサイズが上限を超えています。");
                byte[] png=Convert.FromBase64String(encoded);
                if(png.Length<33||!png.AsSpan(0,8).SequenceEqual(new byte[]{137,80,78,71,13,10,26,10})||
                   !png.AsSpan(12,4).SequenceEqual("IHDR"u8)||
                   BinaryPrimitives.ReadInt32BigEndian(png.AsSpan(16))!=size||
                   BinaryPrimitives.ReadInt32BigEndian(png.AsSpan(20))!=size)
                    throw new InvalidDataException("PNG の解像度を確認できません。");
                using var entry=zip.CreateEntry(name,CompressionLevel.NoCompression).Open();
                entry.Write(png);
            }
            using var metadata=zip.CreateEntry("map-coordinates.json").Open();
            JsonSerializer.Serialize(metadata,new { schema=1,template,width=size,height=size,
                imageRight="+X",imageDown="+Z",bounds });
        });
    }
}
