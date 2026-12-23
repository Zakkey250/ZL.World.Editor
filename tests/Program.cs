using System.Text.Json;
using ZL;

static void Assert(bool ok,string why) { if(!ok) throw new Exception(why); }
if(args is ["--verify-local-faces",var verifyProject,var originalGame,var generatedGame])
{
    using var scene=JsonDocument.Parse(Files.Open(verifyProject).scene);
    var edits=scene.RootElement.GetProperty("meshPatches").Deserialize<RemovedFaces[]>(new JsonSerializerOptions{PropertyNameCaseInsensitive=true})!;
    var originals=ReadTargets(originalGame,edits);
    var generated=ReadTargets(generatedGame,edits);
    int selected=0,untouched=0;
    foreach(var (key,triangles) in originals){
        var patches=edits.Where(e=>e.Key==key).ToArray();
        bool all=patches.Any(e=>e.Faces==null);
        var faces=patches.SelectMany(e=>e.Faces??[]).ToHashSet();
        var result=generated[key];
        for(int i=0;i<triangles.Length;i+=3){
            if(all||faces.Contains(i/3)){
                Assert(result[i]==result[i+1]&&result[i]==result[i+2],"Face still draws "+key+" "+i/3);selected++;
            }else{
                Assert(triangles.AsSpan(i,3).SequenceEqual(result.AsSpan(i,3)),"Unselected triangle changed "+key+" "+i/3);untouched++;
            }
        }
    }
    Console.WriteLine($"Selected non-drawing faces: {selected}. Unselected faces verified in the same batches: {untouched}.");
    return;
}
static Dictionary<string,System.Numerics.Vector3[]> ReadTargets(string root,RemovedFaces[] edits)
{
    var stream=new FileInfo(Path.Combine(root,"TRACKS","STREAML2RA.BUN"));
    var world=new MwWorld(File.ReadAllBytes(Path.Combine(root,"TRACKS","L2RA.BUN")),new(stream.FullName,stream.Length));
    var result=new Dictionary<string,System.Numerics.Vector3[]>();
    foreach(int section in edits.Select(e=>int.Parse(e.Key.Split(':')[0])).Distinct()){
        using var reader=new BinaryReader(world.GetSection(section)!);
        for(int n=reader.ReadInt32();n>0;n--){
            var layer=(MwWorld.Layer)reader.ReadInt32();uint texture=reader.ReadUInt32();
            string key=$"{section}:{layer.ToString().ToLowerInvariant()}:{texture}";
            int nv=reader.ReadInt32(),ni=reader.ReadInt32();
            if(!edits.Any(e=>e.Key==key)){reader.BaseStream.Position+=nv*20L+ni*4L;continue;}
            var vertices=new System.Numerics.Vector3[nv];
            for(int i=0;i<nv;i++){vertices[i]=new(reader.ReadSingle(),reader.ReadSingle(),reader.ReadSingle());reader.BaseStream.Position+=8;}
            result[key]=Enumerable.Range(0,ni).Select(_=>vertices[reader.ReadInt32()]).ToArray();
        }
    }
    Assert(edits.All(e=>result.ContainsKey(e.Key)),"Missing edited batch");
    return result;
}
if(args is ["--local-bayview",var localProjectFile,var mwFile,var ugFile,var outputDir])
{
    using var project=JsonDocument.Parse(Files.Open(localProjectFile).scene);
    var scene=project.RootElement;
    var options=new JsonSerializerOptions{PropertyNameCaseInsensitive=true};
    string parent=Path.GetDirectoryName(Path.GetFullPath(outputDir))!;
    var games=new Dictionary<string,string>{{"mw",mwFile},{"ug2",ugFile}};
    using var build=LocalGameBuild.Prepare(parent,Path.GetFileName(outputDir),"mw",games,new Dictionary<string,string>());
    var city=scene.GetProperty("worldAssemblies")[0];
    var placement=new ExportPlacedWorld("ug2",ugFile,city.GetProperty("bytes").GetInt64(),city.GetProperty("p").Deserialize<float[]>()!,
        city.GetProperty("pivot").Deserialize<float[]>()!,city.GetProperty("rotation").GetSingle(),city.GetProperty("scale").GetSingle());
    var faces=scene.GetProperty("meshPatches").EnumerateArray().Select(p=>p.GetProperty("remove").GetBoolean()
        ?p.Deserialize<RemovedFaces>(options)!:throw new Exception("Unexpected edit")).ToArray();
    await build.Finish(new GameExportRequest(null,[],PlacedWorlds:[placement],RemovedWorldFaces:faces),new WorldAssemblies(new GameLibrary()));
    Assert(File.Exists(Path.Combine(outputDir,"ZL.StockRockport","mount.json"))&&File.Exists(Path.Combine(outputDir,"ZL.World.Loader.asi")),"Generated game is missing mount or loader");
    Console.WriteLine(build.Output);
    return;
}
if (args is [("--bayview-addon" or "--stock-bayview"),var projectFile,var installation,var glb,var bayviewOutput])
{
    using var scene=JsonDocument.Parse(Files.Open(projectFile).scene);
    var item=scene.RootElement.GetProperty("worldAssemblies").EnumerateArray().Single();
    var placed=new ExportPlacedWorld(item.GetProperty("game").GetString()!,item.GetProperty("file").GetString()!,
        item.GetProperty("bytes").GetInt64(),item.GetProperty("p").Deserialize<float[]>()!,item.GetProperty("pivot").Deserialize<float[]>()!,
        item.GetProperty("rotation").GetSingle(),item.GetProperty("scale").GetSingle(),
        scene.RootElement.GetProperty("nativeContacts").EnumerateObject().Where(e=>e.Value.GetProperty("placement").GetString()==item.GetProperty("id").GetString())
            .Select(e=>e.Value.Deserialize<ExportNativeContact>(new JsonSerializerOptions{PropertyNameCaseInsensitive=true})!).ToArray());
    var request=new GameExportRequest(glb=="-"?null:Convert.ToBase64String(File.ReadAllBytes(glb)),[],Mode:args[0]=="--stock-bayview"?"mw-stock-package":"w2c-addon",PlacedWorlds:[placed]);
    var report=await GameExport.Find("mw")!.Write(bayviewOutput,installation,request,new WorldAssemblies(new GameLibrary()),null);
    Console.WriteLine(report.GetRawText());
    return;
}
if (args is ["--ug2-world-pages",var worldProject,var worldDest])
{
    var saved = Files.Open(worldProject);
    using var scene = JsonDocument.Parse(saved.scene);
    var placed = scene.RootElement.GetProperty("worldAssemblies")[0];
    var placement = new ExportPlacedWorld("carbon", placed.GetProperty("file").GetString()!, placed.GetProperty("bytes").GetInt64(),
        placed.GetProperty("p").Deserialize<float[]>()!, placed.GetProperty("pivot").Deserialize<float[]>()!,
        placed.GetProperty("rotation").GetSingle(), placed.GetProperty("scale").GetSingle());
    var request = new GameExportRequest(null, [], Mode: "ug2-world-preview", PlacedWorlds: [placement],
        Ug2TestCenter: [2114.6074f, 48.87039f, -3614.4646f]);
    var report = await GameExport.Find("ug2")!.Write(worldDest, "", request, new WorldAssemblies(new GameLibrary()), null);
    Console.WriteLine(report.GetRawText());
    return;
}
if (args is ["--game-package", var smokeTarget, var smokeBase, var smokeGlb, var smokeDestination])
{
    var writer = GameExport.Find(smokeTarget) ?? throw new ArgumentException("Unknown target.");
    var input = new GameExportRequest(Convert.ToBase64String(File.ReadAllBytes(smokeGlb)), []);
    var report = await writer.Write(smokeDestination, smokeBase, input, new WorldAssemblies(new GameLibrary()), null);
    Console.WriteLine(report.GetRawText());
    return;
}
if (args is ["--release-update"])
{
    await ReleaseUpdateChecks.Run();
    return;
}
if(args is ["--carp-junction",var junctionMasterPath,var junctionCriterionPath])
{
    bool fairhaven=CriterionWorld.IsLayout(junctionCriterionPath,true);
    var world=new CriterionWorld(new MwSource(junctionCriterionPath,new FileInfo(junctionCriterionPath).Length,Hpr:!fairhaven,Mw2012:fairhaven));
    CheckCarpJunction(File.ReadAllBytes(junctionMasterPath),world,fairhaven);
    return;
}
static void CheckCarpJunction(byte[] layout,CriterionWorld world,bool fairhaven)
{
    const int twoWayMask=CriterionCarp.NoTraffic|CriterionCarp.OneWay|CriterionCarp.Intersection;
    var stock=NativeGraph.Read(layout,"L2RA.BUN");
    var degrees=stock.Edges.SelectMany(pair=>pair).ToLookup(id=>id);
    bool HasBothLanes(int id)
    {
        var profile=stock.Profiles[stock.NodeProfiles[id]];
        return profile.lanes.Take(profile.middle).Any(l=>l.type==1)&&
            profile.lanes.Skip(profile.middle).Any(l=>l.type==1);
    }
    int stockEdge=Enumerable.Range(0,stock.Edges.Count).FirstOrDefault(i=>{
        var edge=stock.Edges[i];
        return
        degrees[edge[0]].Count()<=4&&edge.All(HasBothLanes)&&
        WorldPhysicsTransfer.Point(stock.Nodes[edge[0]]).Y>15&&
        System.Numerics.Vector3.Distance(WorldPhysicsTransfer.Point(stock.Nodes[edge[0]]),WorldPhysicsTransfer.Point(stock.Nodes[edge[1]]))>25&&
        (stock.Links[i].flags&twoWayMask)==0;
    },-1);
    Assert(stockEdge>=0,"Stock two-way road with room for the new links");
    int junction=stock.Edges[stockEdge][0],rockport=stock.Edges[stockEdge][1];
    var junctionPoint=WorldPhysicsTransfer.Point(stock.Nodes[junction]);
    var stockHeading=WorldPhysicsTransfer.Point(stock.Nodes[rockport])-junctionPoint;
    var traffic=world.Traffic!;
    var lanes=traffic.Lanes;
    int region=fairhaven?114:27;
    var inbound=lanes.First(l=>l.Id==new CriterionTraffic.LaneId(region,fairhaven?39:22));
    var approach=inbound.Center(inbound.Near.Length-1);
    var sourceHeading=approach-inbound.Center(inbound.Near.Length-2);
    var outbound=lanes.Where(l=>l.Id.Region==region&&l.Id!=inbound.Id&&
        System.Numerics.Vector3.Dot(sourceHeading,l.Center(1)-l.Center(0))<0)
        .OrderBy(l=>System.Numerics.Vector3.DistanceSquared(approach,l.Center(0))).First();
    var center=(approach+outbound.Center(0))*.5f;
    static float Yaw(System.Numerics.Vector3 v)=>MathF.Atan2(v.X,v.Z);
    static float[] Coords(System.Numerics.Vector3 v)=>[v.X,v.Y,v.Z];
    var away=System.Numerics.Vector3.Normalize(new(stockHeading.X,0,stockHeading.Z));
    var transform=new WorldPhysicsTransfer.Placement(Coords(junctionPoint-away*25),Coords(center),
        Yaw(stockHeading)-Yaw(sourceHeading)).Matrix();
    var imported=CriterionCarp.Convert(traffic,world.Routes!,transform,new(Coords(center),200));
    byte[] converted=stock.AppendTransfer(layout,imported.Roads);
    var baseGraph=NativeGraph.Read(converted,"L2RA.BUN");
    var roadTail=imported.Bindings.Single(l=>l.Source==inbound.Id);
    var roadHead=imported.Bindings.Single(l=>l.Source==outbound.Id);
    int incomingLink=stock.Edges.Count+roadTail.LastEdge,outgoingLink=stock.Edges.Count+roadHead.FirstEdge;
    int enter=baseGraph.Edges[incomingLink][1],leave=baseGraph.Edges[outgoingLink][0];
    var from=WorldPhysicsTransfer.Point(baseGraph.Nodes[enter]);
    var to=WorldPhysicsTransfer.Point(baseGraph.Nodes[leave]);
    Assert(System.Numerics.Vector3.Distance(from,junctionPoint)<70&&System.Numerics.Vector3.Distance(to,junctionPoint)<70&&
        Math.Abs(from.Y-junctionPoint.Y)<3&&Math.Abs(to.Y-junctionPoint.Y)<3,
        "The mixed-engine junction uses nearby endpoints on the same grade");

    object Connector(int a,int b)
    {
        var start=WorldPhysicsTransfer.Point(baseGraph.Nodes[a]);var end=WorldPhysicsTransfer.Point(baseGraph.Nodes[b]);
        return new {a,b,c1=Coords(System.Numerics.Vector3.Lerp(start,end,1f/3)),c2=Coords(System.Numerics.Vector3.Lerp(start,end,2f/3)),
            flags=CriterionCarp.Intersection|CriterionCarp.OneWay,profile=-1};
    }
    var raceEnd=junctionPoint+new System.Numerics.Vector3(3,0,13);
    var project=JsonSerializer.SerializeToElement(new {
        nodes=new{},links=new{},profiles=new{},drafts=new object[]{Connector(enter,junction),Connector(junction,leave),
            new {a=junction,b=Coords(raceEnd),c1=Coords(System.Numerics.Vector3.Lerp(junctionPoint,raceEnd,1f/3)),
                c2=Coords(System.Numerics.Vector3.Lerp(junctionPoint,raceEnd,2f/3)),flags=CriterionCarp.NoTraffic,profile=-1}}
    });
    var written=NativeGraph.Read(baseGraph.ApplyAdvanced(converted,project),"L2RA.BUN");
    var before=baseGraph.Edges.Count;
    var accepted=new HashSet<(int From,int To)>();
    bool HasLane(int node,bool reverse,bool inverted)
    {
        var profile=written.Profiles[written.NodeProfiles[node]];
        return (reverse!=inverted?profile.lanes.Take(profile.middle):profile.lanes.Skip(profile.middle)).Any(l=>l.type==1);
    }
    foreach(var (edge,i) in written.Edges.Select((e,i)=>(e,i)))
    {
        int flags=written.Links[i].flags;
        if((flags&CriterionCarp.NoTraffic)!=0)continue;
        bool startFlipped=(flags&1024)!=0,endFlipped=(flags&512)!=0;
        if((flags&CriterionCarp.OneWay)==0&&HasLane(edge[0],true,startFlipped)&&HasLane(edge[1],true,endFlipped))
            accepted.Add((edge[1],edge[0]));
        if(HasLane(edge[0],false,startFlipped)&&HasLane(edge[1],false,endFlipped))
            accepted.Add((edge[0],edge[1]));
    }
    Assert(written.Edges.Count==before+3&&written.Edges[before].SequenceEqual(new[]{enter,junction})&&
        written.Edges[before+1].SequenceEqual(new[]{junction,leave}),"Both connectors share the existing stock and imported node IDs on disk");
    int criterionApproach=written.Edges[incomingLink][0],criterionDeparture=written.Edges[outgoingLink][1];
    Assert(new[]{(criterionApproach,enter),(enter,junction),(junction,rockport),
        (rockport,junction),(junction,leave),(leave,criterionDeparture)}.All(accepted.Contains),"Permitted paths cross the junction in each direction");
    Assert(new[]{(enter,criterionApproach),(junction,enter),(leave,junction),(criterionDeparture,leave)}
        .All(e=>!accepted.Contains(e)),"One-way carriageways and their connectors reject reverse arcs");
    int raceOnly=written.Edges[^1][1];
    Assert(written.Edges[^1][0]==junction&&written.Links[^1].flags==CriterionCarp.NoTraffic&&
        !accepted.Contains((junction,raceOnly))&&!accepted.Contains((raceOnly,junction)),"Race-only link survives native export without traffic arcs");

    // AIDATA retains the seam as road adjacency. Criterion's traffic permission lives in TRAFFIC.BNDL.
    var seamIds=new[]{criterionApproach,enter,junction,rockport,leave,criterionDeparture,raceOnly};
    var points=seamIds.Select(id=>WorldPhysicsTransfer.Point(written.Nodes[id])).ToList();
    var arcs=new[]{(0,1),(1,2),(2,3),(2,4),(4,5),(2,6)};
    var links=arcs.Select((arc,i)=>new WorldPhysicsTransfer.Edge(arc.Item1,arc.Item2,
        System.Numerics.Vector3.Lerp(points[arc.Item1],points[arc.Item2],1f/3),
        System.Numerics.Vector3.Lerp(points[arc.Item1],points[arc.Item2],2f/3),
        i==5?CriterionCarp.NoTraffic:i==2?0:CriterionCarp.OneWay)).ToList();
    using var ai=new MemoryStream();
    var counts=CriterionPhysicsExport.WriteAi(ai,new(points,links),fairhaven);
    var aiGraph=world.ReadRoutes(ai.ToArray());
    Assert(aiGraph.MainComponent().Nodes.Count==counts.Nodes&&aiGraph.Edges.Count==counts.Links,
        "The reverse transfer preserves the full seam as Criterion AIDATA adjacency");
    Console.WriteLine($"Stock two-way edge {stockEdge}, edited node {junction}; {inbound.Id} -> MW -> {outbound.Id}; " +
        $"two one-way links and one race-only link round-trip. Criterion AIDATA: {counts.Nodes} nodes, {counts.Links} links.");
}
if(args is ["--physics-transfer",var blackBoxTransferLayout,var criterionLayout,var outputDirectory])
{
    Directory.CreateDirectory(outputDirectory);
    bool fairhaven=CriterionWorld.IsLayout(criterionLayout,true);
    var criterionSource=new MwSource(criterionLayout,new FileInfo(criterionLayout).Length,Hpr:!fairhaven,Mw2012:fairhaven);
    var criterion=new CriterionWorld(criterionSource);
    var world=new MwWorld(criterionSource,criterion);
    var track=Path.Combine(Path.GetDirectoryName(blackBoxTransferLayout)!,"STREAML2RA.BUN");
    var source=new MwSource(track,new FileInfo(track).Length);
    var mw=new MwWorld(File.ReadAllBytes(blackBoxTransferLayout),source);
    var graph=NativeGraph.Read(File.ReadAllBytes(blackBoxTransferLayout),"L2RA.BUN");
    var toCriterion=Path.Combine(outputDirectory,"to-criterion.zip");
    var toBlackBox=Path.Combine(outputDirectory,"to-blackbox.zip");
    static byte[] Payload(System.IO.Compression.ZipArchive zip,string file)
    {
        using var data=zip.GetEntry(file)!.Open();
        using var mem=new MemoryStream();data.CopyTo(mem);return mem.ToArray();
    }
    var target=WorldPhysicsTransfer.Write(toCriterion,mw,graph,fairhaven?"mw2012":"hpr",new([0,0,0],[0,0,0]),null);
    using(var zip=System.IO.Compression.ZipFile.OpenRead(toCriterion))
    {
        string path=Path.Combine(outputDirectory,"AIDATA-test.BNDL");
        File.WriteAllBytes(path,Payload(zip,"AI/AIDATA.BNDL"));
        var bundle=new CriterionBundle(path,fairhaven);
        var resource=bundle.Resources[(0x200,0x6aff441f)];
        using var input=File.OpenRead(path);
        var network=criterion.ReadRoutes(resource.Read(input));
        Assert(network.Edges.Count>=graph.Edges.Count,"Criterion AIDATA can read the converted MW routes");
        var sample=zip.Entries.First(e=>e.FullName.StartsWith("PolygonSoup/",StringComparison.Ordinal));
        Assert(StockContacts.Criterion(Payload(zip,sample.FullName),fairhaven).Count>6000,"Converted PolygonSoup contact faces");
        Console.WriteLine(JsonSerializer.Serialize(target));
    }
    var reverse=WorldPhysicsTransfer.Write(toBlackBox,world,criterion.Routes!,"mw",new([12000,0,0],[0,0,0]),blackBoxTransferLayout);
    using(var zip=System.IO.Compression.ZipFile.OpenRead(toBlackBox))
    {
        CheckCriterionCarp(zip,graph,criterion,fairhaven);
        var collision=new WmcContacts(Payload(zip,"collision.wmc"));
        var sample=collision.TransferContacts().First();
        Assert(sample.Count>100,"Converted WMC1 is readable");
        Console.WriteLine(JsonSerializer.Serialize(reverse));
    }
    return;
}
static void CheckCriterionCarp(System.IO.Compression.ZipArchive zip,NativeGraph original,CriterionWorld criterion,bool fairhaven)
{
    using var bunEntry=zip.GetEntry("TRACKS/L2RA.BUN")!.Open();
    using var bun=new MemoryStream();
    bunEntry.CopyTo(bun);
    var graph=NativeGraph.Read(bun.ToArray(),"L2RA.BUN");
    using var networkEntry=zip.GetEntry("road-network.json")!.Open();
    using var network=JsonDocument.Parse(networkEntry);
    using var bindingEntry=zip.GetEntry("criterion-traffic-links.json")!.Open();
    var bindings=JsonSerializer.Deserialize<List<CriterionCarp.Binding>>(bindingEntry)!;
    var source=criterion.Traffic!.Lanes.ToDictionary(l=>l.Id);
    var ordinal=bindings.ToDictionary(b=>b.Source);
    var laneCounts=bindings.GroupBy(b=>b.Carriageway).ToDictionary(g=>g.Key,g=>g.Count());
    var start=original.Edges.Count;
    int extra=network.RootElement.GetProperty("links").GetArrayLength();
    Assert(graph.Edges.Count==start+extra&&graph.Profiles.Count>original.Profiles.Count,"Converted links and lane profiles appended to native CARP");
    Assert(graph.Edges.Take(start).Zip(original.Edges).All(p=>p.First.SequenceEqual(p.Second))&&
        graph.NodeProfiles.Take(original.NodeProfiles.Count).SequenceEqual(original.NodeProfiles),"Original Rockport road links and profiles preserved");
    Assert(bindings.Count==(fairhaven?6758:7299) && ordinal.Count==source.Count,"Every authored traffic lane is represented");
    var turns=graph.Edges.Skip(start).Select((e,i)=>(Edge:e,Id:i+start))
        .Where(e=>graph.Links[e.Id].flags==(CriterionCarp.OneWay|CriterionCarp.Intersection)||
            graph.Links[e.Id].flags==(CriterionCarp.OneWay|CriterionCarp.Intersection|CriterionCarp.Curved))
        .ToLookup(e=>e.Edge[0],e=>e.Edge[1]);
    int directions=0;
    bool Reachable(int from,int to)
    {
        var queue=new Queue<int>();queue.Enqueue(from);
        var visited=new HashSet<int>{from};
        while(queue.TryDequeue(out var n))
        {
            if(n==to)return true;
            foreach(int successor in turns[n])if(visited.Add(successor))queue.Enqueue(successor);
        }
        return false;
    }
    float maxWidthError=0;
    foreach(var binding in bindings)
    {
        var lane=source[binding.Source];
        Assert(binding.Next.SequenceEqual(lane.Next),"Authored lane successor references preserved");
        var begin=graph.Edges[start+binding.FirstEdge][0];var end=graph.Edges[start+binding.LastEdge][1];
        var first=graph.Profiles[graph.NodeProfiles[begin]];var last=graph.Profiles[graph.NodeProfiles[end]];
        int count=laneCounts[binding.Carriageway];
        Assert(first.middle==0&&last.middle==0&&first.lanes.Length==count&&last.lanes.Length==count,"Directional carriageway has the correct lane count");
        Assert(first.lanes[binding.Lane].offset>0&&last.lanes[binding.Lane].offset>0,"Lane centers are on the authored side");
        static float Width(System.Numerics.Vector3 a,System.Numerics.Vector3 b)=>new System.Numerics.Vector2(a.X-b.X,a.Z-b.Z).Length();
        maxWidthError=Math.Max(maxWidthError,Math.Abs(first.lanes[binding.Lane].width-Width(lane.Near[0],lane.Far[0])));
        maxWidthError=Math.Max(maxWidthError,Math.Abs(last.lanes[binding.Lane].width-Width(lane.Near[^1],lane.Far[^1])));
        Assert(Enumerable.Range(binding.FirstEdge,binding.LastEdge-binding.FirstEdge+1).All(i=>
            (graph.Links[start+i].flags&CriterionCarp.OneWay)!=0),"Every traffic link encodes its direction");
        var a=graph.Nodes[begin];var b=graph.Nodes[end];
        var delta=new System.Numerics.Vector3(b[0]-a[0],b[1]-a[1],b[2]-a[2]);
        Assert(System.Numerics.Vector3.Dot(delta,lane.Far[^1]-lane.Far[0])>0,"CARP direction agrees with the source lane");
        foreach(var target in binding.Next)
        {
            Assert(Reachable(end,graph.Edges[start+ordinal[target].FirstEdge][0]),"Original directed turn is reachable in the written CARP");
            directions++;
        }
    }
    Assert(maxWidthError<.03f,"Lane widths survive native CARP quantization");
    Assert(directions==(fairhaven?6873:7377),"All verified directed transitions tested");
    Console.WriteLine($"CARP lanes {bindings.Count}, directed transitions {directions}, imported links {extra}, max endpoint width error {maxWidthError:F4} m.");
}
if(args is ["--physics-addon",var addonBase,var addonSource,var addonPath])
{
    bool fairhaven=CriterionWorld.IsLayout(addonSource,true);
    var reference=new MwSource(addonSource,new FileInfo(addonSource).Length,Hpr:!fairhaven,Mw2012:fairhaven);
    var criterion=new CriterionWorld(reference);
    var world=new MwWorld(reference,criterion);
    float[] center=fairhaven?[-789.7f,95.9f,1954f]:[-4832.8f,208.2f,98];
    WorldPhysicsTransfer.Write(addonPath,world,criterion.Routes!,"mw-w2c",
        new([4500,0,1800],center),addonBase,new(center,125));
    using var zip=System.IO.Compression.ZipFile.OpenRead(addonPath);
    Assert(zip.GetEntry("TRACKS/L2RA.BUN")?.Length>0,"Installed generation CARP output");
    using var file=zip.GetEntry("W2CMWPublic/AddOns/collision.json")!.Open();
    using var json=JsonDocument.Parse(file);
    var root=json.RootElement;
    Assert(root.GetProperty("schema").GetInt32()==3 && root.GetProperty("generation").GetString()?.Length==64,"Bound to the chosen W2C base");
    Console.WriteLine($"W2C Addon: {root.GetProperty("addFloor").GetArrayLength()} floor faces and {root.GetProperty("addWalls").GetArrayLength()} wall faces.");
    return;
}
if (args is ["--language"])
{
    Assert(EditorLanguage.Text("名前を付けて保存","en")=="Save As","English catalog loaded");
    Assert(EditorLanguage.Text("名前を付けて保存","ja")=="名前を付けて保存","Japanese text preserved");
    Assert(EditorLanguage.Text("W2C ワールドの 品質 が一致しません。","en")=="W2C world quality mismatch.","Native template translates the diagnostic and its label");
    Assert(EditorLanguage.Text("保存時のワールド参照が見つかりません。参照先 C:\\作品\\道路.BUN","en")==
        "The saved world source was not found. Source: C:\\作品\\道路.BUN","Native diagnostics preserve the path");
    Console.WriteLine("Japanese, English, diagnostic templates, and untranslated file paths passed");
    return;
}
if (args is ["--world-variants", var stockLayout, var unitedLayout])
{
    Assert(WorldTracks.ModNetBase(unitedLayout)!=null,"United overlay resolves to its base game");
    var files=WorldTracks.SectionFiles(unitedLayout).ToArray();
    Assert(files.Any(p=>p.Contains(".data")) && files.Any(p=>!p.Contains(".data")),"Sections include overrides and fallback");
    foreach (var layout in new[] { stockLayout,unitedLayout })
    {
        var data=Files.ReadFile(layout,32<<20);
        var graph=NativeGraph.ReadWorldMap(data,layout==unitedLayout);
        Assert(graph.ReadOnly && graph.Edges.Count>8000 && graph.Links.Exists(l=>l.c1!=null),"Native World road network");
        var model=new MwWorld(data,new MwSource(layout,data.LongLength,World:true));
        Assert(model.SectionCount>100 && model.TextureCount>100,"World scenery and textures");
        var catalog=JsonSerializer.SerializeToElement(model.Catalog);
        var id=catalog.GetProperty("sections").EnumerateArray().First(p=>p.GetProperty("id").GetInt32()>=0).GetProperty("id").GetInt32();
        using var page=model.GetSection(id);
        Assert(page?.Length>32,"World stream page");
        Console.WriteLine($"{graph.Game}: {graph.Nodes.Count} nodes, {graph.Edges.Count} links, {model.SectionCount} sections, {model.TextureCount} textures");
    }
    return;
}
if (args is [("--hpr" or "--mw2012"), var pvs])
{
    bool fairhaven=args[0]=="--mw2012";
    var (file,op)=GameFolder.Resolve(Path.GetDirectoryName(pvs)!);
    Assert(file.Equals(Path.GetFullPath(pvs),StringComparison.OrdinalIgnoreCase) &&
        op==(fairhaven?"openMw2012":"openHpr") && GameLibrary.Get(fairhaven?"mw2012":"hpr").Matches(pvs),"Open or register Criterion world");
    var source=new MwSource(pvs,new FileInfo(pvs).Length,Hpr:!fairhaven,Mw2012:fairhaven);
    var hpr=new CriterionWorld(source);
    var world=new MwWorld(source,hpr);
    var catalog=JsonSerializer.SerializeToElement(world.Catalog);
    Assert(world.SectionCount>150 && catalog.GetProperty("nativeContacts").GetBoolean(),"Criterion sections and native contacts");
    var network=hpr.Routes??throw new Exception("Criterion AI road network is missing");
    Assert(network.Nodes.Count==(fairhaven?9153:7068) && network.Edges.Count>=network.Nodes.Count,"Criterion navigator route topology");
    Assert(network.Edges.All(e=>e[0]!=e[1] && e.Max()<network.Nodes.Count &&
        System.Numerics.Vector3.Distance(new(network.Nodes[e[0]][0],network.Nodes[e[0]][1],network.Nodes[e[0]][2]),
            new(network.Nodes[e[1]][0],network.Nodes[e[1]][1],network.Nodes[e[1]][2]))<200),"Adjacent road nodes are spatially consistent");
    var center=fairhaven?new[]{-789.7f,95.9f,1954f}:new[]{8970.7f,67.8f,-2985.5f};
    using var contacts=world.ReadContacts(center,110,160);
    using var contactReader=new BinaryReader(contacts);
    Assert(contactReader.ReadInt32()==1 && contactReader.ReadBytes(32).Length==32,"Contact window header");
    int contactCount=contactReader.ReadInt32();
    Assert(contactCount>50,"Actual collision faces at reported location");
    var saved=Path.Combine(Path.GetTempPath(),"zl-seacrest-"+Guid.NewGuid().ToString("N")+".zlworld");
    try
    {
        Files.Save(saved,"{}",null,source);
        var (_,sourceData,reference)=Files.Open(saved);
        Assert(sourceData==null && reference==source,"HPR project preserves its native world reference");
    }
    finally { if (File.Exists(saved)) File.Delete(saved); }
    int totalBatches=0,texturedBatches=0,triangles=0,markingBatches=0,layered=0,cutouts=0;
    foreach (var id in fairhaven? new[] {1,2,6,133}:new[] {0,60,115,232})
    {
        using var page=world.GetSection(id) ?? throw new Exception("Missing HPR page "+id);
        using var read=new BinaryReader(page);
        int count=read.ReadInt32(),vertices=0;
        Assert(count>0,"HPR renderable batches");
        for(int i=0;i<count;i++)
        {
            uint flags=read.ReadUInt32(),layer=flags&255,hash=read.ReadUInt32();
            int v=read.ReadInt32(),indices=read.ReadInt32();
            Assert(layer<=(fairhaven?14:15) && v>0 && indices>0 && indices%3==0,"Criterion vertex and triangle counts");
            if(!fairhaven&&(layer is 0 or 1 or 15))
                Assert((flags>>29&3)==1,"Seacrest terrain and road batches are opaque");
            bool maps=(flags>>31)!=0;
            if(maps)
            {
                var companion=new[]{read.ReadUInt32(),read.ReadUInt32(),read.ReadUInt32()};
                Assert(companion.Any(id=>id!=0),"Criterion material texture references");
                for(int k=0;k<6;k++)Assert(read.ReadSingle()>0,"Positive native tile ratio");
                layered++;
            }
            if((flags>>29&3)==2)cutouts++;
            for(int k=0;k<v*(maps?7:5);k++) Assert(float.IsFinite(read.ReadSingle()),"Finite transformed vertices and UV");
            for(int k=0;k<indices;k++) Assert(read.ReadUInt32()<v,"Triangle indices in range");
            using var texture=hash!=0?world.GetRenderTexture(hash):null;
            if(texture?.Length>20) { texturedBatches++; if(layer==14) markingBatches++; }
            vertices+=v;
            triangles+=indices/3;
        }
        Assert(page.Position==page.Length,"Exact page framing");
        totalBatches+=count;
        Console.WriteLine($"TRK_UNIT{id}: {count} batches, {vertices:N0} vertices");
    }
    Assert(triangles>20000 && texturedBatches>totalBatches/2,"HPR terrain/roads render with native textures");
    Assert(markingBatches>0 && layered>0 && cutouts>0,"Native road-markings, layered materials and alpha cutout");
    Console.WriteLine($"{world.SectionCount} {(fairhaven?"Fairhaven":"Seacrest")} sections, {network.Nodes.Count} road nodes, {network.Edges.Count} links, {contactCount} local collision faces, {triangles:N0} sample triangles, {texturedBatches}/{totalBatches} textured batches, {markingBatches} road-marking batches, {layered} layered materials and {cutouts} cutouts");
    return;
}
static void CheckMotion(MwWorld world,bool expectsMotion) {
 var motion=JsonSerializer.SerializeToElement(world.Motion);
 int trees=motion.GetProperty("trees").GetArrayLength(), instances=motion.GetProperty("instances").GetArrayLength(),
  zones=motion.GetProperty("zones").GetArrayLength();
 int scrolls=motion.GetProperty("scrolls").EnumerateObject().Count(),sequences=motion.GetProperty("sequences").EnumerateObject().Count(),
  water=motion.GetProperty("waterSurfaces").GetArrayLength();
 Console.WriteLine($"{world.Source.LayoutName}: {trees} animated trees, {instances} placements, {zones} visibility zones, {scrolls} UV effects, {sequences} texture sequences, {water} water surfaces");
 Assert(world.Source.Undercover?water>0:scrolls>0,"Stock scenery has animated materials or flowing water surfaces");
 if(expectsMotion)Assert(sequences>0,"Expected native texture sequence records");
 if(expectsMotion)Assert(trees>0&&instances>0,"EAGL motion with loaded model");
}
static void CheckCarpCurves(byte[] layout,string master) {
 var original=NativeGraph.Read(layout,master);
 int curved=original.Links.FindIndex(link=>link.c1!=null&&link.c2!=null);
 Assert(curved>=0&&original.Profiles.Count>0,"Stock curves and lane profiles");
 // Choose a junction with capacity and build a non-collinear new segment.
 var node=original.Edges.SelectMany(e=>e).GroupBy(i=>i).First(g=>g.Count()<7).Key;
 var a=original.Nodes[node];
 var b=new[]{a[0]+29,a[1]+.75f,a[2]+12};
 var c1=new[]{a[0]+9,a[1],a[2]+5};var c2=new[]{a[0]+19,a[1]+.75f,a[2]+2};
 var data=JsonSerializer.SerializeToElement(new {
  nodes=new Dictionary<int,float[]>(),
  links=new Dictionary<int,object>{{curved,new{flags=original.Links[curved].flags^2}}},
  profiles=new Dictionary<int,int>(),
  drafts=new[]{new {a=node,b,c1,c2,flags=256|64,profile=original.NodeProfiles[node]}}
 });
 var updated=original.ApplyAdvanced(layout,data);
 var verify=NativeGraph.Read(updated,master);
 Assert(verify.Edges.Count==original.Edges.Count+1&&verify.Nodes.Count==original.Nodes.Count+1&&
  verify.Edges[^1][0]==node&&verify.Links[^1].flags==(256|64)&&verify.Links[^1].c1!=null&&
  Math.Abs(verify.Links[^1].c1![0]-c1[0])<.09f&&verify.Links[curved].flags==(original.Links[curved].flags^2),
  "Native CARP curve, traffic flags and added connected segment round trip");
 Assert(original.Apply(layout,JsonSerializer.SerializeToElement(new{})).AsSpan().SequenceEqual(layout),"Unedited BUN round trip");
 Console.WriteLine($"{master}: {original.Links.Count(l=>l.c1!=null)} native curves, {original.Profiles.Count} lane profiles, new link round trip passed");
}
static void CheckAssets(MwWorld world) {
 var assets = JsonSerializer.SerializeToElement(world.AssetCatalog).GetProperty("assets");
 foreach (var category in new[]{"buildings","props","trees"}) {
  var matches = assets.EnumerateArray().Where(asset => asset.GetProperty("category").GetString()==category).ToArray();
  Assert(matches.Length>0,"Game model catalog "+category);
  bool texturedMesh = false;
  foreach (var asset in matches.Take(30)) {
   using var mesh=world.GetAsset(asset.GetProperty("hash").GetUInt32());
   Assert(mesh!=null,"Game asset geometry stream");
   using var reader=new BinaryReader(mesh!);
   int batchCount=reader.ReadInt32();
   for(int i=0;i<batchCount;i++) {
    reader.ReadUInt32();
    uint hash=reader.ReadUInt32();
    int vertices=reader.ReadInt32(),indices=reader.ReadInt32();
    mesh!.Seek(20L*vertices+4L*indices,SeekOrigin.Current);
    if(vertices==0||indices<3||hash==0||texturedMesh)continue;
    using var texture=world.GetTexture(hash);
    texturedMesh=texture!=null;
   }
   Assert(mesh!.Position==mesh.Length,"Game asset stream length");
   if(texturedMesh)break;
  }
  Assert(texturedMesh,"Textured model sample "+category);
 }
 Console.WriteLine($"Game assets: {assets.GetArrayLength()} catalog entries, textured samples in three categories");
}
if (args is ["--carbon-mainland",var carbonFolder])
{
    var (path,op)=GameFolder.Resolve(carbonFolder);
    Assert(op=="openCarbon","Stock Carbon folder detected");
    var layout=File.ReadAllBytes(path);
    var original=NativeGraph.Read(layout,"L5RA.BUN");
    var connected=original.MainComponent();
    var stream=new FileInfo(Path.Combine(Path.GetDirectoryName(path)!,"STREAML5RA.BUN"));
    var world=new MwWorld(layout,new MwSource(stream.FullName,stream.Length,Carbon:true));
    var mainland=JsonSerializer.SerializeToElement(world.CarbonMainlandCatalog).GetProperty("sections").EnumerateArray().ToArray();
    Assert(connected.Nodes.Count==2953 && connected.Nodes.Count<original.Nodes.Count && connected.Edges.All(e=>e.All(i=>i<connected.Nodes.Count)),
        "Mainland graph retains the largest connected component");
    Assert(mainland.Length>=450 && mainland.All(s=>s.GetProperty("name").GetString()![0] is >= 'A' and <= 'J' or 'N' or 'O' or 'Z'),
        "Mainland scenery excludes San Juan and standalone canyon units");
    Console.WriteLine($"Palmont: {mainland.Length} selected sections, {connected.Nodes.Count} of {original.Nodes.Count} nodes, {connected.Edges.Count} links");
    return;
}
if (args.Length==2 && args[0] is "--stock-contacts" or "--linked-bounds")
{
 var folder=args[1];
 var source=GameFolder.Resolve(folder);
 var layout=File.ReadAllBytes(source.file);
 string name=Path.GetFileNameWithoutExtension(source.file);
 bool worldGame=source.operation is "openWorld" or "openWorldUnited";
 var stream=new FileInfo(worldGame?source.file:Path.Combine(Path.GetDirectoryName(source.file)!,"STREAM"+name+".BUN"));
 var world=new MwWorld(layout,new MwSource(stream.FullName,stream.Length,worldGame,
  name=="L4RA",name=="L8R_MW2",name=="L5RA"&&!worldGame));
 var catalog=JsonSerializer.SerializeToElement(world.Catalog);
 var sections=catalog.GetProperty("sections").EnumerateArray().Where(s=>s.GetProperty("id").GetInt32()>=0&&
  !s.GetProperty("libraryOnly").GetBoolean()).ToArray();
 var sampled=sections.Where((s,i)=>i%Math.Max(1,sections.Length/18)==0).ToArray();
 if(args[0]=="--linked-bounds"){
  var renderBounds=sections.Where(s=>s.GetProperty("drawBounds").ValueKind==JsonValueKind.Array).ToArray();
  Assert(renderBounds.Length>=sections.Length*.95,"Scenery provides viewport bounds for the assembled world");
  int outside=0,total=0,pages=0;
  foreach(var section in sampled)
  {
   if(section.GetProperty("drawBounds").Deserialize<float[]>() is not {Length:6} bounds)continue;
   using var data=world.GetSection(section.GetProperty("id").GetInt32())!;
   using var reader=new BinaryReader(data);
   int batches=reader.ReadInt32();
   for(int i=0;i<batches;i++)
   {
    uint layer=reader.ReadUInt32();reader.ReadUInt32();
    int vertices=reader.ReadInt32(),indices=reader.ReadInt32();
    if(layer is 10 or 12){data.Seek(20L*vertices+4L*indices,SeekOrigin.Current);continue;}
    for(int v=0;v<vertices;v++){
     bool contained=true;
     for(int axis=0;axis<3;axis++){
      float point=reader.ReadSingle();
      contained&=point>=bounds[axis]-1&&point<=bounds[axis+3]+1;
     }
     reader.ReadUInt64();total++;if(!contained)outside++;
    }
    data.Seek(4L*indices,SeekOrigin.Current);
   }
   pages++;
  }
  Console.WriteLine($"{name}: {renderBounds.Length}/{sections.Length} sections bounded, {outside}/{total} rendered points beyond sample bounds across {pages} pages");
  Assert(pages>5&&total>0&&outside<total*.001,"Assembly viewport selection encloses actual page geometry");
  return;
 }
 var seen=new HashSet<uint>();var found=0;var walls=0;var floors=0;
 foreach(var section in sampled)
 {
  float[] center=[section.GetProperty("x").GetSingle(),section.GetProperty("y").GetSingle(),section.GetProperty("z").GetSingle()];
  using var bytes=world.ReadContacts(center,155,300);
  using var reader=new BinaryReader(bytes);
  Assert(reader.ReadInt32()==1,"Stock contact bank count");
  Assert(Convert.ToHexString(reader.ReadBytes(32)).Equals(catalog.GetProperty("contactBank").GetString(),StringComparison.OrdinalIgnoreCase),"Stock contact bank identity");
  int size=reader.ReadInt32(),materials=reader.ReadInt32();reader.ReadBytes(materials*80);
  if(size>0)found++;
  var localIds=new HashSet<uint>();
  for(int i=0;i<size;i++)
  {
   uint id=reader.ReadUInt32();uint flags=reader.ReadUInt32();
   Assert(localIds.Add(id)&&(flags&65535)<materials,"Unique triangle ID and valid material");
   seen.Add(id);
   if((flags>>16)!=0)walls++;else floors++;
   for(int axis=0;axis<9;axis++)Assert(float.IsFinite(reader.ReadSingle()),"Native contact coordinate");
  }
  Assert(bytes.Position==bytes.Length,"Stock contact window has a complete face stream");
 }
 Console.WriteLine($"{name}: {found}/{sampled.Length} windows, {seen.Count} distinct triangles, {floors} floor and {walls} wall samples");
 Assert(found>sampled.Length/3&&floors>0&&walls>0,"Native floors and walls from stock pages");
 return;
}
if (args is ["--w2c-folder", var w2cFolder])
{
 var detected = GameFolder.Resolve(w2cFolder);
 Assert(detected.operation=="openW2c","W2C must take precedence over stock TRACKS");
 var mounted = new InstalledWorld(w2cFolder);
 var layout = File.ReadAllBytes(detected.file);
 var graph = NativeGraph.Read(layout,Path.GetFileName(detected.file));
 Assert(graph.Edges.Count>6538,"W2C native CARP is loaded from the selected installation");
 foreach (var region in mounted.Sections.GroupBy(s=>s.region))
 {
  var section = region.First(s=>!s.backdrop);
  using var mesh=mounted.ReadPage(section.id) ?? throw new InvalidDataException("Missing page");
  using var bytes=new BinaryReader(mesh);
  Assert(bytes.ReadBytes(8).AsSpan().SequenceEqual("W2GPAGE2"u8),"Compiled W2C page");
  Console.WriteLine($"{region.Key}: {region.Count()} pages; sample {section.id} {mesh.Length} bytes");
 }
 using var texture=mounted.ReadTexture(0xff03dc18u);
 Assert(texture!=null&&texture.Length>20,"Native W2C texture was decoded");
 var stream=new FileInfo(Path.Combine(Path.GetDirectoryName(detected.file)!,"STREAML2RA.BUN"));
 var stock=new MwWorld(layout,new MwSource(stream.FullName,stream.Length));
 Assert(stock.PlacementCount>0&&mounted.Sections.All(section=>!section.native&&section.id is >0 and <65535)&&
  mounted.ReadPage(100141)==null&&mounted.ReadPage(-1)==null,"W2C and stock Rockport use independent section sources");
 var motion=JsonSerializer.SerializeToElement(mounted.Motion);
 int scrolls=motion.GetProperty("scrolls").EnumerateObject().Count();
 var sequences=motion.GetProperty("sequences").EnumerateObject().ToArray();
 var packed=motion.GetProperty("packed").EnumerateArray().ToArray();
 Assert(scrolls>0&&sequences.Length>0&&packed.Length>0,"Mounted animation catalog includes UV, texture frames and moving meshes");
 var firstMotion=packed.First(m=>m.GetProperty("frames").GetArrayLength()>16||m.GetProperty("rotation").EnumerateArray().Any(v=>v.GetSingle()!=0));
 using var movingMesh=mounted.ReadAnimatedModel(firstMotion.GetProperty("model").GetUInt32());
 Assert(movingMesh?.Length>20,"Animated model has renderable mesh");
 var frame=sequences.First().Value.GetProperty("frames")[1].GetInt64();
 using var animatedFrame=mounted.ReadTexture(frame);
 Assert(animatedFrame?.Length>20,"Animated texture frame resolves in installed world");
 var preview=JsonSerializer.SerializeToElement(mounted.RenderPolicy);
 Assert(preview.GetProperty("bridge").GetProperty("sections").EnumerateArray().Any(n=>n.GetInt32()==1855)&&
  preview.GetProperty("coast").ValueKind==JsonValueKind.Object&&
  preview.GetProperty("zones").GetArrayLength()>100,"Combined source supplies bridge, coastal LOD and visibility metadata");
 using var contactView=mounted.ReadContacts([397,163,-2407],100,100);
 using var contactsReader=new BinaryReader(contactView);
 var banks=contactsReader.ReadInt32();
 Assert(banks>=1,"Installed collision banks are visible to the editor");
 var bank=Convert.ToHexString(contactsReader.ReadBytes(32)).ToLowerInvariant();
 int count=contactsReader.ReadInt32(),surfaces=contactsReader.ReadInt32();
 Assert(bank==mounted.CollisionSha&&count>100&&count<16000,"Rockport contact window and source identity");
 contactsReader.ReadBytes(surfaces*80);
 ExportNativeContact? roadFace=null;
 int floorCount=0,wallCount=0;
 for(int i=0;i<count;i++)
 {
  int id=contactsReader.ReadInt32(),mode=contactsReader.ReadInt32();
  var points=Enumerable.Range(0,3).Select(_=>new[]{contactsReader.ReadSingle(),contactsReader.ReadSingle(),contactsReader.ReadSingle()}).ToArray();
  Assert(points.All(p=>Math.Abs(p[0]-397)<180&&Math.Abs(p[2]+2407)<180),"Collision axes agree with the world renderer");
  bool wall=(mode>>16)==1;
  if(wall)wallCount++;else{floorCount++;roadFace??=new(bank,id,"floor",points,true);}
 }
 Assert(floorCount>0&&wallCount>0&&roadFace!=null,"Both installed floor and wall records exist around the reported coordinates");
 var addon=JsonSerializer.SerializeToElement(GameExport.BuildW2cContactAddon(mounted,[],[roadFace!]));
 Assert(addon.GetProperty("removeFloor")[0].GetInt32()==roadFace!.Face&&addon.GetProperty("removeWalls").GetArrayLength()==0,
  "Deleting only a native contact exports the correct source face in the W2C Addon");
 var retained=roadFace with {Deleted=false,Surface=mounted.DescribeBaseContact(roadFace.Face).Surface};
 var preserve=JsonSerializer.SerializeToElement(GameExport.BuildW2cContactAddon(mounted,[],[retained]));
 Assert(preserve.GetProperty("keepFloorFragments")[0][0].GetInt32()==roadFace.Face&&
  preserve.GetProperty("addFloor").GetArrayLength()==0,"Editing a native contact retains its original material where supported");
 var metal=JsonSerializer.SerializeToElement(GameExport.BuildW2cContactAddon(mounted,
  [new("floor",[[1,0,1],[2,0,1],[1,0,2]],"metal")],[]));
 Assert(metal.GetProperty("addMetalFloor").GetArrayLength()==1&&metal.GetProperty("addFloor").GetArrayLength()==0,
  "Metal is exported to its explicit W2C Addon field");
 Console.WriteLine($"Rockport contact window: {floorCount} floors, {wallCount} walls; native removal encoded");
 Console.WriteLine($"Installed animation: {scrolls} UV effects, {sequences.Length} texture playback keys, {packed.Length} packed instances; model and frame decoded");
 Console.WriteLine($"Pure Rockport still indexes {stock.PlacementCount} objects, independent of W2C");
 Console.WriteLine($"{mounted.Quality}: {mounted.Build}, {graph.Edges.Count} CARP links");
 return;
}
if (args is ["--assembly", _] or ["--assembly", _, _])
{
 var source = new WorldAssemblies(new GameLibrary()).Open(args[1]);
 using var stream = source.GetAssembly();
 using var bins = new BinaryReader(stream, System.Text.Encoding.UTF8, leaveOpen: true);
 var count = bins.ReadInt32();
 long triangles = 0;
 var materials = new HashSet<uint>();
 var layers = new Dictionary<uint,long>();
 for (int i=0;i<count;i++)
 {
  uint layer=bins.ReadUInt32(), hash=bins.ReadUInt32();
  int vertices=bins.ReadInt32(), indices=bins.ReadInt32();
  Assert(vertices>0&&indices>0&&indices%3==0,"Complete triangles in each batch");
  stream.Seek(20L*vertices+4L*indices,SeekOrigin.Current);
  triangles+=indices/3;
  layers[layer]=layers.GetValueOrDefault(layer)+indices/3;
  if(hash!=0&&materials.Add(hash))
  {
   using var texture=source.GetTexture(hash);
   if (texture==null) materials.Remove(hash);
  }
 }
 Assert(stream.Position==stream.Length&&triangles>0&&materials.Count>0,"Assembly geometry and stock textures");
 Console.WriteLine($"{args[1]} {source.Source.LayoutName}: {source.SectionCount} sections, {source.PlacementCount} placements, {triangles} triangles, {materials.Count} resolved textures, {stream.Length} bytes");
 Console.WriteLine(string.Join(", ",layers.Select(pair=>$"{(MwWorld.Layer)pair.Key}={pair.Value}")));
 if(args.Length==3){stream.Position=0;using var output=File.Create(args[2]);stream.CopyTo(output);}
 return;
}
foreach(string input in args) {
 if(Path.GetFileName(input).Equals("STREAML5RA.BUN",StringComparison.OrdinalIgnoreCase)) {
  string master=Path.Combine(Path.GetDirectoryName(input)!,"L5RA.BUN");
  var layout=File.ReadAllBytes(master);
  var source=new MwSource(input,new FileInfo(input).Length,Carbon:true);
  var world=new MwWorld(layout,source);
  var catalog=JsonSerializer.SerializeToElement(world.Catalog);
  var sections=catalog.GetProperty("sections").EnumerateArray()
    .Where(area=>area.GetProperty("id").GetInt32()>=0&&Math.Abs(area.GetProperty("x").GetSingle())+Math.Abs(area.GetProperty("z").GetSingle())>50)
    .OrderByDescending(area=>area.GetProperty("count").GetInt32()).Take(24).ToArray();
  Console.WriteLine($"Palmont: {world.SectionCount} indexed sections, {world.PlacementCount} placements, {world.TextureCount} textures, {catalog.GetProperty("sections").GetArrayLength()} renderable pages.");
  int triangles=0,ground=0;
  var textured=new HashSet<uint>();
  foreach(var section in sections) {
   using var stream=world.GetSection(section.GetProperty("id").GetInt32());
   using var reader=new BinaryReader(stream!);
   int batches=reader.ReadInt32();
   for(int batch=0;batch<batches;batch++) {
    int layer=reader.ReadInt32();
    uint texture=reader.ReadUInt32();
    int vertices=reader.ReadInt32(),indices=reader.ReadInt32();
    if(layer==(int)MwWorld.Layer.PlacementGround)ground+=indices/3;else triangles+=indices/3;
    stream!.Seek(20L*vertices+4L*indices,SeekOrigin.Current);
    if(texture!=0&&!textured.Contains(texture)){
     using var image=world.GetTexture(texture);
     if(image!=null)textured.Add(texture);
    }
   }
   Assert(stream!.Position==stream.Length,"Palmont mesh stream length");
  }
  Console.WriteLine($"Palmont sample: {triangles:N0} triangles, {ground:N0} ground triangles, {textured.Count:N0} texture references in 24 sectors.");
  Assert(world.SectionCount>500&&world.PlacementCount>20000&&triangles>5000&&ground>2000&&textured.Count>100,"Palmont world meshes and textures");
  Assert(NativeGraph.Read(layout,"L5RA.BUN").View != null, "Palmont CARP");
  CheckAssets(world);CheckMotion(world,false);CheckCarpCurves(layout,"L5RA.BUN");
  continue;
 }
 if(Path.GetFileName(input).Equals("STREAML8R_MW2.BUN",StringComparison.OrdinalIgnoreCase)) {
  var layout=File.ReadAllBytes(Path.Combine(Path.GetDirectoryName(input)!,"L8R_MW2.BUN"));
  var world=new MwWorld(layout,new MwSource(input,new FileInfo(input).Length,Undercover:true));
  int MaterialFaces(int sectionId,uint material)
  {
   using var data=world.GetSection(sectionId)!;
   using var meshReader=new BinaryReader(data);
   int faces=0;
   for(int count=meshReader.ReadInt32();count>0;count--)
   {
    meshReader.ReadUInt32();
    uint texture=meshReader.ReadUInt32();
    int vertices=meshReader.ReadInt32(),indices=meshReader.ReadInt32();
    data.Seek(20L*vertices+4L*indices,SeekOrigin.Current);
    if(texture==material)faces+=indices/3;
   }
   return faces;
  }
  Assert(MaterialFaces(2565,0x80058c1a)==0,"The ferry terminal's far LOD has no standalone scenery placement");
  Assert(MaterialFaces(2474,0x07c88a44)==608,"Only the placed city tower contributes its glass geometry");
  CheckMotion(world,false);CheckCarpCurves(layout,"L8R_MW2.BUN");
  var catalog=JsonSerializer.SerializeToElement(world.Catalog);
  var tunnel=catalog.GetProperty("sections").EnumerateArray().Single(s=>s.GetProperty("name").GetString()=="C205");
  using(var shadowPage=world.GetSection(tunnel.GetProperty("id").GetInt32())!)
  using(var shadowReader=new BinaryReader(shadowPage))
  {
   int batchCount=shadowReader.ReadInt32();bool hasVertexShadow=false;
   for(int batch=0;batch<batchCount;batch++)
   {
    var layer=shadowReader.ReadInt32();var hash=shadowReader.ReadUInt32();
    var vertexCount=shadowReader.ReadInt32();var indexCount=shadowReader.ReadInt32();
    Assert(hash!=0x41e64e85,"Undercover tunnel shadow uses vertex color instead of the stock debug texture");
    for(int vertex=0;vertex<vertexCount;vertex++)
    {
     shadowPage.Seek(12,SeekOrigin.Current);float opacity=shadowReader.ReadSingle();shadowReader.ReadSingle();
     if(layer==(int)MwWorld.Layer.Shadows&&hash==0&&opacity>0&&opacity<=1)hasVertexShadow=true;
    }
    shadowPage.Seek(indexCount*4L,SeekOrigin.Current);
   }
   Assert(hasVertexShadow,"C205 tunnel vertices provide shadow opacity");
  }
  var section=catalog.GetProperty("sections").EnumerateArray().Single(s=>s.GetProperty("name").GetString()=="E55");
  using var page=world.GetSection(section.GetProperty("id").GetInt32())!;
  using var reader=new BinaryReader(page);
  int batches=reader.ReadInt32(),triangles=0,ground=0;
  var textures=new HashSet<uint>();
  for(int batch=0;batch<batches;batch++){
   uint layer=reader.ReadUInt32(),hash=reader.ReadUInt32();
   int numVertices=reader.ReadInt32(),numIndices=reader.ReadInt32();
   page.Seek(numVertices*20L+numIndices*4L,SeekOrigin.Current);
   if(layer==(uint)MwWorld.Layer.PlacementGround)ground+=numIndices/3;else triangles+=numIndices/3;
   if(hash==0||textures.Contains(hash))continue;
   using var texture=world.GetTexture(hash);
   if(texture!=null)textures.Add(hash);
  }
  Assert(world.SectionCount==4434&&world.TextureCount>2000&&section.GetProperty("y").GetSingle() is >100 and <300&&
    triangles>3000&&ground>500&&textures.Count>8&&page.Position==page.Length,"Undercover Tri-City Bay geometry and textures");
  Console.WriteLine($"Tri-City Bay: {world.SectionCount} sections, {world.TextureCount} textures. E55: {triangles} triangles and {textures.Count} materials with textures");
  continue;
 }
 if(Path.GetFileName(input).Equals("STREAML4RA.BUN",StringComparison.OrdinalIgnoreCase)) {
  var layout=File.ReadAllBytes(Path.Combine(Path.GetDirectoryName(input)!,"L4RA.BUN"));
  var world=new MwWorld(layout,new MwSource(input,new FileInfo(input).Length,Ug2:true));
  CheckMotion(world,true);
  var catalog=JsonSerializer.SerializeToElement(world.Catalog);
  var first=catalog.GetProperty("sections").EnumerateArray().Single(s=>s.GetProperty("name").GetString()=="A30");
  using var page=world.GetSection(first.GetProperty("id").GetInt32())!;
  using var reader=new BinaryReader(page);
  int batches=reader.ReadInt32(),triangles=0,ground=0,textures=0,palettes=0;
  for(int batch=0;batch<batches;batch++){
   uint layer=reader.ReadUInt32(),hash=reader.ReadUInt32();
   int vertices=reader.ReadInt32(),indices=reader.ReadInt32();
   page.Seek(vertices*20L+indices*4L,SeekOrigin.Current);
   if(layer==(uint)MwWorld.Layer.PlacementGround)ground+=indices/3;else triangles+=indices/3;
   if(hash==0)continue;
   using var texture=world.GetTexture(hash);
   if(texture==null)continue;
   using var tex=new BinaryReader(texture);
   var w=tex.ReadInt32();var h=tex.ReadInt32();
   if(tex.ReadUInt32()==0x41424752){Assert(texture.Length==20L+w*h*4L,"UG2 palettised RGBA");palettes++;}
   textures++;
  }
  Assert(world.SectionCount==393&&world.PlacementCount>35000&&textures>10&&triangles>2000&&ground>300&&palettes>0&&page.Position==page.Length,
   "UG2 Bayview section and material decoding");
  Console.WriteLine($"Bayview: {world.SectionCount} sections, {world.PlacementCount} placements, {triangles} triangles at A30, {palettes} palettised batches");
  continue;
 }
 if (Path.GetFileName(input).Equals("L5RA.BUN", StringComparison.OrdinalIgnoreCase) &&
     Directory.EnumerateFiles(Path.GetDirectoryName(input)!, "STREAML5RA_0x*.BUN").Any()) {
  var layout=File.ReadAllBytes(input);
  var world=new MwWorld(layout,new MwSource(input,layout.LongLength,World:true));
  CheckMotion(world,false);
  var catalog=JsonSerializer.SerializeToElement(world.Catalog);
  var nearby=catalog.GetProperty("sections").EnumerateArray()
   .Where(area=>area.GetProperty("id").GetInt32()>=0)
   .OrderBy(area=>Math.Pow(area.GetProperty("x").GetSingle()-4000,2)+Math.Pow(area.GetProperty("z").GetSingle()-560,2))
   .Take(10).ToArray();
  int triangles=0,groundTriangles=0;
  var textures=new HashSet<uint>();
  foreach(var area in nearby) {
   using var mesh=world.GetSection(area.GetProperty("id").GetInt32());
   using var reader=new BinaryReader(mesh!);
   int count=reader.ReadInt32();
   for(int batch=0;batch<count;batch++) {
    int layer=reader.ReadInt32();
    uint texture=reader.ReadUInt32();
    int vertices=reader.ReadInt32(), indices=reader.ReadInt32();
    if(layer==(int)MwWorld.Layer.PlacementGround)groundTriangles+=indices/3;
    else triangles+=indices/3;
    mesh!.Seek(20L*vertices+4L*indices,SeekOrigin.Current);
    if(texture==0||textures.Contains(texture)) continue;
    using var tex=world.GetTexture(texture);
    if(tex!=null)textures.Add(texture);
   }
   Assert(mesh!.Position==mesh.Length,"World section length");
  }
  Assert(world.SectionCount>700 && world.PlacementCount>15000 && triangles>3000 && textures.Count>=25 && groundTriangles>3000,
   "NFS World mesh and texture sample");
  Console.WriteLine($"NFS World: {world.SectionCount} indexed sections, {world.PlacementCount} placements, {world.TextureCount} textures; {triangles:N0} triangles and {textures.Count} textures in ten nearby sections");
  CheckAssets(world);
  continue;
 }
 if (Path.GetFileName(input).Equals("STREAML2RA.BUN", StringComparison.OrdinalIgnoreCase)) {
  var layout = File.ReadAllBytes(Path.Combine(Path.GetDirectoryName(input)!, "L2RA.BUN"));
  var world = new MwWorld(layout,new MwSource(input,new FileInfo(input).Length));
  CheckMotion(world,true);CheckCarpCurves(layout,"L2RA.BUN");
  Assert(world.SectionCount == 720 && world.TextureCount > 3000 && world.PlacementCount > 10000, "MW world catalog");
  var catalog = JsonSerializer.SerializeToElement(world.Catalog);
  var nearby = catalog.GetProperty("sections").EnumerateArray().First(v=>v.GetProperty("name").GetString()=="A41");
  using var rockport = world.GetSection(nearby.GetProperty("id").GetInt32());
  using var reader = new BinaryReader(rockport!);
  int batchCount = reader.ReadInt32();
  int triangleCount = 0;
  var layers = new HashSet<uint>();
  var textured = new HashSet<uint>();
  for(int batch=0;batch<batchCount;batch++) {
   layers.Add(reader.ReadUInt32());
   uint material=reader.ReadUInt32();
   int vertices=reader.ReadInt32(), indices=reader.ReadInt32();
   triangleCount+=indices/3;
   if(batch==0) {
    float x = reader.ReadSingle(), y = reader.ReadSingle(), z = reader.ReadSingle();
    Console.WriteLine($"A41 vertex {x:F2} {y:F2} {z:F2}");
    Assert(x is > 100 and < 700 && y is > 120 and < 220 && z is > -2900 and < -2000, "MW world axes");
    reader.BaseStream.Position -= 12;
   }
   reader.BaseStream.Seek(20*vertices+4*indices,SeekOrigin.Current);
   if (material!=0 && !textured.Contains(material)) {
    using var texture = world.GetTexture(material);
    if(texture != null) {
     using var header=new BinaryReader(texture);
     int width=header.ReadInt32(), height=header.ReadInt32();
     uint codec=header.ReadUInt32();
     int alpha=header.ReadInt32(), mips=header.ReadInt32();
     Assert(width>0 && height>0 && mips>0 && alpha is >=0 and <=3 &&
       codec is 0x31545844 or 0x33545844 or 0x35545844, "MW texture header");
     textured.Add(material);
    }
   }
  }
  Assert(layers.Count >= 4 && triangleCount >= 3000 && textured.Count >= 10 &&
      reader.BaseStream.Position==reader.BaseStream.Length, "MW meshes and layer batches");
  Console.WriteLine($"Rockport: {world.SectionCount} indexed sections, {world.PlacementCount} placements, {world.TextureCount} textures. A41: {triangleCount} triangles in {layers.Count} layers, {textured.Count} textures");
  CheckAssets(world);
  if (Environment.GetEnvironmentVariable("ZL_VALIDATE_ALL_SECTIONS")=="1") {
   int populated=0, empty=0;
   long triangles=0;
   foreach (var area in catalog.GetProperty("sections").EnumerateArray()) {
    using var tile = world.GetSection(area.GetProperty("id").GetInt32());
    using var binary = new BinaryReader(tile!);
    int drawCount=binary.ReadInt32();
    if(drawCount==0) { empty++; continue; }
    populated++;
    for(int batch=0;batch<drawCount;batch++) {
     binary.ReadUInt32();binary.ReadUInt32();
     int v=binary.ReadInt32(), n=binary.ReadInt32();
     triangles+=n/3;
     tile!.Seek((long)v*20+(long)n*4,SeekOrigin.Current);
    }
    Assert(tile!.Position==tile.Length,"MW section length");
   }
   Console.WriteLine($"Decoded {populated} pages with geometry, {empty} empty scenery pages, {triangles:N0} triangles");
  }
  continue;
 }
 var bytes=File.ReadAllBytes(input);
 if(input.EndsWith(".frsworld",StringComparison.OrdinalIgnoreCase)){
  var imported=JsonSerializer.SerializeToElement(Files.Frs(bytes));
  Console.WriteLine($"{Path.GetFileName(input)}: entries={imported.GetProperty("entries").GetArrayLength()} road layers={imported.GetProperty("roads").GetArrayLength()}");
  var path=Path.Combine(Path.GetTempPath(),Guid.NewGuid()+".zlworld");
  try{
   Files.Save(path,"{\"name\":\"往復\"}",new SourceData(Path.GetFileName(input),bytes));
   var (scene,original,_)=Files.Open(path);
   Assert(original!.Bytes.SequenceEqual(bytes)&&scene.Contains("往復"),"source retention");
  }finally{File.Delete(path);}
  continue;
 }
 var graph=NativeGraph.Read(bytes,Path.GetFileName(input));
 Assert(graph.Apply(bytes,JsonSerializer.SerializeToElement(new {})).SequenceEqual(bytes),"unaltered round trip");
 int i=graph.Nodes.Count/2;
 var point=graph.Nodes[i].ToArray();point[0]+=1.25f;
 object edit=graph.IsRoutes?(graph.Speeds[i]+1)%256:point;
 var result=graph.Apply(bytes,JsonSerializer.SerializeToElement(new Dictionary<string,object>{{i.ToString(),edit}}));
 var back=NativeGraph.Read(result,Path.GetFileName(input));
 int delta=bytes.Where((b,k)=>b!=result[k]).Count();
 Assert(delta>0 && delta<=(graph.IsRoutes?1:4),"unrelated bytes changed");
 Assert(graph.IsRoutes?back.Speeds[i]==(int)edit:back.Nodes[i].SequenceEqual(point),"edited value");
 if(graph.IsRoutes&&Path.GetFileName(input).Equals("RoutesFreeRoam.bin",StringComparison.OrdinalIgnoreCase))
 {
  Assert(graph.RouteLanes.Count==graph.Nodes.Count&&graph.RouteSplices.Count>100,"UG2 lane data and connections");
  uint permissions=graph.RouteFlags[i]^(1u<<25);
  var changes=JsonSerializer.SerializeToElement(new {
   nodes=new{}, drafts=Array.Empty<int>(),routePermissions=new Dictionary<int,uint>{{i,permissions}}
  });
  var edited=graph.ApplyAdvanced(bytes,changes);
  var read=NativeGraph.Read(edited,Path.GetFileName(input));
  Assert(read.RouteFlags[i]==permissions&&bytes.Where((value,index)=>value!=edited[index]).Count()==1,"UG2 traffic permission round trip");
  var moved=graph.Nodes[i].ToArray();moved[0]+=1.25f;moved[1]+=.125f;
  var move=JsonSerializer.SerializeToElement(new {
   nodes=new{},drafts=Array.Empty<int>(),routePositions=new Dictionary<int,float[]>{{i,moved}}
  });
  var rebuilt=NativeGraph.Read(graph.ApplyAdvanced(bytes,move),Path.GetFileName(input));
  Assert(rebuilt.Nodes[i].SequenceEqual(moved)&&rebuilt.RouteSplices.Count==graph.RouteSplices.Count&&rebuilt.RouteFlags[i]==graph.RouteFlags[i],
   "UG2 native CARP node moves preserve graph splices and flags");
  Console.WriteLine($"UG2: {graph.RouteSplices.Count} route connections; single-byte permission edit verified");
 }
 Console.WriteLine($"{graph.Game}: {graph.Nodes.Count} nodes, {graph.Edges.Count} edges, {delta} changed bytes");
}
