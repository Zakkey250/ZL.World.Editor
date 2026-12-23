using System.IO.Compression;
using System.Numerics;
using System.Text.Json;

namespace ZL;

internal static class BayviewAddon
{
    internal const string Folder = "W2CMWPublic/AddOns/Bayview/";

    internal static void Stage(string path, ExportPlacedWorld item)
    {
        if (item.Game!="ug2" || !Path.IsPathFullyQualified(item.File) || !GameLibrary.Get("ug2").Matches(item.File))
            throw new InvalidDataException("W2CtoMW Addon にはベイビューを1件配置してください。");
        _ = new WorldPhysicsTransfer.Placement(item.Position,item.Pivot,item.Rotation,item.Scale).Matrix();
        var stream = new FileInfo(Path.Combine(Path.GetDirectoryName(item.File)!,"STREAML4RA.BUN"));
        if (stream.Length!=item.Bytes) throw new InvalidDataException("ベイビューの参照元のサイズが保存時から変わっています。");
        var source=new MwWorld(Files.ReadFile(item.File,64<<20),new MwSource(stream.FullName,stream.Length,Ug2:true));
        var marker=ReadGarageMarker(stream.DirectoryName!);
        using var zip=ZipFile.Open(path,ZipArchiveMode.Create);
        using (var meta=zip.CreateEntry("placement.json").Open())
            JsonSerializer.Serialize(meta,new {schema=1,assembly="ug2-bayview",vertexColors=true,position=item.Position,pivot=item.Pivot,
                angles=new[]{0f,item.Rotation,0f},scale=item.Scale,garage=marker,approaches=GarageApproaches(stream.DirectoryName!,marker)});
        var hashes=new HashSet<uint>();
        void Mesh(string name, Stream data)
        {
            using var mesh=data;
            using var reader=new BinaryReader(mesh);
            int count=reader.ReadInt32();
            if(count==0)return;
            for(int i=0;i<count;i++)
            {
                reader.ReadUInt32();
                hashes.Add(reader.ReadUInt32());
                int vertices=reader.ReadInt32(),indices=reader.ReadInt32();
                mesh.Seek(vertices*24L+indices*4L,SeekOrigin.Current);
            }
            if(mesh.Position!=mesh.Length)throw new InvalidDataException("Bayview vertex stream extent");
            mesh.Position=0;
            using var entry=zip.CreateEntry(name,CompressionLevel.NoCompression).Open();
            mesh.CopyTo(entry);
        }
        var meshEdits=item.MeshEdits??[];
        foreach(var (id,data) in source.BayviewMeshes(meshEdits.Where(e=>!e.Key.StartsWith("-1:",StringComparison.Ordinal)).ToArray()))Mesh($"sections/{id}.bin",data);
        var props=source.BayviewMovables().Select(p=>new {model=p.Model,name=p.Name,matrix=Values(p.Matrix),physics=p.Physics}).ToArray();
        var motion=source.BayviewMotion;
        var changedModels=new HashSet<uint>();
        var panorama=source.EditedBayviewPanorama(meshEdits.Where(e=>e.Key.StartsWith("-1:",StringComparison.Ordinal)).ToArray()).Select(p=>{
            if(p.Mesh!=null){Mesh($"models/{p.Model:x8}.bin",p.Mesh);changedModels.Add(p.Model);}
            return new {section=p.Section,model=p.Model,matrix=Values(p.Pose)};
        }).ToArray();
        foreach(uint model in props.Select(p=>p.model).Concat(panorama.Select(p=>p.model)).Concat(motion.Trees.SelectMany(t=>t).Select(p=>p.model)).Where(m=>m!=0&&!changedModels.Contains(m)).Distinct())
            Mesh($"models/{model:x8}.bin",source.BayviewModel(model));
        foreach(var seq in source.BayviewSequences.Values)
            foreach(var frame in seq.frames)hashes.Add((uint)frame);
        using(var metadata=zip.CreateEntry("environment.json",CompressionLevel.Fastest).Open())
            JsonSerializer.Serialize(metadata,new {props,panorama,zones=source.BayviewVisibility,motion.Trees,motion.Instances,scrolls=source.BayviewScrolls,sequences=source.BayviewSequences,
                lights=source.BayviewLights, tiling=source.BayviewTiling, textureStates=source.BayviewTextureStates,
                names=hashes.ToDictionary(h=>h,h=>source.TextureName(h))});
        foreach(var hash in hashes.Order())
        {
            using var texture=source.GetTexture(hash);
            if(texture==null)continue;
            using var entry=zip.CreateEntry($"textures/{hash:x8}.bin",CompressionLevel.NoCompression).Open();
            texture.CopyTo(entry);
        }
        using var writer=new BinaryWriter(zip.CreateEntry("faces.bin",CompressionLevel.NoCompression).Open());
        var edits=(item.ContactEdits??[]).ToDictionary(e=>e.Face);
        string bank=Convert.ToHexString(source.TransferContactBank);
        int ordinal=0;
        foreach(var original in source.BayviewContacts())
        {
            var face=original;
            if(edits.Remove(ordinal++,out var edit))
            {
                if(!bank.Equals(edit.Bank,StringComparison.OrdinalIgnoreCase) || edit.Kind!=(face.Wall?"wall":"floor"))
                    throw new InvalidDataException("ベイビューの接触面が保存時と一致しません。");
                if(edit.Deleted)continue;
                if(edit.Points is not {Length:3} || edit.Points.Any(p=>p is not {Length:3} || p.Any(v=>!float.IsFinite(v))))
                    throw new InvalidDataException("ベイビューの接触面の座標が無効です。");
                var surface=face.Surface;
                if(edit.Surface!=null && !(edit.Surface.StartsWith("UG2:") && uint.TryParse(edit.Surface.AsSpan(4),out surface)))
                    throw new InvalidDataException("ベイビューの接触面の材質が無効です。");
                face=new(WorldPhysicsTransfer.Point(edit.Points[0]),WorldPhysicsTransfer.Point(edit.Points[1]),
                    WorldPhysicsTransfer.Point(edit.Points[2]),surface,face.Wall);
            }
            foreach(var v in new[]{face.A,face.B,face.C}){writer.Write(v.X);writer.Write(v.Y);writer.Write(v.Z);}
            writer.Write(face.Surface);writer.Write(face.Wall?1u:0u);
        }
        if(edits.Count!=0)throw new InvalidDataException("ベイビューの接触面が保存時と一致しません。");
    }

