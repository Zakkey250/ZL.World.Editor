using System.Buffers.Binary;
using System.Globalization;
using System.Security.Cryptography;
using System.Text.Json;

namespace ZL;

internal sealed partial class W2cPack
{
    private static readonly string[] Names = ["L5RA.w2i", "STREAML5RA.w2d", "L5RA.w2m"];
    private readonly record struct Block(int Role, long Offset, int Length, int Digest);
    private readonly record struct Asset(int Offset, int Length, int First, int Blocks);
    internal sealed record Section(int id, string name, float x, float y, float z, int count, float[]? bounds,
        string region, bool backdrop, bool native = false);
    private readonly Dictionary<int, Asset> pages = [];
    private readonly Dictionary<uint, Asset> textures = [];
    private readonly Dictionary<uint, Asset> models = [];
    private readonly Dictionary<uint,string> modelNames = [];
    private readonly Dictionary<int,Asset> scenes = [];
    private readonly List<PanoramaPage> panoramas = [];
    private readonly Asset? coastal;
    private readonly Asset? collision;
    private readonly Asset? barrierMeshes;
    private readonly Dictionary<uint, uint> alpha = [];
    private readonly Block[] blocks;
    private readonly byte[] index;
    private readonly string[] files;
    private readonly long[] lengths;
    public List<Section> Sections { get; } = [];
    public Dictionary<uint,string> TextureNames { get; } = [];
    public Dictionary<long,TextureScroll> Scrolls { get; } = [];
    public Dictionary<long,TextureSequence> Sequences { get; } = [];
    public PackedWorldMotion[] Motions { get; }
    public VisibilityZone[] Zones { get; }
    public TunnelZone[] Tunnels { get; }
    public Dictionary<int,int[]> Overlaps { get; } = [];
    public Dictionary<uint,uint> RenderMaterials { get; } = [];
    public IReadOnlyList<PanoramaPage> Panoramas { get; }
    public JsonElement? CoastManifest { get; }
    public bool RockportHillside { get; }
    public BridgeVisibility? Bridge { get; }
    public string Build { get; }
    public string? CollisionSha { get; private set; }
    public bool HasBarriers => barrierMeshes.HasValue;

    private static InvalidDataException Invalid(string field) => new("W2C ワールドの " + field + " が無効です。");
    private static void Check(bool valid, string field) { if (!valid) throw Invalid(field); }
    private static uint U(ReadOnlySpan<byte> b, int o) => BinaryPrimitives.ReadUInt32LittleEndian(b[o..]);
    private static long Q(ReadOnlySpan<byte> b, int o) => BinaryPrimitives.ReadInt64LittleEndian(b[o..]);
    private static void Put(Span<byte> b,int o,uint n) => BinaryPrimitives.WriteUInt32LittleEndian(b[o..],n);
    private static string Hex(ReadOnlySpan<byte> b) => Convert.ToHexString(b).ToLowerInvariant();
    internal static string Digest(byte[] bytes) => Hex(SHA256.HashData(bytes));
    internal static string Digest(JsonElement parent, string name)
    {
        string? value = parent.GetProperty(name).GetString();
        if (value is not { Length: 64 } || value.Any(c => !(c is >= '0' and <= '9' or >= 'a' and <= 'f')))
            throw Invalid(name);
        return value;
    }

