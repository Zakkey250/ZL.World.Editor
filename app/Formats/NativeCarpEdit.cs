using System.Buffers.Binary;
using System.Text.Json;
using System.Numerics;

namespace ZL;

internal sealed partial class NativeGraph
{
    private const uint HeaderTag=0x524E6864, NodesTag=0x524E6E64, LinksTag=0x524E7367, RoadsTag=0x524E7264, ProfilesTag=0x524E7066;

    public byte[] ApplyAdvanced(byte[] data, JsonElement project)
    {
        var edits=project.GetProperty("nodes");
        var copy=Apply(data,edits);
        if(IsRoutes)
        {
            if(project.GetProperty("drafts").GetArrayLength()!=0)
                throw new InvalidDataException("UG2のカーブ下書きはZLプロジェクトに保存できます。Routes出力では既存ノードの速度・通行設定を編集できます。");
            if(project.TryGetProperty("routePermissions",out var permissions))
                foreach(var entry in permissions.EnumerateObject())
                {
                    Check(int.TryParse(entry.Name,out int id)&&id>=0&&id<RouteFlags.Count);
                    uint flags=(RouteFlags[id]&~RoutePermissionMask)|(entry.Value.GetUInt32()&RoutePermissionMask);
                    BinaryPrimitives.WriteUInt32LittleEndian(copy.AsSpan(offsets[id]+12),flags);
                }
            if(project.TryGetProperty("routePositions",out var positions))ApplyRoutePositions(copy,positions);
            return copy;
        }
        var controls=project.GetProperty("links");
        if(project.TryGetProperty("traffic",out var changes))
            foreach(var entry in changes.EnumerateObject())
            {
                Check(int.TryParse(entry.Name,out int i)&&i>=0&&i<trafficOffsets.Count);
                BinaryPrimitives.WriteUInt32LittleEndian(copy.AsSpan(trafficOffsets[i]),entry.Value.GetUInt32());
            }
        var changedCurves=new Dictionary<int,Vector3[]>();
        var profiles=project.GetProperty("profiles");
        var newRoads=project.GetProperty("drafts");
        foreach(var entry in profiles.EnumerateObject())
        {
            Check(int.TryParse(entry.Name,out int index)&&index>=0&&index<NodeProfiles.Count);
            Write16(copy,offsets[index]+14,Profile(entry.Value.GetInt32()));
        }
        for(int i=0;i<Edges.Count;i++)
        {
            var link=Links[i]; int a=Edges[i][0], b=Edges[i][1];
            bool edited=controls.TryGetProperty(i.ToString(),out var e);
            if(!edited&&!edits.TryGetProperty(a.ToString(),out _)&&!edits.TryGetProperty(b.ToString(),out _))continue;
            var start=Point(copy,a); var end=Point(copy,b);
            Vector3 Relative(float[]? handle,int id,Vector3 moved,Vector3 straight)=>handle==null?straight:moved+Point(handle)-Point(Nodes[id]);
            var c1=edited&&e.TryGetProperty("c1",out var value1)?ReadPoint(value1):Relative(link.c1,a,start,Vector3.Lerp(start,end,1f/3));
            var c2=edited&&e.TryGetProperty("c2",out var value2)?ReadPoint(value2):Relative(link.c2,b,end,Vector3.Lerp(start,end,2f/3));
            int flags=edited&&e.TryGetProperty("flags",out var f)?f.GetInt32():link.flags;
            if(edited&&!e.TryGetProperty("c1",out _)&&!e.TryGetProperty("c2",out _)&&
                !edits.TryGetProperty(a.ToString(),out _)&&!edits.TryGetProperty(b.ToString(),out _)&&
                ((flags^link.flags)&256)==0)
            {
                Write16(copy,linkOffsets[i]+10,flags);
                continue;
            }
            WriteCurve(copy,linkOffsets[i],flags,start,c1,c2,end);
            changedCurves[i]=(flags&256)!=0?[start,c1,c2,end]:[start,Vector3.Lerp(start,end,1f/3),Vector3.Lerp(start,end,2f/3),end];
        }
        if(newRoads.GetArrayLength()==0&&(!gridCells.HasValue||changedCurves.Count==0))return copy;
        return AppendRoads(copy,newRoads,changedCurves);
    }

