using System.Buffers.Binary;
using System.Numerics;
using System.Text;

namespace ZL;

internal sealed partial class W2cPack
{
    // Packed draw ownership is an OVERLAP GROUP, not a scenery instance.
    // Recover identity by joining original model triangles and placements to
    // the exact packed triangles. Ambiguous coincident objects are not guessed.
    internal sealed record SelectionOwner(uint Model,string Name,string Instance);
    private static string SelectionPoint(Vector3 p) => $"{Math.Round(p.X*256)},{Math.Round(p.Y*256)},{Math.Round(p.Z*256)}";
    private static string SelectionTriangle(uint texture,Vector3 a,Vector3 b,Vector3 c)
    {
        string[] points=[SelectionPoint(a),SelectionPoint(b),SelectionPoint(c)];Array.Sort(points,StringComparer.Ordinal);
        return texture+":"+string.Join('/',points);
    }
    internal MwWorld.SceneryLayerRun[] AuditSceneryLayers(int section)
    {
        if(!pages.TryGetValue(section,out var pageAsset))return [];
        if(!scenes.TryGetValue(section,out var sceneAsset))return PackedModelSelection.Read(Hex(index.AsSpan(pageAsset.Offset+88,32)))
            .Select(AutomaticSelectionLayer).ToArray();
        byte[] scene=Read(sceneAsset),page=Read(pageAsset);
        Check(scene.Length>=32&&scene.AsSpan(0,8).SequenceEqual("W2SSCNE1"u8)&&
            scene.Length==32+72L*U(scene,20)+96L*U(scene,24),"モデル選択の配置情報");
        Check(page.Length>=256&&page.AsSpan(0,8).SequenceEqual("W2GPAGE2"u8),"モデル選択のページ");
        int infos=checked((int)U(scene,20)),instances=checked((int)U(scene,24)),instanceAt=32+72*infos;
        Check(infos<=100000&&instances<=1000000,"モデル選択の配置数");
        var triangles=new Dictionary<string,SelectionOwner?>();
        var modelCache=new Dictionary<uint,byte[]>();int sourceFaces=0;
        for(int ordinal=0;ordinal<instances;ordinal++)
        {
            int at=instanceAt+96*ordinal;
            // W2C/World and Undercover retain different original instance ABIs.
            foreach(int indexOffset in new[]{84,30})
            {
                int info=BinaryPrimitives.ReadInt16LittleEndian(scene.AsSpan(at+indexOffset));
                if(info<0||info>=infos)continue;
                int start=32+72*info;
                string name=Encoding.ASCII.GetString(scene,start,24).TrimEnd('\0');
                if(string.IsNullOrWhiteSpace(name)||name.Any(char.IsControl))continue;
                string placementName=modelNames.GetValueOrDefault(U(scene,start+24),name);
                var transform=new Matrix4x4(F(scene,at+44),F(scene,at+48),F(scene,at+52),0,
                    F(scene,at+56),F(scene,at+60),F(scene,at+64),0,F(scene,at+68),F(scene,at+72),F(scene,at+76),0,
                    F(scene,at+32),F(scene,at+36),F(scene,at+40),1);
                var seenModels=new HashSet<uint>();
                for(int lod=0;lod<4;lod++)
                {
                    uint model=U(scene,start+24+4*lod);
                    if(!seenModels.Add(model))continue;
                    if(!models.TryGetValue(model,out var asset))continue;
                    if(!modelCache.TryGetValue(model,out var data))modelCache[model]=data=Read(asset);
                    Check(data.Length>=256&&data.AsSpan(0,8).SequenceEqual("W2SGPU1\0"u8),"モデル選択のモデル");
                    int materials=checked((int)U(data,20)),clusters=checked((int)U(data,24)),table=checked((int)Q(data,72));
                    Check(materials<=4096&&clusters<=4096&&table==256+96*materials&&table+96L*clusters<=data.Length,"モデル選択のメッシュ表");
                    var owner=new SelectionOwner(model,placementName,$"{section}:{ordinal}");
                    for(int j=0;j<clusters;j++)
                    {
                        int row=table+96*j,material=checked((int)U(data,row+4)),vc=checked((int)U(data,row+8)),ic=checked((int)U(data,row+12));
                        int vo=checked((int)Q(data,row+16)),io=checked((int)Q(data,row+24));
                        Check(material<materials&&vc<=65535&&ic%3==0&&vo>=0&&io>=0&&vo+40L*vc<=data.Length&&io+2L*ic<=data.Length,"モデル選択のモデル範囲");
                        uint texture=U(data,256+96*material+16);
                        Vector3 Point(int index){int n=BinaryPrimitives.ReadUInt16LittleEndian(data.AsSpan(io+2*index));Check(n<vc,"モデル選択の頂点");int p=vo+40*n;return Vector3.Transform(new(F(data,p),F(data,p+4),F(data,p+8)),transform);}
                        for(int face=0;face<ic;face+=3)
                        {
                            Check(++sourceFaces<=4000000,"モデル選択の三角形数");
                            var a=Point(face);var b=Point(face+1);var c=Point(face+2);
                            if(!float.IsFinite(a.X+a.Y+a.Z+b.X+b.Y+b.Z+c.X+c.Y+c.Z))continue;
                            foreach(var shift in new[]{Vector3.Zero,new Vector3(-6016,546,0)})
                            {
                                string key=SelectionTriangle(texture,a+shift,b+shift,c+shift);
                                if(!triangles.TryGetValue(key,out var prior))triangles[key]=owner;
                                else if(prior!=null&&(prior.Instance!=owner.Instance||prior.Name!=owner.Name))triangles[key]=null;
                            }
                        }
                    }
                }
            }
        }
        return MatchSelectionPage(section,(texture,a,b,c)=>triangles.GetValueOrDefault(SelectionTriangle(texture,a,b,c)));
    }
    internal MwWorld.SceneryLayerRun[] MatchSelectionPage(int section,Func<uint,Vector3,Vector3,Vector3,SelectionOwner?> lookup)
    {
        byte[] page=Read(pages[section]);
        var result=new List<MwWorld.SceneryLayerRun>();
        int count=checked((int)U(page,20)),draws=checked((int)U(page,32)),spans=checked((int)U(page,40));
        int drawAt=checked((int)Q(page,64)),spanAt=checked((int)Q(page,72));
        Check(count<=65536&&draws<=1000000&&spans<=1000000&&256+128L*count<=page.Length&&drawAt>=256&&drawAt+128L*draws<=page.Length&&spanAt>=256&&spanAt+32L*spans<=page.Length,"モデル選択のページ範囲");
        var textures=new Dictionary<int,List<(int First,int Count,uint Texture)>>();
        for(int j=0;j<spans;j++)
        {
            int at=spanAt+32*j,draw=checked((int)U(page,at)),cluster=checked((int)U(page,at+4));
            Check(draw<draws&&cluster<count,"モデル選択の描画範囲");
            if(!textures.TryGetValue(cluster,out var ranges))textures[cluster]=ranges=[];
            ranges.Add((checked((int)U(page,at+16)),checked((int)U(page,at+12)),U(page,drawAt+128*draw+4)));
        }
        for(int cluster=0;cluster<count;cluster++)
        {
            int at=256+128*cluster,offset=checked((int)Q(page,at)),stored=checked((int)Q(page,at+8)),size=checked((int)Q(page,at+16));
            int vc=checked((int)U(page,at+24)),ic=checked((int)U(page,at+28));uint codec=U(page,at+36);
            Check(size is >0 and <=1048576&&stored is >0 and <=1048576&&offset>=0&&offset<=page.Length-stored&&vc<=65535&&ic%3==0&&40L*vc+2L*ic<=size,"モデル選択のクラスタ範囲");
            byte[] raw=codec==1?SelectionLz4(page.AsSpan(offset,stored),size):page.AsSpan(offset,stored).ToArray();
            Check(codec<=1&&raw.Length==size,"モデル選択のクラスタ長");
            if(!textures.TryGetValue(cluster,out var ranges))continue;
            foreach(var range in ranges)
            {
                Check(range.First>=0&&range.Count>0&&range.First%3==0&&range.Count%3==0&&range.First<=ic-range.Count,"モデル選択の面範囲");
                SelectionOwner? active=null;int first=0,n=0;
                void Flush(){if(active!=null&&n>0)result.Add(AutomaticSelectionLayer(new(active.Model,active.Name,range.Texture,"","",first,n,[],false,active.Instance,"",Cluster:cluster)));}
                Vector3 Point(int index){int v=BinaryPrimitives.ReadUInt16LittleEndian(raw.AsSpan(40*vc+2*index));Check(v<vc,"モデル選択のクラスタ頂点");int p=40*v;return new(F(raw,p),F(raw,p+4),F(raw,p+8));}
                for(int face=range.First;face<range.First+range.Count;face+=3)
                {
                    var owner=lookup(range.Texture,Point(face),Point(face+1),Point(face+2));
                    if(active?.Instance!=owner?.Instance||active?.Name!=owner?.Name){Flush();active=owner;first=face/3;n=0;}
                    n++;
                }
                Flush();
            }
        }
        return [..result];
    }
    private MwWorld.SceneryLayerRun AutomaticSelectionLayer(MwWorld.SceneryLayerRun run)=>run with
    {AutomaticLayer=SelectionInspectionLayer(run)};
    private string SelectionInspectionLayer(MwWorld.SceneryLayerRun run)
    {
        var structural=MwWorld.ClassifyStructuralName(run.Name,TextureNames.GetValueOrDefault(run.Texture,""));
        if(structural is {} layer)return MwWorld.InspectBarrierLayer(run.Name,layer).ToString();
        return Enum.TryParse<MwWorld.Layer>(run.AutomaticLayer,out var automatic)
            ?MwWorld.InspectBarrierLayer(run.Name,automatic).ToString():run.AutomaticLayer;
    }
    internal static byte[] SelectionLz4(ReadOnlySpan<byte> input,int length)
    {
        var output=new byte[length];int i=0,j=0;
        while(i<input.Length)
        {
            int token=input[i++],literal=token>>4;
            if(literal==15){byte b;do{Check(i<input.Length,"LZ4 length");b=input[i++];literal=checked(literal+b);}while(b==255);}
            Check(literal<=input.Length-i&&literal<=length-j,"LZ4 literal");input.Slice(i,literal).CopyTo(output.AsSpan(j));i+=literal;j+=literal;if(i==input.Length)break;
            Check(i<=input.Length-2,"LZ4 offset");int distance=input[i]|input[i+1]<<8;i+=2;int count=(token&15)+4;
            if((token&15)==15){byte b;do{Check(i<input.Length,"LZ4 match length");b=input[i++];count=checked(count+b);}while(b==255);}
            Check(distance>0&&distance<=j&&count<=length-j,"LZ4 match");for(int n=0;n<count;n++,j++)output[j]=output[j-distance];
        }
        Check(j==length,"LZ4 decoded length");return output;
    }
}
