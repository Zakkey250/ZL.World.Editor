using System.Numerics;
using static ZL.WorldPhysicsTransfer;

namespace ZL;

internal static class CriterionCarp
{
    internal const int NoTraffic=2, Intersection=8, OneWay=64, Curved=256;
    internal sealed record Binding(CriterionTraffic.LaneId Source,int Carriageway,int Lane,
        int FirstEdge,int LastEdge,CriterionTraffic.LaneId[] Next);
    internal sealed record Converted(Network Roads,List<Binding> Bindings,int JunctionLinks,int AuxiliaryLinks);
    private sealed record Carriageway(List<CriterionTraffic.Lane> Lanes);
    private readonly record struct Boundary(Vector3 Start,Vector3 End,int Count);

    internal static Converted Convert(CriterionTraffic source,NativeGraph ai,Matrix4x4 transform,Window? window)
    {
        var groups=Group(source.Lanes);
        var nodes=new List<Vector3>();
        var edges=new List<Edge>();
        var profiles=new List<NativeGraph.RoadProfile?>();
        var bindings=new List<Binding>();
        var ports=new Dictionary<int,(int Start,int End)>();
        var laneGroups=new Dictionary<CriterionTraffic.LaneId,int>();
        var coverage=new Dictionary<(int,int),List<(Vector3 A,Vector3 B)>>();
        const int cell=32;
        Vector3 Move(Vector3 p)=>Vector3.Transform(p,transform);
        float scale=Vector3.TransformNormal(Vector3.UnitX,transform).Length();
        int Node(Vector3 point,NativeGraph.RoadProfile? profile)
        {
            int i=nodes.Count;nodes.Add(Move(point));profiles.Add(profile);return i;
        }
        void Cover(Vector3 a,Vector3 b)
        {
            for(int x=(int)MathF.Floor(Math.Min(a.X,b.X)/cell);x<=(int)MathF.Floor(Math.Max(a.X,b.X)/cell);x++)
            for(int z=(int)MathF.Floor(Math.Min(a.Z,b.Z)/cell);z<=(int)MathF.Floor(Math.Max(a.Z,b.Z)/cell);z++)
            {
                if(!coverage.TryGetValue((x,z),out var list))coverage[(x,z)]=list=[];
                list.Add((a,b));
            }
        }
        bool Covered(Vector3 p)
        {
            int cx=(int)MathF.Floor(p.X/cell),cz=(int)MathF.Floor(p.Z/cell);
            for(int dx=-1;dx<=1;dx++)
            for(int dz=-1;dz<=1;dz++)
            {
                if(!coverage.TryGetValue((cx+dx,cz+dz),out var list))continue;
                foreach(var (a,b) in list)
                {
                    var d=b-a;float len=d.X*d.X+d.Z*d.Z;
                    float t=len<.0001f?0:Math.Clamp(((p.X-a.X)*d.X+(p.Z-a.Z)*d.Z)/len,0,1);
                    var q=Vector3.Lerp(a,b,t);
                    if(Math.Abs(p.Y-q.Y)<=5&&HorizontalDistance(p,q)<=12)return true;
                }
            }
            return false;
        }

        for(int g=0;g<groups.Count;g++)
        {
            var lanes=groups[g].Lanes;
            foreach(var lane in lanes)laneGroups.Add(lane.Id,g);
            var boundary=(Vector3[])lanes[0].Far.Clone();
            if(window!=null&&!lanes.Any(lane=>lane.Near.Any(window.Contains)||lane.Far.Any(window.Contains)))continue;
            // Leave a short space at each connection so separate profiles can meet at a directed CARP junction.
            float inset=Math.Min(.12f,Vector3.Distance(boundary[0],boundary[1])*.12f);
            if(inset>.001f)boundary[0]=Vector3.Lerp(boundary[0],boundary[1],inset/Vector3.Distance(boundary[0],boundary[1]));
            inset=Math.Min(.12f,Vector3.Distance(boundary[^1],boundary[^2])*.12f);
            if(inset>.001f)boundary[^1]=Vector3.Lerp(boundary[^1],boundary[^2],inset/Vector3.Distance(boundary[^1],boundary[^2]));
            for(int i=1;i<boundary.Length;i++)
                foreach(var lane in lanes)Cover(lane.Center(i-1),lane.Center(i));

            NativeGraph.RoadProfile Profile(int station)
            {
                float offset=0;
                var result=new NativeGraph.Lane[lanes.Count];
                for(int j=0;j<lanes.Count;j++)
                {
                    var l=lanes[j];
                    float width=Math.Max(.02f,HorizontalDistance(l.Near[station],l.Far[station])*scale);
                    result[j]=new(1,width,offset+width*.5f);
                    offset+=width;
                }
                return new(0,result);
            }
            var stations=Enumerable.Range(0,boundary.Length).Select(Profile).ToArray();
            int start=Node(boundary[0],stations[0]),last=start,firstEdge=edges.Count;
            foreach(var piece in Fit(boundary,stations,scale,0,boundary.Length-1))
            {
                int next=Node(boundary[piece.End],stations[piece.End]);
                edges.Add(new(last,next,Move(piece.C1),Move(piece.C2),OneWay|(piece.IsCurve?Curved:0)));
                last=next;
            }
            ports.Add(g,(start,last));
            for(int j=0;j<lanes.Count;j++)
                bindings.Add(new(lanes[j].Id,g,j,firstEdge,edges.Count-1,lanes[j].Next));
        }

        var added=new HashSet<(int From,int To)>();
        var crossLinks=new List<(int From,int To)>();
        foreach(var b in bindings)
        foreach(var target in b.Next)
        {
            int other=laneGroups[target];
            if(!ports.ContainsKey(other)||!added.Add((b.Carriageway,other)))continue;
            crossLinks.Add((ports[b.Carriageway].End,ports[other].Start));
        }
        // TrafficData supports up to three successors per lane. A many-lane split can exceed seven
        // connections at a single CARP node. A small directed fan-out/fan-in preserves those turns.
        var exits=crossLinks.GroupBy(e=>e.From).ToDictionary(e=>e.Key,e=>e.Select(v=>v.To).ToArray());
        var entries=crossLinks.GroupBy(e=>e.To).ToDictionary(e=>e.Key,e=>e.Select(v=>v.From).ToArray());
        var exitIds=new Dictionary<(int,int),int>();
        var entryIds=new Dictionary<(int,int),int>();
        void Connect(int a,int b)
        {
            var p=nodes[a];var q=nodes[b];
            if(Vector3.DistanceSquared(p,q)<.000001f)
            {
                var shift=p+Vector3.UnitX*.051f;
                edges.Add(new(a,b,shift,shift,OneWay|Intersection|Curved));
            }
            else edges.Add(new(a,b,Vector3.Lerp(p,q,1f/3),Vector3.Lerp(p,q,2f/3),OneWay|Intersection));
        }
        void Ports(Dictionary<int,int[]> links,Dictionary<(int,int),int> map,bool forward)
        {
            foreach(var (root,targets) in links)
            {
                int parent=root;
                for(int i=0;i<targets.Length;i++)
                {
                    if(i>0&&i%5==0)
                    {
                        int branch=nodes.Count;
                        var toward=nodes[targets[i]]-nodes[root];
                        nodes.Add(nodes[root]+(toward.LengthSquared()<.0001f?Vector3.UnitX:Vector3.Normalize(toward))*(.06f+i*.006f));
                        profiles.Add(profiles[root]);
                        if(forward)Connect(parent,branch);else Connect(branch,parent);
                        parent=branch;
                    }
                    map.Add((root,targets[i]),parent);
                }
            }
        }
        int firstJoin=edges.Count;
        Ports(exits,exitIds,true);Ports(entries,entryIds,false);
        foreach(var (a,b) in crossLinks)Connect(exitIds[(a,b)],entryIds[(b,a)]);
        int joins=edges.Count-firstJoin;

        var aiNodes=new Dictionary<int,int>();
        int AiNode(int i,Vector3 point)
        {
            if(!aiNodes.TryGetValue(i,out int node))aiNodes[i]=node=Node(point,new(0,[]));
            return node;
        }
        int firstAux=edges.Count;
        foreach(var e in ai.Edges)
        {
            var a=Point(ai.Nodes[e[0]]);var b=Point(ai.Nodes[e[1]]);
            if(window!=null&&(!window.Contains(a)||!window.Contains(b)))continue;
            if(Vector3.DistanceSquared(a,b)<.01f||Covered((a+b)*.5f))continue;
            edges.Add(new(AiNode(e[0],a),AiNode(e[1],b),Move(Vector3.Lerp(a,b,1f/3)),Move(Vector3.Lerp(a,b,2f/3)),NoTraffic));
        }
        return new(new(nodes,edges,profiles),bindings,joins,edges.Count-firstAux);
    }