    internal W2cPack(string world, string build, string approvedIndex, string region, string quality,
        string? approvedBase = null)
    {
        files = Names.Select(name => Path.Combine(world, name)).ToArray();
        index = Files.ReadFile(files[0], 64 << 20);
        Check(index.Length >= 256 && Digest(index) == approvedIndex, "区画索引の照合");
        Build = Hex(index.AsSpan(96,32));
        Check(Build == build, "世代番号");
        lengths = files.Select(file => new FileInfo(file).Length).ToArray();
        for (int i = 0; i < files.Length; ++i)
        {
            byte[] header = new byte[256];
            using (var file = File.OpenRead(files[i])) file.ReadExactly(header);
            string magic = i == 0 ? "W2SRCI1\0" : i == 1 ? "W2SRCD1\0" : "W2SRCM1\0";
            Check(header.AsSpan(0,8).SequenceEqual(System.Text.Encoding.ASCII.GetBytes(magic)) &&
                U(header,8) == 1 && U(header,12) == 256 && U(header,16) == i + 1 &&
                Q(header,32) == lengths[i] && header.AsSpan(96,96).SequenceEqual(index.AsSpan(96,96)), "バンドルヘッダー");
        }

        int assets = checked((int)U(index,48)), blockCount = checked((int)U(index,52));
        long blockAt = Q(index,56), metaAt = Q(index,64), metaBytes = Q(index,72);
        Check(assets <= 131072 && blockCount <= 524288 && Q(index,40) == 256 &&
              blockAt == 256L + 128L*assets && metaAt == blockAt+64L*blockCount &&
              metaBytes >= 0 && metaAt+metaBytes <= index.Length, "索引の範囲");
        blocks = new Block[blockCount];
        for (int i = 0; i < blocks.Length; ++i)
        {
            int at = (int)blockAt+64*i, role = BinaryPrimitives.ReadUInt16LittleEndian(index.AsSpan(at+18))-1;
            long offset = Q(index,at);
            int size = checked((int)U(index,at+8));
            Check(role is 1 or 2 && offset >= 256 && offset % 64 == 0 && size is > 0 and <= 1048576 &&
                U(index,at+12) == size && U(index,at+16) == (uint)(role+1)<<16 && offset <= lengths[role]-size, "データブロック");
            blocks[i] = new(role,offset,size,at+32);
        }

        Asset? material = null, definition = null, motion = null, visibility = null, overlap = null, coastManifest = null, weather = null, barriers = null;
        for (int i = 0; i < assets; ++i)
        {
            int at = 256+128*i;
            uint kind = U(index,at+32);
            if (kind is not (1 or 11 or 12 or 21 or 22 or 23 or 32 or 51 or 60 or 61)) continue;
            long size = Q(index,at+40), mo = Q(index,at+64);
            int first = checked((int)U(index,at+48)), count = checked((int)U(index,at+52)), mn = checked((int)U(index,at+72));
            Check(size > 0 && size <= (kind==60?208L<<20:64L<<20) && first <= blocks.Length && count <= blocks.Length-first
                && mo >= metaAt && mn is > 0 and <= 65536 && mo <= metaAt+metaBytes-mn, "アセット索引");
            var asset = new Asset(at, (int)size, first, count);
            using var doc = JsonDocument.Parse(index.AsMemory((int)mo,mn));
            var meta = doc.RootElement;
            if(kind==61)
            {
                if(meta.GetProperty("sourceKey").GetString()=="native/barrier-meshes")barrierMeshes=asset;
                if(meta.GetProperty("sourceKey").GetString()=="native/barrier-materials")barriers=asset;
            }
            if(kind==60 && meta.GetProperty("sourceKey").GetString()=="collision")
            {
                Check(collision==null,"接触判定の索引");
                collision=asset;
                CollisionSha=Hex(index.AsSpan(at+88,32));
            }
            if (kind == 1 && meta.GetProperty("sourceKey").GetString() == "world-definition") definition = asset;
            if (kind == 11 && meta.GetProperty("sourceKey").GetString() == "effective-materials") material = asset;
            if (kind == 51 && meta.GetProperty("sourceKey").GetString() is "environment/motions" or "environment/uc-motions")
                motion = asset;
            if(kind==51)
            {
                var sourceKey=meta.GetProperty("sourceKey").GetString();
                if(sourceKey=="environment/visibility")visibility=asset;
                if(sourceKey=="environment/coastal-lod-manifest")coastManifest=asset;
                if(sourceKey=="environment/coastal-lod")coastal=asset;
                if(sourceKey=="environment/weather-zones")weather=asset;
            }
            if(kind==12&&meta.TryGetProperty("sourceClass",out var sourceClass)&&sourceClass.GetString()=="overlap-groups")overlap=asset;
            if(kind==23&&meta.GetProperty("sourceKey").GetString() is { } sceneKey&&
                sceneKey.StartsWith("scenes/",StringComparison.Ordinal)&&int.TryParse(sceneKey.AsSpan(7),out int sceneId))
                scenes.TryAdd(sceneId,asset);
            if (kind == 22 && meta.GetProperty("sourceKey").GetString() is { } key &&
                key.StartsWith("model/",StringComparison.Ordinal) &&
                uint.TryParse(key.AsSpan(6),NumberStyles.AllowHexSpecifier,CultureInfo.InvariantCulture,out uint model))
            {
                models.TryAdd(model,asset);
                if(meta.TryGetProperty("Name",out var modelName)&&modelName.GetString() is {Length:>0 and <=512} fullName&&!fullName.Any(char.IsControl))
                    modelNames.TryAdd(model,fullName);
            }
            if (kind == 21)
            {
                int id = meta.GetProperty("sourceSection").GetInt32();
                float[] b = meta.GetProperty("bounds").Deserialize<float[]>() ?? [];
                Check(id is > 0 and < 65535 && b.Length == 6 && b.All(n=>float.IsFinite(n)&&Math.Abs(n)<100000)
                    && Enumerable.Range(0,3).All(k=>b[k]<=b[k+3]), "区画の座標");
                int draws = meta.GetProperty("sourceMeshCount").GetInt32();
                if (draws == 0) continue;
                Check(draws is > 0 and < 1000000 && pages.TryAdd(id,asset), "区画の識別子");
                if(meta.TryGetProperty("containsPanorama",out var panorama)&&panorama.ValueKind==JsonValueKind.True)
                    panoramas.Add(new(id,false,false));
                if(id==28069)RockportHillside=Hex(index.AsSpan(at+88,32)) is
                    "ac5995aefc78b8a14f68ecbd403610d82d81ec32dca0709fd6eaa75812ea9702" or
                    "a00033ee7f05e0c116eae67506ddeddba96c57ee15940423cf8a389cf6557f3e";
                Sections.Add(new(id,id.ToString(CultureInfo.InvariantCulture), (b[0]+b[3])/2, (b[2]+b[5])/2, -(b[1]+b[4])/2,
                    draws,[b[0],b[2],-b[4],b[3],b[5],-b[1]],region,id is 26000 or 57768));
            }
            if (kind != 32 || meta.GetProperty("variant").GetBoolean()) continue;
            uint hash = uint.Parse(meta.GetProperty("sourceTextureHash").GetString()!, NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture);
            Check(hash != 0 && textures.TryAdd(hash,asset), "テクスチャの識別子");
            if (meta.TryGetProperty("source",out var source) && source.TryGetProperty("texture",out var texture))
            {
                string? name = texture.GetProperty("Name").GetString();
                if (!string.IsNullOrEmpty(name)) TextureNames[hash] = name;
            }
        }

        if (definition == null || material == null || pages.Count == 0) throw Invalid("ワールド定義");
        using var document = JsonDocument.Parse(Read(definition.Value));
        var def = document.RootElement;
        Check(def.GetProperty("runtime").GetString() == region && (region == "W2CMWPublic"
            ? def.GetProperty("gameNativeClosureComplete").GetBoolean() && def.GetProperty("quality").GetString() == quality
            : def.GetProperty("baseBuildId").ValueKind == JsonValueKind.String), "ワールドの種類");
        if (region == "ZL.WorldPort")
            Check(Digest(def, "baseBuildId") == approvedBase && def.GetProperty("source").GetString() == "NFS World original",
                "World ポートの原本と座標基準");
        if(def.TryGetProperty("packedPanoramaVisibility",out var view))
        {
            var bounds=view.GetProperty("bounds").Deserialize<float[]>()??[];
            var sections=view.GetProperty("sections").Deserialize<int[]>()??[];
            Check(bounds.Length==4&&bounds.All(float.IsFinite)&&bounds[0]<bounds[2]&&bounds[1]<bounds[3]&&
                sections.Length is >0 and<=16&&sections.All(n=>n is >0 and <32768),"連絡橋の可視範囲");
            Bridge=new([bounds[0],-bounds[3],bounds[2],-bounds[1]],sections,
                def.TryGetProperty("packedBridgeDetail",out var tagged)&&tagged.GetBoolean());
        }
        LoadMaterials(Read(material.Value));
        if(barriers is { } barrierMaterials)
        {
            using var table=JsonDocument.Parse(Read(barrierMaterials));
            foreach(var row in table.RootElement.GetProperty("materials").EnumerateArray())
            {
                uint hash=row[0].GetUInt32(),usage=row[1].GetUInt32(),blend=row[2].GetUInt32();
                alpha[hash]=blend==2?3u:blend==1?2u:usage==1?1u:0u;
            }
            foreach(var row in table.RootElement.GetProperty("scrolls").EnumerateArray())
            {
                int type=row[1].GetInt32();
                if(type is 1 or 2)Scrolls[row[0].GetUInt32()]=new(row[2].GetInt32()/256f,row[3].GetInt32()*3/4096f,
                    row[4].GetInt32()*3/4096f,type==2&&row[2].GetInt32()>0);
            }
        }
        Motions = motion is { } animation ? LoadMotions(Read(animation), region=="W2CMWPublic") : [];
        Zones=visibility is { } zones?WorldVisibility.Read(Read(zones),region=="TriCityBay"):[];
        Tunnels=weather is { } sourceWeather?WorldVisibility.ReadTunnels(Read(sourceWeather)):[];
        if(overlap is { } sharing)ReadOverlaps(Read(sharing));
        Panoramas=region=="W2CMWPublic"?ReadPanoramas():panoramas;
        var exclusive=Panoramas.Where(page=>page.exclusive&&page.id is not (1855 or 3246)).Select(page=>page.id).ToHashSet();
        for(int i=0;i<Sections.Count;i++)if(exclusive.Contains(Sections[i].id))Sections[i]=Sections[i] with {backdrop=true};
        if(coastManifest is { } manifest&&coastal is { } coast)
        {
            using var content=JsonDocument.Parse(Read(manifest));
            if(content.RootElement.GetProperty("sha256").GetString()==Hex(index.AsSpan(coast.Offset+88,32)))
                CoastManifest=content.RootElement.Clone();
        }
    }