    private void ApplyRoutePositions(byte[] bytes,JsonElement positions)
    {
        var changed=new HashSet<int>();
        foreach(var entry in positions.EnumerateObject())
        {
            Check(int.TryParse(entry.Name,out var id)&&id>=0&&id<Nodes.Count);
            var p=ReadPoint(entry.Value);Check(p.Y is >=-4096 and <=4095.875f);
            int at=offsets[id];
            BitConverter.TryWriteBytes(bytes.AsSpan(at),p.X);
            BitConverter.TryWriteBytes(bytes.AsSpan(at+4),-p.Z);
            Signed(at+18,(int)MathF.Round(p.Y*8));changed.Add(id);
        }
        foreach(var (start,count) in routes.Values)
        {
            if(count==0||!Enumerable.Range(start,count).Any(changed.Contains))continue;
            int header=offsets[start]-140;
            float total=0;
            Vector2 min=new(float.PositiveInfinity),max=new(float.NegativeInfinity);
            for(int i=0;i<count;i++)
            {
                int at=offsets[start+i];
                float x=F32(bytes,at),y=F32(bytes,at+4);
                if(i<count-1)
                {
                    int next=offsets[start+i+1];
                    float dx=F32(bytes,next)-x,dy=F32(bytes,next+4)-y;
                    float distance=Math.Max(.05f,MathF.Sqrt(dx*dx+dy*dy));
                    int length=Math.Clamp((int)MathF.Round(distance*256),1,65535);Write16(bytes,at+16,length);total+=length/256f;
                    Signed(at+24,(int)MathF.Round(dx/distance*32767));Signed(at+26,(int)MathF.Round(dy/distance*32767));
                    bytes[at+33]=unchecked((byte)Math.Clamp((int)MathF.Round(((short)U16(bytes,next+18)-(short)U16(bytes,at+18))*16/distance),-128,127));
                }
                else if(i>0)
                {
                    int previous=offsets[start+i-1];
                    bytes.AsSpan(previous+24,4).CopyTo(bytes.AsSpan(at+24,4));bytes[at+33]=bytes[previous+33];
                }
                var center=new Vector2(x,y);
                var normal=new Vector2((short)U16(bytes,at+26),-(short)U16(bytes,at+24))/32767f;
                var left=center-normal*(U16(bytes,at+20)/256f);var right=center+normal*(U16(bytes,at+22)/256f);
                min=Vector2.Min(min,Vector2.Min(left,right));max=Vector2.Max(max,Vector2.Max(left,right));
            }
            BitConverter.TryWriteBytes(bytes.AsSpan(header+64),total);
            BitConverter.TryWriteBytes(bytes.AsSpan(header+96),min.X);BitConverter.TryWriteBytes(bytes.AsSpan(header+100),min.Y);
            BitConverter.TryWriteBytes(bytes.AsSpan(header+104),max.X);BitConverter.TryWriteBytes(bytes.AsSpan(header+108),max.Y);
        }
        void Signed(int at,int value)=>BinaryPrimitives.WriteInt16LittleEndian(bytes.AsSpan(at),checked((short)value));
    }

