using System.Numerics;
namespace ZL;
internal sealed partial class MwWorld
{
    // Match unique placed model identities; coordinate origins never depend on layer ordinals.
    internal float[] OffsetTo(MwWorld target)
    {
        Dictionary<string,Vector3> Anchors(MwWorld world)=>world.areas.Values.SelectMany(a=>a.Placements)
            .Where(p=>!p.LibraryOnly&&!p.EventOnly).GroupBy(p=>world.solids[p.Hash].Name,StringComparer.OrdinalIgnoreCase)
            .Where(g=>g.Count()==1).ToDictionary(g=>g.Key,g=>new Vector3(g.First().Transform.M41,g.First().Transform.M43,-g.First().Transform.M42),StringComparer.OrdinalIgnoreCase);
        var from=Anchors(this);var to=Anchors(target);
        var differences=from.Where(p=>to.ContainsKey(p.Key)).Select(p=>to[p.Key]-p.Value).ToArray();
        var cluster=differences.GroupBy(p=>(MathF.Round(p.X*4),MathF.Round(p.Y*4),MathF.Round(p.Z*4)))
            .OrderByDescending(g=>g.Count()).FirstOrDefault();
        if(cluster==null||cluster.Count()<6)throw new InvalidDataException("共通モデルから基準座標を確定できません。対応する原本ワールドを登録してください。");
        float Median(Func<Vector3,float> axis)=>cluster.Select(axis).Order().ElementAt(cluster.Count()/2);
        return [Median(p=>p.X),Median(p=>p.Y),Median(p=>p.Z)];
    }
}
