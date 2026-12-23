using System.IO.Compression;
using System.Reflection;

namespace ZL;

// Geometry-free provenance for shipped pages that omitted original models/scenes.
// The exact verified page digest is the key; page numbers or bounds are insufficient.
internal static class PackedModelSelection
{
    private static readonly Lazy<Dictionary<string,MwWorld.SceneryLayerRun[]>> Table=new(Load);
    internal static MwWorld.SceneryLayerRun[] Read(string digest)=>Table.Value.TryGetValue(digest,out var runs)?runs:
        throw new InvalidDataException("このワールドデータの世代に対応する単一モデル情報がありません。アプリを更新してください。");
    internal static IReadOnlyDictionary<string,MwWorld.SceneryLayerRun[]> Snapshot()=>Table.Value;
    private static Dictionary<string,MwWorld.SceneryLayerRun[]> Load()
    {
        using var source=Assembly.GetExecutingAssembly().GetManifestResourceStream("ZL.PackedModelSelection.gz");
        if(source==null)return [];
        using var gzip=new GZipStream(source,CompressionMode.Decompress);
        using var reader=new BinaryReader(gzip);
        if(reader.ReadString()!="ZLMS1")throw new InvalidDataException("Model selection table header");
        int pages=reader.ReadInt32(),total=0;
        if(pages is <0 or >10000)throw new InvalidDataException("Model selection table pages");
        var table=new Dictionary<string,MwWorld.SceneryLayerRun[]>();
        for(int i=0;i<pages;i++)
        {
            byte[] hash=reader.ReadBytes(32);int count=reader.ReadInt32();
            if(hash.Length!=32||count<0||(total=checked(total+count))>1000000)throw new InvalidDataException("Model selection table size");
            var rows=new MwWorld.SceneryLayerRun[count];
            for(int j=0;j<count;j++)
            {
                uint model=reader.ReadUInt32();string name=reader.ReadString(),instance=reader.ReadString();uint texture=reader.ReadUInt32();
                int cluster=reader.ReadInt32(),first=reader.ReadInt32(),faces=reader.ReadInt32();
                if(name.Length is 0 or >512||instance.Length is 0 or >128||name.Any(char.IsControl)||instance.Any(char.IsControl)||
                    cluster is <0 or >65535||first is <0 or >1000000||faces is <=0 or >1000000||first>1000000-faces)
                    throw new InvalidDataException("Model selection table run");
                rows[j]=new(model,name,texture,"","",first,faces,[],false,instance,"",Cluster:cluster);
            }
            if(!table.TryAdd(Convert.ToHexString(hash).ToLowerInvariant(),rows))throw new InvalidDataException("Duplicate model selection page");
        }
        if(gzip.ReadByte()!=-1)throw new InvalidDataException("Model selection table tail");
        return table;
    }
}
