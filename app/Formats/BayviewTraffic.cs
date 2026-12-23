using System.Numerics;

namespace ZL;

internal static class BayviewTraffic
{
    internal static WorldPhysicsTransfer.Network Convert(NativeGraph routes,WorldPhysicsTransfer.Placement placement)
    {
        var matrix=placement.Matrix();
        var positions=routes.Nodes.Select(p=>Vector3.Transform(WorldPhysicsTransfer.Point(p),matrix)).ToArray();
        var profiles=new NativeGraph.RoadProfile[positions.Length];
        for(int i=0;i<profiles.Length;i++)
        {
            var lanes=new List<NativeGraph.Lane>();
            int middle=0;
            for(int side=0;side<2;side++)
            {
                if((routes.RouteFlags[i]&(1u<<(26-side)))==0)continue;
                var offsets=routes.RouteLanes[i][side].Select(x=>MathF.Abs(x)*placement.Scale).Order().ToArray();
                for(int j=0;j<offsets.Length;j++)
                {
                    float spacing=offsets.Length>1?offsets[j>0?j:j+1]-offsets[j>0?j-1:j]:
                        2*offsets[j];
                    lanes.Add(new(1,Math.Clamp(spacing,2.2f*placement.Scale,5f*placement.Scale),offsets[j]));
                }
                if(side==0)middle=lanes.Count;
            }
            profiles[i]=new(middle,lanes.ToArray());
        }
        var points=new List<Vector3>();
        var crossSections=new List<NativeGraph.RoadProfile?>();
        var ids=new Dictionary<int,int>();
        int Node(int source)
        {
            if(ids.TryGetValue(source,out int id))return id;
            id=points.Count;ids.Add(source,id);points.Add(positions[source]);crossSections.Add(profiles[source]);return id;
        }
        (int,int) Counts(int i)=>(profiles[i].middle,profiles[i].lanes.Length-profiles[i].middle);
        var joins=routes.RouteSplices.Where(s=>s[4]!=7&&s[0]!=s[1]).ToArray();
        var junctions=joins.SelectMany(s=>s.Take(2)).ToHashSet();
        var edges=new List<WorldPhysicsTransfer.Edge>();
        for(int k=0;k<routes.Edges.Count;)
        {
            int start=routes.Edges[k][0],end=routes.Edges[k++][1];
            while(k<routes.Edges.Count&&routes.Edges[k][0]==end&&!junctions.Contains(end)&&
                Counts(start)==Counts(end)&&Counts(end)==Counts(routes.Edges[k][1])&&end-start<96)
                end=routes.Edges[k++][1];
            int prev=start;
            foreach(var curve in CriterionCarp.Fit(positions,profiles,placement.Scale,start,end))
            {
                int next=curve.End;
                if(Vector3.DistanceSquared(positions[prev],positions[next])>.000001f)
                {
                    bool forward=Counts(prev).Item2>0&&Counts(next).Item2>0,reverse=Counts(prev).Item1>0&&Counts(next).Item1>0;
                    int flags=(curve.IsCurve?256:0)|(forward!=reverse?64:!forward?2:0);
                    edges.Add(reverse&&!forward?new(Node(next),Node(prev),curve.C2,curve.C1,flags|512|1024):
                        new(Node(prev),Node(next),curve.C1,curve.C2,flags));
                }
                prev=next;
            }
        }
        var linked=new HashSet<(int,int,int,int)>();
        foreach(var s in joins)
        {
            int from=s[0],to=s[1];
            if(!linked.Add((from,to,s[2],s[3])))continue;
            var a=positions[from];var b=positions[to];
            var c1=Vector3.Lerp(a,b,1f/3);var c2=Vector3.Lerp(a,b,2f/3);
            bool allowed=(s[2]>0?Counts(from).Item2:Counts(from).Item1)>0&&
                         (s[3]>0?Counts(to).Item2:Counts(to).Item1)>0;
            int flags=8|64|(allowed?0:2)|(s[2]<0?1024:0)|(s[3]<0?512:0);
            if(Vector3.DistanceSquared(a,b)<.000001f){flags|=256;c1.X+=.06f;c2.X+=.06f;}
            edges.Add(new(Node(from),Node(to),c1,c2,flags));
        }
        return new(points,edges,crossSections);
    }
}