    public Stream? ReadCoast() => CoastManifest.HasValue&&coastal is { } geometry
        ? new MemoryStream(Read(geometry),false) : null;

    public WmcContacts ReadCollision() => new(Read(collision ?? throw Invalid("接触判定")));
    public WmcContacts ReadCollision(IReadOnlySet<int> omitted) => new(Read(collision ?? throw Invalid("接触判定")), omitted);
    public Stream? ReadBarriers() => barrierMeshes is { } asset ? new MemoryStream(Read(asset),false) : null;

    private PanoramaPage[] ReadPanoramas()
    {
        var classified=new List<PanoramaPage>();
        foreach(int id in pages.Keys)
        {
            if(!scenes.TryGetValue(id,out var record)||record.Length>4<<20)
            { classified.Add(new(id,false,false));continue; }
            byte[] scene=Read(record);
            Check(scene.Length>=32&&scene.AsSpan(0,8).SequenceEqual("W2SSCNE1"u8)&&
                scene.Length==32+72L*U(scene,20)+96L*U(scene,24),"可視区画の配置情報");
            int count=(int)U(scene,20);
            bool has=false,all=count>0,canyon=count>0;
            for(int j=0;j<count;j++)
            {
                var name=scene.AsSpan(32+72*j,32);
                bool far=name.StartsWith("PAN_"u8)||name.StartsWith("PANO"u8);
                has|=far;all&=far;canyon&=name.StartsWith("PAN_TNDRIFT"u8);
            }
            if(has)classified.Add(new(id,all&&!canyon,canyon));
        }
        return [..classified];
    }