    internal byte[] AppendTransfer(byte[] layout, WorldPhysicsTransfer.Network network,
        IReadOnlyDictionary<int, int>? connectedNodes = null, bool replace = false, ushort[]? replacementPaths = null)
    {
        Check(Game=="Most Wanted" && !ReadOnly && layout.Length>=carpEnd && network.Edges.Count>0 &&
            network.Profiles?.Count==network.Nodes.Count && tables.ContainsKey(ProfilesTag));
        Check(!replace || connectedNodes == null);
        Check(replacementPaths==null || replace&&gridCells.HasValue&&tables.ContainsKey(0x43477264)&&
            replacementPaths.Length==network.Edges.Count&&replacementPaths.All(id=>id>0));
        var extra=new List<byte[]>();
        var profiles=new List<RoadProfile>(Profiles);
        var table=tables[ProfilesTag];
        var keys=new Dictionary<string,int>(StringComparer.Ordinal);
        for(int i=0;i<table.count;i++)
            keys.TryAdd(Convert.ToHexString(layout.AsSpan(table.start+i*64,2))+
                Convert.ToHexString(layout.AsSpan(table.start+i*64+4,Profiles[i].lanes.Length*4)),i);
        int Register(RoadProfile? profile)
        {
            if(profile==null)return -1;
            Check(profile.lanes.Length<=15&&profile.middle>=0&&profile.middle<=profile.lanes.Length);
            var data=layout.AsSpan(table.start,64).ToArray();
            data[0]=(byte)profile.lanes.Length;data[1]=(byte)profile.middle;
            static uint Encode(float value)
            {
                Check(float.IsFinite(value)&&value is >=-100 and <=100);
                return unchecked((uint)(int)MathF.Round(value*(8191f/100)))&0x3fff;
            }
            for(int j=0;j<profile.lanes.Length;j++)
            {
                var lane=profile.lanes[j];
                uint word=(uint)lane.type|Encode(lane.width)<<4|Encode(lane.offset)<<18;
                BinaryPrimitives.WriteUInt32LittleEndian(data.AsSpan(4+j*4),word);
            }
            string key=Convert.ToHexString(data.AsSpan(0,2))+Convert.ToHexString(data.AsSpan(4,profile.lanes.Length*4));
            if(keys.TryGetValue(key,out int found))return found;
            int index=profiles.Count;
            Check(index<32767);
            keys.Add(key,index);profiles.Add(profile);extra.Add(data);
            return index;
        }
        var profileIds=network.Profiles!.Select(Register).ToArray();
        static float[] Coordinates(Vector3 v)=>[v.X,v.Y,v.Z];
        object Endpoint(int node) => connectedNodes != null && connectedNodes.TryGetValue(node, out int existing)
            ? existing : Coordinates(network.Nodes[node]);
        var drafts=JsonSerializer.SerializeToElement(network.Edges.Select(link=>new {
            a=Endpoint(link.A),b=Endpoint(link.B),
            c1=Coordinates(link.C1),c2=Coordinates(link.C2),flags=link.Flags,
            nodeA=link.A,nodeB=link.B,profileA=profileIds[link.A],profileB=profileIds[link.B]
        }));
        return AppendRoads((byte[])layout.Clone(),drafts,[],profiles,extra,replace,replacementPaths);
    }

