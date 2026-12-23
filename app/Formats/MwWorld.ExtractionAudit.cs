using System.Text.Json;
namespace ZL;
internal sealed partial class MwWorld
{
    internal string[] ClassificationModelNames()=>solids.Values.Select(s=>s.Name).Distinct(StringComparer.OrdinalIgnoreCase).ToArray();
    internal static (bool Known,int Movables) InspectWorldPhysicsEvidence(byte[] data)
    {
        bool known=ReadWorldMovables(data,new Area(1,"test",0,data.Length),out var movable);
        return (known,movable.Count);
    }
    internal object InspectWorldPhysicsClassification()=>new
    {
        knownAreas=areas.Values.Count(a=>a.WorldPhysicsKnown),unknownAreas=areas.Values.Count(a=>!a.WorldPhysicsKnown),
        models=areas.Values.SelectMany(a=>a.Placements).Where(p=>!p.LibraryOnly&&!p.EventOnly)
            .GroupBy(p=>solids[p.Hash].Name).Select(g=>new{name=g.Key,placements=g.Count(),
                known=g.Count(p=>p.PhysicsKnown),movable=g.Count(p=>p.Movable),missingProps=g.Count(p=>p.Movable&&ClassifyWorldPlacement(p,g.Key,"")!=Layer.Props),raceWall=IsRaceWallModel(g.Key),
                before=ClassifyNewerWorld(g.Key,"").ToString(),
                after=g.Select(p=>ClassifyWorldPlacement(p,g.Key,"").ToString()).Distinct().ToArray()}).ToArray()
    };
    internal object InspectFactoryOwnership()=>areas.Values.SelectMany(a=>a.Placements)
        .Where(p=>solids[p.Hash].Name.Contains("PIPE",StringComparison.OrdinalIgnoreCase)||solids[p.Hash].Name.Contains("OILCONTAINER",StringComparison.OrdinalIgnoreCase)||solids[p.Hash].Name.Contains("CHIMNY",StringComparison.OrdinalIgnoreCase)||solids[p.Hash].Name.Contains("CARSHELTER",StringComparison.OrdinalIgnoreCase)||solids[p.Hash].Name.StartsWith("XO_CONTAINERLARGE",StringComparison.OrdinalIgnoreCase)||solids[p.Hash].Name.StartsWith("XO_IF_FIREESCAPE",StringComparison.OrdinalIgnoreCase)||solids[p.Hash].Name.StartsWith("XO_IF_FRAME",StringComparison.OrdinalIgnoreCase))
        .GroupBy(p=>solids[p.Hash].Name).Select(g=>new{name=g.Key,placements=g.Count(),nativeMovables=g.Count(p=>p.Movable)}).ToArray();
    internal object InspectRaceBarrierExtraction()
    {
        bool Barrier(string name)=>name.Contains("TRACKBARRIER",StringComparison.OrdinalIgnoreCase);
        var models=solids.Values.Where(s=>Barrier(s.Name)).Select(s=>new{name=s.Name,hash=s.Hash,placements=areas.Values.Sum(a=>a.Placements.Count(p=>p.Hash==s.Hash))}).ToArray();
        var selected=areas.Values.SelectMany(a=>a.Placements).Where(p=>Barrier(solids[p.Hash].Name)).ToArray();
        object Counts(Stream stream){using(stream)using(var r=new BinaryReader(stream)){var counts=new Dictionary<string,int>();int n=r.ReadInt32();for(int i=0;i<n;i++){var l=(Layer)r.ReadUInt32();r.ReadUInt32();int v=r.ReadInt32(),indices=r.ReadInt32();counts[l.ToString()]=counts.GetValueOrDefault(l.ToString())+indices/3;stream.Position+=v*20L+indices*4L;}return counts;}}
        return new{models,placements=selected.Length,raw=Counts(BuildBatches(selected)),assembly=Counts(BuildBatches(selected,assembly:true))};
    }
    internal object InspectBarrierExtraction()
    {
        var selected=areas.Values.SelectMany(a=>a.Placements).Where(p=>!p.LibraryOnly&&!p.EventOnly&&
            Classify(solids[p.Hash].Name,"")==Layer.BarrierWalls&&
            !solids[p.Hash].Name.Contains("TRACKBARRIER",StringComparison.OrdinalIgnoreCase)).DistinctBy(p=>p.Hash).Take(100).ToArray();
        Dictionary<string,int> Counts(Stream stream)
        {
            using(stream)using(var reader=new BinaryReader(stream))
            {
                var counts=new Dictionary<string,int>();int batches=reader.ReadInt32();
                for(int i=0;i<batches;i++){var layer=(Layer)reader.ReadUInt32();reader.ReadUInt32();int vertices=reader.ReadInt32(),indices=reader.ReadInt32();
                    counts[layer.ToString()]=counts.GetValueOrDefault(layer.ToString())+indices/3;stream.Position+=vertices*20L+indices*4L;}
                return counts;
            }
        }
        var raw=Counts(BuildBatches(selected));var extracted=Counts(BuildBatches(selected,assembly:true));
        if(raw.GetValueOrDefault("BarrierWalls")>0&&extracted.GetValueOrDefault("BarrierWalls")==0)
            throw new InvalidDataException("Static barrier walls disappeared during assembly extraction");
        return new{models=selected.Length,raw,extracted,names=selected.Select(p=>solids[p.Hash].Name)};
    }
}