    private static List<Carriageway> Group(IReadOnlyList<CriterionTraffic.Lane> lanes)
    {
        static Boundary Key(Vector3[] points)=>new(points[0],points[^1],points.Length);
        var near=lanes.ToLookup(l=>Key(l.Near));var far=lanes.ToLookup(l=>Key(l.Far));
        CriterionTraffic.Lane? Neighbor(CriterionTraffic.Lane lane,bool above)
        {
            var side=above?lane.Near:lane.Far;
            var matches=(above?far:near)[Key(side)].Where(other=>other.Id!=lane.Id&&
                side.AsSpan().SequenceEqual((above?other.Far:other.Near).AsSpan())).Take(2).ToArray();
            return matches.Length==1?matches[0]:null;
        }
        var visited=new HashSet<CriterionTraffic.LaneId>();
        var result=new List<Carriageway>();
        foreach(var start in lanes.Where(l=>Neighbor(l,false)==null).Concat(lanes))
        {
            if(visited.Contains(start.Id))continue;
            var group=new List<CriterionTraffic.Lane>();
            for(var lane=start;lane!=null&&group.Count<15&&visited.Add(lane.Id);lane=Neighbor(lane,true))group.Add(lane);
            result.Add(new(group));
        }
        return result;
    }

    private static float HorizontalDistance(Vector3 a,Vector3 b)
    {
        float x=a.X-b.X,z=a.Z-b.Z;return MathF.Sqrt(x*x+z*z);
    }