    private void ReadOverlaps(byte[] data)
    {
        Check(data.Length>=12&&U(data,0)==0x31505247&&U(data,4)==1&&U(data,8)<=100000,"重複区画");
        int cursor=12;
        for(int i=0;i<U(data,8);i++)
        {
            Check(cursor<=data.Length-8,"重複区画のヘッダー");
            uint id=U(data,cursor),n=U(data,cursor+4);cursor+=8;
            Check(id>0&&id<=U(data,8)&&n>=2&&n<=(data.Length-cursor)/4,"重複区画の範囲");
            var members=new int[n];
            for(int j=0;j<members.Length;j++,cursor+=4)members[j]=checked((int)U(data,cursor));
            Overlaps.Add((int)id,members);
        }
        Check(cursor==data.Length,"重複区画の長さ");
    }

    private byte[] Read(Asset asset)
    {
        byte[] bytes = new byte[asset.Length];
        FileStream?[] streams = new FileStream?[files.Length];
        try
        {
            int at = 0;
            foreach (var block in blocks.AsSpan(asset.First,asset.Blocks))
            {
                Check(block.Length <= bytes.Length-at, "読み出しサイズ");
                var stream = streams[block.Role] ??= File.OpenRead(files[block.Role]);
                Check(stream.Length == lengths[block.Role], "参照先ファイル");
                stream.Position = block.Offset;
                var target = bytes.AsSpan(at,block.Length);
                stream.ReadExactly(target);
                Check(SHA256.HashData(target).AsSpan().SequenceEqual(index.AsSpan(block.Digest,32)), "ブロックの照合");
                at += block.Length;
            }
            Check(at == bytes.Length && SHA256.HashData(bytes).AsSpan().SequenceEqual(index.AsSpan(asset.Offset+88,32)), "アセットの照合");
            return bytes;
        }
        finally { foreach (var stream in streams) stream?.Dispose(); }
    }