    // AppendRoads retains the original tables and appends the new ones inside
    // CARP. Record the changed header bytes so W2C can verify its original SHA.
    internal object RoadOverlayProof(byte[] original,byte[] overlay,string build)
    {
        int added=overlay.Length-original.Length;
        Check(added>0 && original.AsSpan(carpEnd).SequenceEqual(overlay.AsSpan(carpEnd+added)) &&
              original.AsSpan(0,carpStart-4).SequenceEqual(overlay.AsSpan(0,carpStart-4)));
        var edits=new List<int[]>();
        for(int i=carpStart-4;i<carpEnd;i++)
            if(original[i]!=overlay[i])edits.Add([i,original[i]]);
        Check(edits.Count is >0 and <=4096);
        return new {schema=1,build,chunk=carpStart-8,end=carpEnd,added,edits,
            result=Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(overlay)).ToLowerInvariant()};
    }

    private byte[] AppendRoads(byte[] copy,JsonElement drafts,Dictionary<int,Vector3[]> changedCurves,
        List<RoadProfile>? transferProfiles=null,List<byte[]>? extraProfiles=null,bool replace=false,ushort[]? replacementPaths=null)
    {
        bool transferred=transferProfiles!=null;
        var allProfiles=transferProfiles??Profiles;
        Check(tables.ContainsKey(HeaderTag)&&tables.ContainsKey(NodesTag)&&tables.ContainsKey(LinksTag)&&
            tables.ContainsKey(RoadsTag)&&tables.ContainsKey(ProfilesTag)&&drafts.GetArrayLength()<(transferred?32767:2000));
        var nt=tables[NodesTag];var lt=tables[LinksTag];var rt=tables[RoadsTag];
        if(replace)
        {
            foreach(var table in new[]{nt,lt,rt})
                copy.AsSpan(table.start,table.count*table.size).Clear();
            nt.count=lt.count=rt.count=0;
        }
        if(transferred&&lt.count+drafts.GetArrayLength()>=32767)
            throw new InvalidDataException("The destination CARP does not have room for this many imported links. Use a smaller area or a base layout with fewer links.");
        var nodeData=new byte[(nt.count+drafts.GetArrayLength()*2)*32];
        var linkData=new byte[(lt.count+drafts.GetArrayLength())*22];
        var roadData=new byte[(rt.count+drafts.GetArrayLength())*8];
        copy.AsSpan(nt.start,nt.count*32).CopyTo(nodeData);
        copy.AsSpan(lt.start,lt.count*22).CopyTo(linkData);
        copy.AsSpan(rt.start,rt.count*8).CopyTo(roadData);
        var newNodes=new Dictionary<Vector3,int>();
        var transferNodes=new Dictionary<int,int>();
        int nc=nt.count,lc=lt.count,rc=rt.count;
        int defaultProfile=Profiles.FindIndex(p=>p.middle>0&&p.middle<p.lanes.Length&&p.lanes.Count(lane=>lane.type==1)==2);
        if(defaultProfile<0)defaultProfile=0;
        (int,Vector3) Endpoint(JsonElement element,int profile,int? transferId=null)
        {
            if(element.ValueKind==JsonValueKind.Number)
            {
                int existing=element.GetInt32();Check(existing>=0&&existing<nt.count);return (existing,Point(copy,existing));
            }
            var point=ReadPoint(element);
            if(transferId is int id)
            {
                if(transferNodes.TryGetValue(id,out int mapped))return (mapped,point);
            }
            else if(newNodes.TryGetValue(point,out int found))return (found,point);
            int index=nc++, at=index*32;
            Check(index<32767&&profile>=0&&profile<allProfiles.Count);
            WritePosition(nodeData,at,point);Write16(nodeData,at+12,index);
            Write16(nodeData,at+14,profile);
            nodeData.AsSpan(at+17,15).Fill(0xaa);
            if(transferId is int key)transferNodes.Add(key,index);
            else newNodes.Add(point,index);
            return (index,point);
        }
        void Attach(int node,int segment)
        {
            int at=node*32, degree=nodeData[at+16];Check(degree<7);
            nodeData[at+16]++;
            Write16(nodeData,at+18+degree*2,segment);
        }
        foreach(var draft in drafts.EnumerateArray())
        {
            int inherited=defaultProfile;
            if(draft.GetProperty("a").ValueKind==JsonValueKind.Number)
            {
                int index=draft.GetProperty("a").GetInt32();
                if(index>=0&&index<nt.count)inherited=U16(copy,offsets[index]+14);
            }
            int pf=draft.TryGetProperty("profile",out var chosen)&&chosen.GetInt32()>=0?Profile(chosen.GetInt32()):inherited;
            int startProfile=transferred?draft.GetProperty("profileA").GetInt32():pf;
            int endProfile=transferred?draft.GetProperty("profileB").GetInt32():pf;
            if(startProfile<0)startProfile=pf;
            if(endProfile<0)endProfile=pf;
            var (a,p)=Endpoint(draft.GetProperty("a"),startProfile,transferred?draft.GetProperty("nodeA").GetInt32():null);
            var (b,q)=Endpoint(draft.GetProperty("b"),endProfile,transferred?draft.GetProperty("nodeB").GetInt32():null);
            Check(a!=b&&lc<32767&&rc<32767);
            int flags=draft.GetProperty("flags").GetInt32();
            bool connector=(flags&8)!=0;
            int link=lc++, road=connector?ushort.MaxValue:rc++, at=link*22;
            var h1=ReadPoint(draft.GetProperty("c1"));var h2=ReadPoint(draft.GetProperty("c2"));
            Write16(linkData,at,a);Write16(linkData,at+2,b);Write16(linkData,at+6,road);Write16(linkData,at+8,link);
            float length=WriteCurve(linkData,at,flags,p,h1,h2,q);
            if(!connector)
            {
                int roadAt=road*8;
                Write16(roadData,roadAt,256);Write16(roadData,roadAt+2,(int)Math.Round(length*65535/4000));
                roadData[roadAt+4]=255;
                roadData[roadAt+5]=(byte)Math.Clamp((int)Math.Round(allProfiles[startProfile].lanes.Sum(l=>Math.Max(0,l.width))*8.5),0,255);
            }
            Attach(a,link);Attach(b,link);
            changedCurves[link]=(flags&256)!=0?[p,h1,h2,q]:[p,Vector3.Lerp(p,q,1f/3),Vector3.Lerp(p,q,2f/3),q];
        }
        var hd=tables[HeaderTag];Write16(copy,hd.start+2,nc);Write16(copy,hd.start+4,lc);Write16(copy,hd.start+8,rc);
        if(transferred)Write16(copy,hd.start,allProfiles.Count);
        using var tail=new MemoryStream();
        if(drafts.GetArrayLength()>0)foreach(var (table,buf,count) in new[]{(nt,nodeData,nc),(rt,roadData,rc),(lt,linkData,lc)})
        {
            while((carpEnd+tail.Length)%16!=0)tail.WriteByte(0x11);
            int from=checked(carpEnd+(int)tail.Length);
            BinaryPrimitives.WriteInt32LittleEndian(copy.AsSpan(table.header+4),((table.size*count)<<8)|2);
            BinaryPrimitives.WriteInt32LittleEndian(copy.AsSpan(table.header+8),count);
            BinaryPrimitives.WriteInt32LittleEndian(copy.AsSpan(table.header+12),from-table.header);
            tail.Write(buf,0,count*table.size);
        }
        if(extraProfiles is { Count:>0 })
        {
            var table=tables[ProfilesTag];
            while((carpEnd+tail.Length)%16!=0)tail.WriteByte(0x11);
            int from=checked(carpEnd+(int)tail.Length);
            BinaryPrimitives.WriteInt32LittleEndian(copy.AsSpan(table.header+4),((64*allProfiles.Count)<<8)|2);
            BinaryPrimitives.WriteInt32LittleEndian(copy.AsSpan(table.header+8),allProfiles.Count);
            BinaryPrimitives.WriteInt32LittleEndian(copy.AsSpan(table.header+12),from-table.header);
            tail.Write(copy,table.start,table.count*64);
            foreach(var profile in extraProfiles)tail.Write(profile);
        }
        if(gridCells is { } cells&&changedCurves.Count>0&&tables.TryGetValue(0x43477264,out var grid))
        {
            var (bytes,count)=UpdateGrid(copy,cells.start,replace?0:cells.bytes,replace?0:cells.count,
                grid.start,changedCurves,transferred,replacementPaths);
            if(replace)copy.AsSpan(cells.start,cells.bytes).Clear();
            while((carpEnd+tail.Length)%16!=0)tail.WriteByte(0x11);
            var at=checked(carpEnd+(int)tail.Length);
            BinaryPrimitives.WriteInt32LittleEndian(copy.AsSpan(cells.header+4),(bytes.Length<<8)|2);
            BinaryPrimitives.WriteInt32LittleEndian(copy.AsSpan(cells.header+8),count);
            BinaryPrimitives.WriteInt32LittleEndian(copy.AsSpan(cells.header+12),at-cells.header);
            tail.Write(bytes);
        }
        while(tail.Length%128!=0)tail.WriteByte(0x11);
        BinaryPrimitives.WriteInt32LittleEndian(copy.AsSpan(carpStart-4),carpEnd-carpStart+(int)tail.Length);
        using var target=new MemoryStream(copy.Length+(int)tail.Length);
        target.Write(copy,0,carpEnd);tail.WriteTo(target);target.Write(copy,carpEnd,copy.Length-carpEnd);
        return target.ToArray();
    }

    private static (byte[],int) UpdateGrid(byte[] data,int at,int size,int count,int grid,Dictionary<int,Vector3[]> curves,bool expand,
        ushort[]? replacementPaths)
    {
        float minX=F32(data,grid),minZ=F32(data,grid+8),width=F32(data,grid+16);
        int rows=I32(data,grid+24),cols=I32(data,grid+28);
        Check(rows>0&&cols>0&&rows*(long)cols<=int.MaxValue&&width is >=1 and <=1000);
        int oldCols=cols,rowShift=0,colShift=0;
        if(expand)
        {
            var points=curves.Values.SelectMany(p=>p).ToArray();
            if(replacementPaths!=null)
            {
                // A replacement has no retained cells. Anchor the grid to the new
                // roads so distant projects do not allocate an empty span to MW.
                minZ=MathF.Floor((points.Min(p=>p.X)-8)/width)*width;
                minX=MathF.Floor((points.Min(p=>p.Z)-8)/width)*width;
                rows=cols=1;
            }
            int Shift(float edge,float low)=>Math.Max(0,(int)Math.Ceiling((low-edge+8)/width));
            rowShift=Shift(points.Min(p=>p.X),minZ);
            colShift=Shift(points.Min(p=>p.Z),minX);
            rows+=rowShift+Shift(minZ+rows*width,points.Max(p=>p.X));
            cols+=colShift+Shift(minX+cols*width,points.Max(p=>p.Z));
            Check(rows*(long)cols<=int.MaxValue);
            minZ-=rowShift*width;minX-=colShift*width;
            BitConverter.TryWriteBytes(data.AsSpan(grid),minX);
            BitConverter.TryWriteBytes(data.AsSpan(grid+8),minZ);
            BinaryPrimitives.WriteInt32LittleEndian(data.AsSpan(grid+24),rows);
            BinaryPrimitives.WriteInt32LittleEndian(data.AsSpan(grid+28),cols);
        }
        var cells=new SortedDictionary<int,(byte[] header,uint[][] contents)>();
        int end=at+size;
        for(int i=0;i<count;i++)
        {
            Check(at+20<=end);int id=I32(data,at+4),baseAt=at+20,bytes=0;
            Check(id>=0);
            var contents=new uint[4][];
            for(int k=0;k<4;k++)
            {
                int n=data[at+8+k],off=U16(data,at+12+2*k);
                Check(off==bytes&&baseAt+bytes+n*4<=end);
                contents[k]=Enumerable.Range(0,n).Select(j=>unchecked((uint)I32(data,baseAt+off+4*j)))
                    .Where(v=>k!=3||!curves.ContainsKey((int)v)).ToArray();
                bytes+=4*n;
            }
            var header=data.AsSpan(at,20).ToArray();
            if(expand)
            {
                id=(id/oldCols+rowShift)*cols+id%oldCols+colShift;
                BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(4),id);
            }
            cells[id]=(header,contents);at=baseAt+bytes;
        }
        Check(at==end);
        foreach(var (id,c) in curves)
        {
            float span=Vector3.Distance(c[0],c[1])+Vector3.Distance(c[1],c[2])+Vector3.Distance(c[2],c[3]);
            int steps=Math.Max(1,(int)Math.Ceiling(span/(width*.125f)));
            var touched=new HashSet<int>();
            for(int i=0;i<=steps;i++)
            {
                float t=(float)i/steps,s=1-t;var p=c[0]*s*s*s+3*c[1]*s*s*t+3*c[2]*s*t*t+c[3]*t*t*t;
                int rowLow=Math.Clamp((int)MathF.Floor((p.X-minZ-8)/width),0,rows-1),
                    rowHigh=Math.Clamp((int)MathF.Floor((p.X-minZ+8)/width),0,rows-1),
                    columnLow=Math.Clamp((int)MathF.Floor((p.Z-minX-8)/width),0,cols-1),
                    columnHigh=Math.Clamp((int)MathF.Floor((p.Z-minX+8)/width),0,cols-1);
                for(int y=rowLow;y<=rowHigh;y++)for(int x=columnLow;x<=columnHigh;x++)touched.Add(y*cols+x);
            }
            foreach(int cell in touched)
            {
                if(!cells.TryGetValue(cell,out var entry)){
                    entry=(new byte[20],new uint[4][] {[],[],[],[]});
                    BinaryPrimitives.WriteInt32LittleEndian(entry.header.AsSpan(4),cell);
                    cells[cell]=entry;
                }
                entry.contents[3]=[..entry.contents[3],(uint)id];
            }
        }
        using var content=new MemoryStream();using var writer=new BinaryWriter(content,System.Text.Encoding.UTF8,true);
        foreach(var entry in cells.Values){
            // Native CGcn stores (link preference, path polygon ID) pairs on
            // channel 0 and segment ordinals on channel 3.
            if(replacementPaths!=null)
                entry.contents[0]=entry.contents[3].Select(id=>(uint)replacementPaths[id]<<16).Distinct().Order().ToArray();
            int bytes=0;
            for(int k=0;k<4;k++){entry.header[8+k]=checked((byte)entry.contents[k].Length);Write16(entry.header,12+k*2,bytes);bytes+=entry.contents[k].Length*4;}
            writer.Write(entry.header);
            foreach(var list in entry.contents)foreach(uint value in list)writer.Write(value);
        }
        return (content.ToArray(),cells.Count);
    }

    private int Profile(int id){Check(id>=0&&id<Profiles.Count);return id;}
    private static void Write16(byte[] data,int at,int value)
        =>BinaryPrimitives.WriteUInt16LittleEndian(data.AsSpan(at),checked((ushort)value));
    private static Vector3 Point(float[] p)=>new(p[0],p[1],p[2]);
    private Vector3 Point(byte[] data,int id)
    {
        int at=offsets[id];return new(F32(data,at+8),F32(data,at+4),F32(data,at));
    }
    internal static Vector3 ReadPoint(JsonElement element)
    {
        var list=element.Deserialize<float[]>()??[];
        Check(list.Length==3&&list.All(v=>float.IsFinite(v)&&Math.Abs(v)<=100000));
        return Point(list);
    }
    private static void WritePosition(byte[] data,int at,Vector3 p)
    {
        BitConverter.TryWriteBytes(data.AsSpan(at),p.Z);BitConverter.TryWriteBytes(data.AsSpan(at+4),p.Y);BitConverter.TryWriteBytes(data.AsSpan(at+8),p.X);
    }
    private static float WriteCurve(byte[] data,int at,int flags,Vector3 a,Vector3 c1,Vector3 c2,Vector3 b)
    {
        Check(flags>=0&&flags<=ushort.MaxValue);
        float length=Vector3.Distance(a,b);
        if((flags&256)!=0)
        {
            length=0;var prev=a;
            for(int i=1;i<=64;i++){
                float t=i/64f,s=1-t;
                var next=a*s*s*s+3*c1*s*s*t+3*c2*s*t*t+b*t*t*t;
                length+=Vector3.Distance(prev,next);prev=next;
            }
        }
        Check(length>0&&length<=1000);
        Write16(data,at+4,Math.Max(1,(int)Math.Round(length*65535/1000)));
        Write16(data,at+10,flags);
        void WriteHandle(Vector3 d,int lengthAt,int bytesAt)
        {
            float len=d.Length();Check(float.IsFinite(len)&&len<=500);
            Write16(data,at+lengthAt,(int)Math.Round(len*65535/500));
            var v=len>.00001f?d*(127/len):Vector3.Zero;
            data[at+bytesAt]=unchecked((byte)(sbyte)Math.Round(v.Z));
            data[at+bytesAt+1]=unchecked((byte)(sbyte)Math.Round(v.Y));
            data[at+bytesAt+2]=unchecked((byte)(sbyte)Math.Round(v.X));
        }
        WriteHandle(c1-a,14,19);WriteHandle(c2-b,12,16);return length;
    }
}
