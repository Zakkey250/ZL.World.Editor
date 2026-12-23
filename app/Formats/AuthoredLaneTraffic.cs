using System.Numerics;
using System.Text.Json;
using static ZL.CriterionCarp;
using static ZL.WorldPhysicsTransfer;

namespace ZL;

// Each draft describes a lane centre, including left-hand traffic and turns.
// The endpoints and the authored direction already select the carriageway.
internal static class AuthoredLaneTraffic
{
    private sealed record IndexedEdge(int A,int B,float[] C1,float[] C2,int Flags);
    private sealed record IndexedRoads(float[][] Nodes,int[] NodeProfiles,IndexedEdge[] Edges,NativeGraph.RoadProfile[] Profiles);

    internal static (byte[] Layout,object Report,JsonElement MapDrafts) ReplaceIndexed(byte[] master,JsonElement input)
    {
        var source=input.Deserialize<IndexedRoads>(new JsonSerializerOptions{PropertyNameCaseInsensitive=true})
            ?? throw new InvalidDataException("CARP 道路網がありません。");
        if(source.Nodes is not {Length: >0 and <32767} || source.Edges is not {Length: >0 and <32767} ||
           source.NodeProfiles?.Length!=source.Nodes.Length || source.Profiles is not {Length: >0} ||
           source.NodeProfiles.Any(i=>i<0||i>=source.Profiles.Length) ||
           source.Profiles.Any(p=>p.LanesInvalid()))
            throw new InvalidDataException("CARP 道路網の端点、車線、または参照が不正です。");
        Vector3 Point(float[] p)=>NativeGraph.ReadPoint(JsonSerializer.SerializeToElement(p));
        var nodes=source.Nodes.Select(Point).ToList();
        var degree=new int[nodes.Count];
        // RNpf type 7 is the native median. The authored type 11 would also
        // admit that narrow strip under the racer and police lane masks.
        var nativeProfiles=source.Profiles.Select(profile=>profile with {
            lanes=profile.lanes.Select(lane=>lane.type==11?lane with {type=7}:lane).ToArray()
        }).ToArray();
        var edges=new List<Edge>(source.Edges.Length);
        foreach(var e in source.Edges)
        {
            if((uint)e.A>=(uint)nodes.Count||(uint)e.B>=(uint)nodes.Count||e.A==e.B||
               ++degree[e.A]>7||++degree[e.B]>7||
               ((e.Flags&NoTraffic)==0&&(e.Flags&OneWay)==0))
                throw new InvalidDataException("CARP 道路網の接続または通行方向が不正です。");
            edges.Add(new(e.A,e.B,Point(e.C1),Point(e.C2),e.Flags));
        }
        var profiles=source.NodeProfiles.Select(i=>(NativeGraph.RoadProfile?)nativeProfiles[i]).ToList();
        // WRoadNav indexes the MW 1.3 lane mask at 0x8B5AA0 by eLaneType.
        // Limit the acceptance check to the authored carriageway lanes (1 and
        // 10), so a shoulder alone cannot satisfy race or pursuit export.
        static bool HasLane(NativeGraph.RoadProfile profile,int modeMask) =>
            profile.lanes.Any(l=>l.type is 1 or 10 && (modeMask&(1<<l.type))!=0);
        int CountRoutes(int modeMask) => edges.Count(e=>HasLane(profiles[e.A]!,modeMask)&&HasLane(profiles[e.B]!,modeMask));
        int racing=CountRoutes(0xDF7F),police=CountRoutes(0xDF7B),policeReckless=CountRoutes(0xDF7F);
        if(racing!=edges.Count||police!=edges.Count||policeReckless!=edges.Count)
            throw new InvalidDataException("レースまたは警察車の車線がない CARP リンクがあります。");
        var network=new Network(nodes,edges,profiles);
        var navigation=new {racingLinks=racing,policeLinks=police,policeRecklessLinks=policeReckless,
            normalizedMedians=source.Profiles.Sum(p=>p.lanes.Count(l=>l.type==11))};
        var (layout,report)=WriteNetwork(master,network,degree,"authored-indexed-network",navigation);
        // Keep the base spline for the map. A test pose uses the first native
        // drivable lane offset so it starts in the carriageway.
        var map=JsonSerializer.SerializeToElement(new { drafts=source.Edges.Select(e=>new {
            a=source.Nodes[e.A],b=source.Nodes[e.B],c1=e.C1,c2=e.C2,flags=e.Flags,
            spawnLaneOffset=source.Profiles[source.NodeProfiles[e.A]].lanes.FirstOrDefault(l=>l.type==1)?.offset??0
        })});
        return (layout,report,map);
    }

    private static bool LanesInvalid(this NativeGraph.RoadProfile profile) =>
        profile.lanes is not {Length: >0} ||
        profile.lanes.Any(l=>l.type is <0 or >15||!float.IsFinite(l.width)||l.width<=0||!float.IsFinite(l.offset));