    // RC7 classifies these source windows and lamps as night overlays after loading the bank.
    private static readonly HashSet<uint> NightWindows = [0x1AFB43F0,0x6A05D5E8,0x6F0B800B,0xA306C029,
        0xAA9F304D,0xB9597D42,0xB9598183,0xB95985C4,0xC5A29DC0,0xAD37C59D,0x06A486F0,0x1AFB3FAF,0x3D4DCB3F];
    private static readonly HashSet<uint> NightLamps = [0x0C524741,0x5B423AAB,0x4AAECF67,0x76C1F2EA,
        0x6B7CB830,0xD89CE9A7,0xF5444BF6,0x93ADF857,0x65226648,0x692CF769,0x19FD4C14,0xE6CAEE20,
        0xADD7F6F5,0xB7E12654,0xE2C1940E];

    private void LoadMaterials(byte[] data)
    {
        Check(data.Length >= 128 && data.AsSpan(0,8).SequenceEqual("W2MATB1\0"u8) && U(data,20) == 88, "マテリアル辞書");
        uint count = U(data,12), animations=U(data,16);
        Check(count <= (data.Length-128)/88 && animations<=10000,"マテリアル数");
        int I(int at)=>unchecked((int)U(data,at));
        for (int i = 0; i < count; ++i)
        {
            int at = 128+i*88;
            uint usage = U(data,at+4), blend = U(data,at+8);
            uint hash=U(data,at);
            alpha[hash] = blend == 2 ? 3u : blend == 1 ? 2u : usage == 1 ? 1u : 0u;
            bool night = U(data,at+84)!=0 || blend is 1 or 2 && NightWindows.Contains(hash) ||
                blend==2 && NightLamps.Contains(hash);
            RenderMaterials[hash]=(U(data,at+16)&15)|((usage==1||blend!=0||(U(data,at+12)&2)!=0)?16u:0u)|
                (night?32u:0u);
            int type=I(at+20), step=I(at+24);
            float u=I(at+28)/4096f,v=I(at+32)/4096f;
            if(type==3) Scrolls[hash]=new(0,0,0,false,
                I(at+36)/-1024f,I(at+40)/-1024f,1+I(at+44)/256f,1+I(at+48)/256f);
            else if((type is 1 or 2)&&(u!=0||v!=0))
                Scrolls[hash]=new(step/256f,u,v,type==2&&step>0);
        }
        int cursor=128+(int)count*88;
        for(int i=0;i<animations;i++)
        {
            Check(cursor<=data.Length-12,"アニメーションヘッダー");
            uint fps=U(data,cursor), type=U(data,cursor+4), frames=U(data,cursor+8);
            cursor+=12;
            Check(fps is >0 and <=255&&type<=1&&frames is >0 and <=255&&frames<=(data.Length-cursor)/4,"アニメーションフレーム");
            var hashes=new long[frames];
            for(int j=0;j<hashes.Length;j++,cursor+=4) hashes[j]=U(data,cursor);
            if(hashes.Distinct().Count()>1)
                for(int j=0;j<hashes.Length;j++) Sequences[hashes[j]]=new((int)fps,hashes,j);
        }
        Check(cursor==data.Length,"マテリアル辞書の長さ");
    }