    private static float[] Values(Matrix4x4 m) => [m.M11,m.M12,m.M13,m.M14,m.M21,m.M22,m.M23,m.M24,
        m.M31,m.M32,m.M33,m.M34,m.M41,m.M42,m.M43,m.M44];

    private static float[] ReadGarageMarker(string tracks)
    {
        // UG2 free-roam position marker records contain the Black Box hash of the career facility.
        var bytes=Files.ReadFile(Path.Combine(tracks,"ROUTESL4RA","TrackPosMarkersFreeRoam.bin"),4<<20);
        uint crib="CRIB_1".Aggregate(uint.MaxValue,(hash,c)=>unchecked(hash*33+c));
        float[]? marker=null;
        for(int chunk=0;chunk+8<=bytes.Length;)
        {
            uint type=BitConverter.ToUInt32(bytes,chunk);
            int size=BitConverter.ToInt32(bytes,chunk+4);
            if(size<0||size>bytes.Length-chunk-8)throw new InvalidDataException("UG2 position marker chunk extent");
            int end=chunk+8+size;
            if(type==0x34146)
            {
                int p=chunk+8;
                while(p+4<=end&&BitConverter.ToUInt32(bytes,p)==0x11111111)p+=4;
                if((end-p)%48!=0)throw new InvalidDataException("UG2 position marker record size");
                for(;p<end;p+=48)
                    if(BitConverter.ToUInt32(bytes,p+8)==crib && BitConverter.ToUInt32(bytes,p)==11)
                    {
                        if(marker!=null)throw new InvalidDataException("Duplicate UG2 CRIB_1");
                        marker=[BitConverter.ToSingle(bytes,p+16),BitConverter.ToSingle(bytes,p+24),-BitConverter.ToSingle(bytes,p+20)];
                    }
            }
            chunk=end;
        }
        return marker??throw new InvalidDataException("UG2 CRIB_1 marker missing");
    }

    private static float[][] GarageApproaches(string tracks,float[] marker)
    {
        var routePath=Path.Combine(tracks,"ROUTESL4RA","RoutesFreeRoam.bin");
        var graph=NativeGraph.Read(Files.ReadFile(routePath,32<<20),Path.GetFileName(routePath));
        var garage=WorldPhysicsTransfer.Point(marker);
        var choices=new List<(float Distance,float[] Sample)>();
        foreach(var edge in graph.Edges)
        {
            var a=WorldPhysicsTransfer.Point(graph.Nodes[edge[0]]);
            var b=WorldPhysicsTransfer.Point(graph.Nodes[edge[1]]);
            var ab=b-a;
            float length=ab.Length();
            if(length<3 || length>100)continue;
            var direction=ab/length;
            var p=a+direction*Math.Clamp(Vector3.Dot(garage-a,direction),1,length-1);
            float distance=Vector3.Distance(garage,p);
            if(distance is <12 or >100 || Math.Abs(p.Y-garage.Y)>4)continue;
            choices.Add((distance,[p.X,p.Y,p.Z,direction.X,direction.Z]));
        }
        return choices.OrderBy(c=>c.Distance).Take(32).Select(c=>c.Sample).ToArray();
    }
}
