namespace ZL;

internal sealed record RemovedFaces(string Key,int[]? Faces);

internal sealed partial class MwWorld
{
    // The editor's face ordinals are per section, material and render layer.
    // Resolve using the same batching traversal before opening the staged stream for writing.
    private HashSet<(Placement placement,uint texture,long offset)> ResolveFaceEdits(RemovedFaces[] edits)
    {
        var requests=new Dictionary<(int section,Layer layer,uint texture),HashSet<int>?>();
        foreach(var e in edits){
            var parts=e.Key.Split(':');
            if(parts.Length!=3||!int.TryParse(parts[0],out int section)||!uint.TryParse(parts[2],out uint texture)||
               !Enum.TryParse<Layer>(parts[1]=="race"?"raceBarriers":parts[1],true,out var layer)||
               e.Faces?.Any(f=>f<0)==true)throw new InvalidDataException("既設メッシュの面指定が無効です。 "+e.Key);
            var key=(section,layer,texture);
            if(!requests.TryGetValue(key,out var requested)||e.Faces==null)requests[key]=e.Faces?.ToHashSet();
            else requested?.UnionWith(e.Faces);
        }
        var matches=new HashSet<(Placement,uint,long)>();
        foreach(var section in requests.Keys.Select(k=>k.section).Distinct().ToArray()){
            var area=section==-1?backdrop:areas.GetValueOrDefault(section)??throw new InvalidDataException("参照先の区画が見つかりません。 "+section);
            var limits=new Dictionary<(int,Layer,uint),int>();
            using var preview=BuildBatches(area.Placements,indexRun:(layer,texture,start,count,p,offset)=>{
                var key=(section,layer,texture);
                if(!requests.TryGetValue(key,out var faces))return;
                limits[key]=start+count;
                for(int i=0;i<count;i++){
                    if(faces!=null&&!faces.Contains(start+i))continue;
                    matches.Add((p,texture,offset+i*6L));
                }
            });
            foreach(var pair in requests.Where(p=>p.Key.section==section)){
                if(!limits.TryGetValue(pair.Key,out var count)||pair.Value?.Any(f=>f>=count)==true)
                    throw new InvalidDataException("参照元のメッシュと編集面が一致しません。 "+pair.Key);
            }
        }
        return matches;
    }

    internal IEnumerable<(int Section,uint Model,System.Numerics.Matrix4x4 Pose,Stream? Mesh)> EditedBayviewPanorama(RemovedFaces[] edits)
    {
        var removed=ResolveFaceEdits(edits).ToLookup(hit=>(hit.placement.Hash,hit.placement.Transform));
        uint variant=uint.MaxValue;
        foreach(var p in BayviewPanorama){
            var faces=removed[(p.Model,p.Pose)].Select(hit=>(hit.texture,hit.offset)).ToHashSet();
            if(faces.Count==0){yield return (p.Section,p.Model,p.Pose,null);continue;}
            var mesh=BuildBatches([new Placement(p.Model,System.Numerics.Matrix4x4.Identity)],vertexColors:true,
                skipFace:(_,texture,offset)=>faces.Contains((texture,offset)));
            if(mesh.Length==sizeof(int)){mesh.Dispose();continue;}
            while(solids.ContainsKey(variant))variant--;
            yield return (p.Section,variant--,p.Pose,mesh);
        }
    }

    internal int RemoveStockFaces(RemovedFaces[] edits)
    {
        if(Source.World||Source.Ug2||Source.Carbon||Source.Undercover||Source.Hpr||Source.Mw2012||Installed!=null)
            throw new InvalidDataException("この面編集には純正 Rockport が必要です。");
        var uses=areas.Values.Append(backdrop).SelectMany(a=>a.Placements).GroupBy(p=>p.Hash)
            .ToDictionary(g=>g.Key,g=>g.Select(p=>p.Transform).Distinct().Count());
        var writes=ResolveFaceEdits(edits).ToLookup(m=>m.offset);
        if(writes.Any(group=>uses[group.First().placement.Hash]!=group.Select(m=>m.placement.Transform).Distinct().Count()))
            throw new InvalidDataException("同じモデルを共有する配置のうち、一部だけの面削除には対応していません。");
        using var file=new FileStream(Source.Path,FileMode.Open,FileAccess.ReadWrite,FileShare.Read);
        Span<byte> index=stackalloc byte[2];
        foreach(long offset in writes.Select(g=>g.Key).Order()){
            file.Position=offset;file.ReadExactly(index);
            file.Write(index);file.Write(index);
        }
        return writes.Count;
    }
}