    private static float F(ReadOnlySpan<byte> data,int offset)=>BitConverter.UInt32BitsToSingle(U(data,offset));

    private PackedWorldMotion[] LoadMotions(byte[] data,bool shifted)
    {
        Check(data.Length>=8&&U(data,0)==0x31444d57&&U(data,4)<=1000,"可動物データ");
        int cursor=8;
        var result=new List<PackedWorldMotion>();
        for(int i=0;i<U(data,4);i++)
        {
            Check(cursor<=data.Length-100,"可動物ヘッダー");
            uint model=U(data,cursor),section=U(data,cursor+4),n=U(data,cursor+8),flags=U(data,cursor+12),speed=U(data,cursor+16);
            Check(n<=100000&&n<=(data.Length-cursor-100)/64&&speed<256,"可動物フレーム数");
            float[] rotation=[F(data,cursor+20),F(data,cursor+24),F(data,cursor+28)];
            float amplitude=F(data,cursor+32);
            float[] matrix=ReadFloats(cursor+36,16);
            float[] frames=ReadFloats(cursor+100,(int)n*16);
            cursor+=100+(int)n*64;
            if(!models.ContainsKey(model)||!rotation.All(float.IsFinite)||!float.IsFinite(amplitude)) continue;
            if(shifted)
            {
                matrix[12]-=6016;matrix[13]+=546;
                for(int j=12;j<frames.Length;j+=16){frames[j]-=6016;frames[j+1]+=546;}
            }
            result.Add(new(model,section,matrix,frames,flags,Math.Max(1,speed>>4)+(speed&15)/15f,rotation,amplitude));
        }
        Check(cursor==data.Length,"可動物データの長さ");
        return [..result];

        float[] ReadFloats(int offset,int count)
        {
            var values=new float[count];
            for(int i=0;i<count;i++)values[i]=F(data,offset+i*4);
            Check(values.All(float.IsFinite),"可動物の座標");
            return values;
        }
    }

    public Stream? ReadAnimatedModel(uint hash)
    {
        if(!models.TryGetValue(hash,out var asset))return null;
        byte[] data=Read(asset);
        Check(data.Length>=256&&data.AsSpan(0,8).SequenceEqual("W2SGPU1\0"u8)&&U(data,16)==hash,"可動モデル");
        uint materials=U(data,20),clusters=U(data,24);
        long table=Q(data,72);
        Check(materials<=4096&&clusters<=4096&&Q(data,64)==256&&table==256+96L*materials&&
            table+96L*clusters<=data.Length,"可動モデルのヘッダー");
        var mesh=new MemoryStream();
        using var writer=new BinaryWriter(mesh,System.Text.Encoding.UTF8,leaveOpen:true);
        writer.Write(clusters);
        for(int i=0;i<clusters;i++)
        {
            int at=(int)table+96*i;
            uint material=U(data,at+4),vc=U(data,at+8),ic=U(data,at+12);
            long vo=Q(data,at+16),io=Q(data,at+24);
            Check(material<materials&&vo>=0&&io>=0&&vc is >0 and <=65535&&ic is >0 and <=18000&&
                ic%3==0&&vo<=data.Length-40L*vc&&io<=data.Length-2L*ic,"可動モデルのメッシュ");
            writer.Write((uint)MwWorld.Layer.Props);
            writer.Write(U(data,256+(int)material*96+16));
            writer.Write(vc);writer.Write(ic);
            for(int j=0;j<vc;j++)
            {
                int v=(int)vo+j*40;
                writer.Write(F(data,v));writer.Write(F(data,v+8));writer.Write(-F(data,v+4));
                writer.Write(F(data,v+28));writer.Write(F(data,v+32));
            }
            for(int j=0;j<ic;j++)
            {
                uint index=BinaryPrimitives.ReadUInt16LittleEndian(data.AsSpan((int)io+j*2));
                Check(index<vc,"可動モデルの面");
                writer.Write(index);
            }
        }
        mesh.Position=0;
        return mesh;
    }