    internal static (byte[] Layout,object Report) Replace(byte[] master,JsonElement carp)
    {
        if(carp.ValueKind!=JsonValueKind.Object||!carp.TryGetProperty("drafts",out var drafts)||
            drafts.ValueKind!=JsonValueKind.Array||drafts.GetArrayLength() is 0 or >=32767)
            throw new InvalidDataException("MW の置換には 1～32766 本の CARP 車線が必要です。");
        var nodes=new List<Vector3>();
        var ids=new Dictionary<Vector3,int>();
        var edges=new List<Edge>();
        var degree=new List<int>();
        int Endpoint(JsonElement value)
        {
            if(value.ValueKind!=JsonValueKind.Array)
                throw new InvalidDataException("置換する CARP の端点には元の道路網の番号を使用できません。");
            var point=NativeGraph.ReadPoint(value);
            if(!ids.TryGetValue(point,out int id))
            {
                id=nodes.Count;
                ids.Add(point,id);nodes.Add(point);degree.Add(0);
            }
            if(++degree[id]>7)throw new InvalidDataException($"CARP の端点 {point} に 8 本以上のリンクが接続されています。");
            return id;
        }
        foreach(var draft in drafts.EnumerateArray())
        {
            int flags=draft.GetProperty("flags").GetInt32();
            if((flags&NoTraffic)==0&&((flags&OneWay)==0||(flags&(512|1024))!=0)||
                draft.TryGetProperty("profile",out var profile)&&profile.GetInt32()!=-1)
                throw new InvalidDataException($"CARP #{edges.Count+1} は車線の中心を通る一方通行の下書きにしてください。既設プロファイルと車線反転は使用できません。");
            int a=Endpoint(draft.GetProperty("a")),b=Endpoint(draft.GetProperty("b"));
            edges.Add(new(a,b,NativeGraph.ReadPoint(draft.GetProperty("c1")),NativeGraph.ReadPoint(draft.GetProperty("c2")),flags));
        }
        if(nodes.Count>=32767||edges.All(e=>(e.Flags&Intersection)!=0))
            throw new InvalidDataException("MW の CARP には 32766 個以下の端点と、交差点以外の道路が必要です。");

        // The draft speed field only controls the editor preview. A profile with
        // middle=0 and a single type-1 lane at zero offset keeps the exact path.
        const float laneWidth=3.3f;
        var centered=new NativeGraph.RoadProfile(0,[new(1,laneWidth,0)]);
        var network=new Network(nodes,edges,Enumerable.Repeat<NativeGraph.RoadProfile?>(centered,nodes.Count).ToList());
        return WriteNetwork(master,network,degree,"authored-lane-centres");
    }

    private static (byte[] Layout,object Report) WriteNetwork(byte[] master,Network network,IEnumerable<int> degree,string mode,
        object? navigation=null)
    {
        var nodes=network.Nodes;
        var edges=network.Edges;
        var (withPaths,paths)=MwWorld.AddLanePaths(master,network);
        var original=NativeGraph.Read(withPaths,"L2RA.BUN");
        var layout=original.AppendTransfer(withPaths,network,replace:true,replacementPaths:paths);
        var check=NativeGraph.Read(layout,"L2RA.BUN");
        if(check.Nodes.Count!=nodes.Count||check.Edges.Count!=edges.Count)
            throw new InvalidDataException("CARP の置換後に端点数またはリンク数が一致しません。");
        for(int i=0;i<nodes.Count;i++)
        {
            var p=check.Profiles[check.NodeProfiles[i]];
            var expected=network.Profiles![i]!;
            if(new Vector3(check.Nodes[i][0],check.Nodes[i][1],check.Nodes[i][2])!=nodes[i]||
               p.middle!=expected.middle||p.lanes.Length!=expected.lanes.Length||
               p.lanes.Zip(expected.lanes).Any(pair=>pair.First.type!=pair.Second.type||
                  Math.Abs(pair.First.width-pair.Second.width)>.0062f||
                  Math.Abs(pair.First.offset-pair.Second.offset)>.0062f))
                throw new InvalidDataException($"CARP の端点または車線プロファイルが一致しません。#{i}");
        }
        int roads=0;
        float maxDrift=0;
        for(int i=0;i<edges.Count;i++)
        {
            var edge=edges[i];var link=check.Links[i];
            int road=(edge.Flags&Intersection)!=0?-1:roads++;
            if(check.Edges[i][0]!=edge.A||check.Edges[i][1]!=edge.B||link.flags!=edge.Flags||link.road!=road)
                throw new InvalidDataException($"CARP の接続または通行設定が一致しません。#{i}");
            if((edge.Flags&Curved)==0)continue;
            // MW stores each handle direction with signed 8-bit components.
            var d1=WorldPhysicsTransfer.Point(link.c1!)-edge.C1;
            var d2=WorldPhysicsTransfer.Point(link.c2!)-edge.C2;
            for(int j=1;j<32;j++)
            {
                float t=j/32f,s=1-t;
                maxDrift=Math.Max(maxDrift,(3*s*t*(s*d1+t*d2)).Length());
            }
        }
        return (layout,new {
            mode, direction="as-authored",
            nodes=nodes.Count,routeLinks=edges.Count,roads,intersectionLinks=edges.Count-roads,
            trafficLinks=edges.Count(e=>(e.Flags&NoTraffic)==0),noTrafficLinks=edges.Count(e=>(e.Flags&NoTraffic)!=0),
            pathPolygons=paths.Distinct().Count(),maxNodeDegree=degree.Max(),maxSampledCurveErrorMeters=maxDrift,
            navigation,previewSpeedOnly=true,readbackVerified=true,runtimeVerified=false
        });
    }
}
