using System.Numerics;
using static ZL.CriterionBundle;

namespace ZL;

internal sealed class CriterionTraffic
{
    internal readonly record struct LaneId(int Region,int Index);
    internal sealed record Lane(LaneId Id,Vector3[] Near,Vector3[] Far,LaneId[] Next,byte NativeFlags)
    {
        public Vector3 Center(int i)=>(Near[i]+Far[i])*.5f;
    }

    internal IReadOnlyList<Lane> Lanes { get; }
    private CriterionTraffic(List<Lane> lanes) => Lanes=lanes;

    internal sealed record PreviewLane(int region,int lane,float[][] points,int[] next);

    internal PreviewLane[] Preview()
    {
        var ordinals=Lanes.Select((lane,index)=>(lane.Id,index)).ToDictionary(item=>item.Id,item=>item.index);
        return Lanes.Select(lane=>new PreviewLane(lane.Id.Region,lane.Id.Index,
            Enumerable.Range(0,lane.Near.Length).Select(i=>
            {
                var point=lane.Center(i);
                return new[] {point.X,point.Y,point.Z};
            }).ToArray(),lane.Next.Select(id=>ordinals[id]).ToArray())).ToArray();
    }

    internal static CriterionTraffic? Open(string path,bool fairhaven)
    {
        if(!File.Exists(path))return null;
        var bundle=new CriterionBundle(path,fairhaven);
        var resource=bundle.Resources.Values.FirstOrDefault(r=>r.Type==0x701);
        if(resource==null)return null;
        using var file=File.OpenRead(path);
        return Read(resource.Read(file),fairhaven);
    }

    private static CriterionTraffic Read(byte[] data,bool fairhaven)
    {
        void Check(bool ok)
        {
            if(!ok)throw new InvalidDataException("Criterion TRAFFIC lane data is outside the supported layout.");
        }
        int P(int at)=>fairhaven?I32(data,at):Ptr(data,at);
        Vector3 Point(int at)=>new(F32(data,at),F32(data,at+4),F32(data,at+8));
        int pointerSize=fairhaven?4:8,headerLength=fairhaven?64:128;
        Check(Fits(data,0,fairhaven?16:24)&& U16(data,0)==(fairhaven?3:1));
        int table=P(fairhaven?12:16),regions=U16(data,2);
        Check(regions is >0 and <=1024&&Fits(data,table,regions*pointerSize));
        var lanes=new List<Lane>();
        var identifiers=new Dictionary<LaneId,Lane>();
        for(int r=0;r<regions;r++)
        {
            int region=P(table+r*pointerSize);
            Check(Fits(data,region,headerLength));
            int count=data[region];
            if(count==0)continue;
            int records=P(region+16),points=P(region+(fairhaven?20:24));
            int boundary=P(region+(fairhaven?32:48));
            int vertices=U16(data,region+(fairhaven?6:8));
            Check(records<=boundary&&boundary-records==count*48&&Fits(data,records,count*48)&&Fits(data,points,vertices*32));
            for(int i=0;i<count;i++)
            {
                int row=records+i*48,start=I32(data,row),length=data[row+4];
                Check(start>=0&&length>=2&&start<=vertices-length);
                var near=new Vector3[length];var far=new Vector3[length];
                for(int n=0;n<length;n++)
                {
                    int at=points+(start+n)*32;
                    near[n]=Point(at);far[n]=Point(at+16);
                    Check(float.IsFinite(near[n].X+near[n].Y+near[n].Z+far[n].X+far[n].Y+far[n].Z));
                }
                var next=new List<LaneId>(3);
                for(int j=0;j<3;j++)
                {
                    int target=U16(data,row+8+j*2),lane=data[row+20+j];
                    if(target!=ushort.MaxValue&&lane!=byte.MaxValue)next.Add(new(target,lane));
                }
                var id=new LaneId(r,i);
                var decoded=new Lane(id,near,far,next.ToArray(),data[row+6]);
                lanes.Add(decoded);identifiers.Add(id,decoded);
            }
        }
        foreach(var lane in lanes)
            foreach(var next in lane.Next)
                Check(identifiers.TryGetValue(next,out var to)&&Vector3.DistanceSquared(lane.Near[^1],to.Near[0])<.01f&&
                    Vector3.DistanceSquared(lane.Far[^1],to.Far[0])<.01f);
        Check(lanes.Count>0);
        return new(lanes);
    }
}