    public Stream? ReadPage(int id) => pages.TryGetValue(id,out var value) ? new MemoryStream(Read(value),false) : null;

    internal bool VerifyFrontOnlyDraws(int id, string hash, (int Ordinal, uint Texture, uint Indices)[] rules)
    {
        if (!pages.TryGetValue(id, out var asset) || Hex(index.AsSpan(asset.Offset + 88, 32)) != hash)
            return false;
        var data = Read(asset);
        if (data.Length < 256 || !data.AsSpan(0, 8).SequenceEqual("W2GPAGE2"u8) || U(data, 16) != id)
            return false;
        uint count = U(data, 32);
        long start = Q(data, 64);
        if (start < 256 || start > data.Length || 128L * count > data.Length - start)
            return false;
        foreach (var (ordinal, texture, indices) in rules)
        {
            if (ordinal < 0 || ordinal >= count || indices == 0 || indices % 3 != 0)
                return false;
            int at = (int)(start + 128L * ordinal);
            if (U(data, at) != ordinal || U(data, at + 4) != texture || U(data, at + 20) != indices)
                return false;
        }
        return true;
    }

    public Stream? ReadTexture(uint id) => textures.TryGetValue(id,out var value)
        ? new MemoryStream(Dds(Read(value),alpha.GetValueOrDefault(id)),false) : null;

    private static byte[] Dds(byte[] data,uint alpha)
    {
        Check(data.Length >= 128 && data.AsSpan(0,4).SequenceEqual("DDS "u8) && U(data,4) == 124, "DDS ヘッダー");
        uint w=U(data,16), h=U(data,12), mips=Math.Max(1,U(data,28)), fourcc=U(data,84), flags=U(data,80);
        Check(w is > 0 and <= 8192 && h is > 0 and <= 8192 && mips <= 14, "DDS 寸法");
        uint block = fourcc == 0x31545844 ? 8u : fourcc is 0x33545844 or 0x35545844 ? 16u : 0u;
        int bpp = (int)U(data,88);
        Check(block > 0 || fourcc == 0 && (flags&64)!=0 && bpp is 24 or 32,"DDS 圧縮形式");
        long length = 0;
        for (int i=0;i<mips;i++)
        {
            long x = Math.Max(1,w>>i), y = Math.Max(1,h>>i);
            length += block>0 ? ((x+3)/4)*((y+3)/4)*block : x*y*(bpp/8);
        }
        Check(length <= data.Length-128,"DDS ピクセル範囲");
        int rawLength = block > 0 ? (int)length : checked((int)(w*h*4));
        byte[] result = new byte[20+rawLength];
        Put(result,0,w); Put(result,4,h); Put(result,8,block>0?fourcc:0x41424752); Put(result,12,alpha); Put(result,16,block>0?mips:1);
        if (block>0) data.AsSpan(128,(int)length).CopyTo(result.AsSpan(20));
        else
        {
            uint R=U(data,92),G=U(data,96),B=U(data,100),A=U(data,104);
            Check(new[] { R,G,B }.All(mask=>mask!=0 && System.Numerics.BitOperations.PopCount(mask)==8) &&
                (A==0||System.Numerics.BitOperations.PopCount(A)==8),"DDS チャンネル");
            var masks = new[] { R,G,B,A };
            var shifts = masks.Select(mask=>System.Numerics.BitOperations.TrailingZeroCount(mask)).ToArray();
            for (int p=0,s=128;p<rawLength;p+=4,s+=bpp/8)
            {
                uint pixel = (uint)(data[s] | data[s+1]<<8 | data[s+2]<<16 | (bpp==32?data[s+3]<<24:0));
                for (int c=0;c<4;++c) result[20+p+c] = masks[c] == 0 ? (byte)255 : (byte)((pixel&masks[c])>>shifts[c]);
            }
        }
        return result;
    }
}
