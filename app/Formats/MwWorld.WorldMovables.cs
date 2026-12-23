using System.Numerics;

namespace ZL;
internal sealed partial class MwWorld
{
    private static bool IsRaceWallModel(string name)=>
        name.StartsWith("XO_TRACKBARRIER",StringComparison.OrdinalIgnoreCase)||
        name.StartsWith("XOU_TRACKBARRIER",StringComparison.OrdinalIgnoreCase);

    internal static Layer InspectBarrierLayer(string name,Layer layer)=>
        layer==Layer.BarrierWalls&&!IsRaceWallModel(name)?Layer.Buildings:layer;

    private static Layer ClassifyWorldPlacement(Placement placement,string name,string texture)
    {
        if(placement.Movable)return Layer.Props;
        var layer=ClassifyNewerWorld(name,texture);
        // Physical fences/guardrails share the old barrier bucket. Only the
        // original race-wall model family belongs on the race inspection layer.
        if(layer==Layer.BarrierWalls&&!IsRaceWallModel(name))return Layer.Buildings;
        if(placement.PhysicsKnown&&layer==Layer.Props)return Layer.Buildings;
        return layer;
    }

    // Use the original converter's section, local GUID, position and flags
    // join. Keep individually proven owners even when some rows are unmatched.
    private readonly record struct WorldPropKey(ushort Section,uint Guid,Vector3 Position,uint Flags);

    private static bool ReadWorldMovables(byte[] data,Area area,out HashSet<(int Pack,int Ordinal)> movable)
    {
        movable=[];
        var chunks=Chunks(data,0,area.Size).ToArray();
        var scenery=new Dictionary<WorldPropKey,(int Pack,int Ordinal)>();
        var ambiguous=new HashSet<WorldPropKey>();
        int dynamicCount=0;
        foreach(var pack in chunks.Where(c=>c.Id==Scenery))
        {
            var parts=ChildChunks(data,pack);
            if(!parts.TryGetValue(0x34101,out var header)||header.Size<16||
               !parts.TryGetValue(0x34103,out var raw))return false;
            var rows=Align(raw,area.Start,16);
            if(rows.Size%96!=0)return false;
            ushort section=U16(data,header.Start+12);
            int slots=rows.Size/96;
            var flagged=new HashSet<int>();
            for(int at=rows.Start;at<rows.End;at+=96)
                if((U32(data,at+12)&0x40000000u)!=0)flagged.Add((at-rows.Start)/96);
            dynamicCount+=flagged.Count;
            if(flagged.Count==0||!parts.TryGetValue(0x34106,out var guids))continue;
            if(guids.Size%4!=0)return false;
            for(int i=guids.Start;i<guids.End;i+=4)
            {
                int ordinal=U16(data,i+2);
                if(ordinal>=slots)return false;
                if(!flagged.Contains(ordinal))continue;
                int at=rows.Start+96*ordinal;
                var position=new Vector3(F32(data,at+32),F32(data,at+36),F32(data,at+40));
                if(!IsFinite(position))continue;
                var key=new WorldPropKey(section,U16(data,i),position,U32(data,at+12));
                if(!scenery.TryAdd(key,(pack.Start,ordinal)))ambiguous.Add(key);
            }
        }
        var spawners=new HashSet<WorldPropKey>();
        int spawnerCount=0;
        foreach(var chunk in chunks.Where(c=>c.Id==0x34027))
        {
            // The two originals relocate chunks with different leading padding.
            // The 16-byte header begins at the aligned payload, not at a fixed
            // offset from the chunk header.
            var records=Align(chunk,area.Start,16);
            if(records.Size<16||U32(data,records.Start)!=0x0b||
               U32(data,records.Start+4)!=0x0b||U32(data,records.Start+12)!=0)return false;
            int count=U16(data,records.Start+10);
            if(records.Size!=16L+count*64L)return false;
            spawnerCount+=count;
            ushort section=U16(data,records.Start+8);
            for(int at=records.Start+16;at<records.End;at+=64)
            {
                var position=new Vector3(F32(data,at+24),-F32(data,at+16),F32(data,at+20));
                if(U32(data,at+28)==0||U32(data,at+36)==0||!IsFinite(position))continue;
                var key=new WorldPropKey(section,U32(data,at+40),position,U32(data,at+48));
                if(!spawners.Add(key))ambiguous.Add(key);
            }
        }
        foreach(var key in spawners)
            if(!ambiguous.Contains(key)&&scenery.TryGetValue(key,out var owner))movable.Add(owner);
        return movable.Count==dynamicCount&&movable.Count==spawnerCount;
    }

    private static bool IsFinite(Vector3 position)=>
        float.IsFinite(position.X)&&float.IsFinite(position.Y)&&float.IsFinite(position.Z);
}