    internal readonly record struct Curve(int End,Vector3 C1,Vector3 C2,bool IsCurve);
    internal static IEnumerable<Curve> Fit(Vector3[] points,NativeGraph.RoadProfile[] stations,
        float scale,int start,int end)
    {
        var a=points[start];var b=points[end];
        var delta=b-a;
        float distance=delta.Length();
        const float tolerance=.55f;
        float profileTolerance=.15f*scale;
        if(end-start==1){yield return new(end,a+delta/3,b-delta/3,false);yield break;}
        var steps=new float[end-start+1];
        for(int i=start+1;i<=end;i++)steps[i-start]=steps[i-start-1]+Vector3.Distance(points[i-1],points[i]);
        float pathLength=steps[^1];
        // CARP stores a cross-section at each node. Split a span where a taper cannot be
        // represented by blending its endpoint widths and lateral offsets.
        float profileError=profileTolerance;
        int profileSplit=-1;
        for(int i=1;i<steps.Length-1;i++)
        {
            float t=pathLength>.0001f?steps[i]/pathLength:(float)i/(end-start);
            for(int lane=0;lane<stations[start].lanes.Length;lane++)
            {
                var first=stations[start].lanes[lane];var last=stations[end].lanes[lane];
                var actual=stations[start+i].lanes[lane];
                float deviation=Math.Max(Math.Abs(actual.width-float.Lerp(first.width,last.width,t)),
                    Math.Abs(actual.offset-float.Lerp(first.offset,last.offset,t)));
                if(deviation>profileError){profileError=deviation;profileSplit=start+i;}
            }
        }
        if(profileSplit>=0)
        {
            foreach(var c in Fit(points,stations,scale,start,profileSplit))yield return c;
            foreach(var c in Fit(points,stations,scale,profileSplit,end))yield return c;
            yield break;
        }
        bool straight=true;
        for(int i=1;i<steps.Length-1;i++)
            if(Vector3.DistanceSquared(Vector3.Lerp(a,b,steps[i]/pathLength),points[start+i])>tolerance*tolerance){straight=false;break;}
        if(straight&&distance<=170){yield return new(end,a+delta/3,b-delta/3,false);yield break;}

        var forward=points[start+1]-a;var back=points[end-1]-b;
        if(forward.LengthSquared()<.00001f)forward=delta;
        if(back.LengthSquared()<.00001f)back=-delta;
        if(forward.LengthSquared()>.00001f)forward=Vector3.Normalize(forward);
        if(back.LengthSquared()>.00001f)back=Vector3.Normalize(back);
        float aa=0,ab=0,bb=0,ar=0,br=0;
        for(int i=1;i<steps.Length-1;i++)
        {
            float t=steps[i]/pathLength,s=1-t;
            var u=forward*(3*t*s*s);var v=back*(3*t*t*s);
            var r=points[start+i]-a*(s*s*s+3*t*s*s)-b*(t*t*t+3*t*t*s);
            aa+=Vector3.Dot(u,u);ab+=Vector3.Dot(u,v);bb+=Vector3.Dot(v,v);
            ar+=Vector3.Dot(u,r);br+=Vector3.Dot(v,r);
        }
        float det=aa*bb-ab*ab;
        float l=det>1e-6f?Math.Clamp((ar*bb-br*ab)/det,0,pathLength):distance/3;
        float rlen=det>1e-6f?Math.Clamp((br*aa-ar*ab)/det,0,pathLength):distance/3;
        var c1=a+l*forward;var c2=b+rlen*back;
        float error=0;int split=(start+end)/2;
        for(int i=1;i<steps.Length-1;i++)
        {
            float t=steps[i]/pathLength,s=1-t;
            var point=a*(s*s*s)+c1*(3*t*s*s)+c2*(3*t*t*s)+b*(t*t*t);
            float d=Vector3.DistanceSquared(point,points[start+i]);
            if(d>error){error=d;split=start+i;}
        }
        if(error<=tolerance*tolerance&&pathLength<=170&&distance>.001f)
        {yield return new(end,c1,c2,true);yield break;}
        foreach(var c in Fit(points,stations,scale,start,split))yield return c;
        foreach(var c in Fit(points,stations,scale,split,end))yield return c;
    }
}
