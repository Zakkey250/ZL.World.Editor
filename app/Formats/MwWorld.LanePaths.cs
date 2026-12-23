using System.Buffers.Binary;
using System.Numerics;

namespace ZL;

internal sealed partial class MwWorld
{
    // Match W2CtoMW world_united_roads.native_polygons. MW shares the path
    // directory with scenery visibility. Keep its records, but the replacement
    // CARP cost grid only references the newly authored polygons.
    internal static (byte[] Layout,ushort[] Paths) AddLanePaths(byte[] master,WorldPhysicsTransfer.Network network)
    {
        static void Require(bool ok)
        {
            if(!ok)throw new InvalidDataException("MW の道路ポリゴンまたは可視セクション一覧が未対応の形式です。");
        }
        var parent=Chunks(master,0,master.Length).Single(c=>c.Id==0x80034150);
        var children=Chunks(master,parent.Start,parent.End).ToArray();
        Require(children.Length>0&&children[^1].End==parent.End);
        var index=children.Single(c=>c.Id==0x34151);
        var polygons=children.Single(c=>c.Id==0x34152);
        var visible=children.Single(c=>c.Id==0x34153);
        Require(index.Size>=8);
        int count=checked((int)U32(master,index.Start+4));
        Require(count<=(index.Size-8)/2);
        // Stock has duplicate index entries. Preserve their multiplicity.
        var ids=Enumerable.Range(0,count).Select(i=>U16(master,index.Start+8+2*i)).ToList();
        var used=ids.ToHashSet();
        for(int p=polygons.Start;p<polygons.End;)
        {
            Require(p+36<=polygons.End&&U32(master,p)==11&&U32(master,p+4)==11);
            int n=master[p+10]; // +11 is an independent flag in stock MW.
            Require(n>=3&&p+36+8*n<=polygons.End);
            used.Add(U16(master,p+8));p+=36+8*n;
        }
        var rows=new SortedDictionary<ushort,byte[]>();
        for(int p=visible.Start;p<visible.End;)
        {
            Require(p+20<=visible.End&&U32(master,p)==11&&U32(master,p+4)==11);
            int size=20+2*master[p+15];
            Require(p+size<=visible.End);
            ushort key=U16(master,p+12);
            rows.Add(key,master.AsSpan(p,size).ToArray());used.Add(key);p+=size;
        }
        Require(rows.TryGetValue(2028,out var template)&&template.Length>=22);
        var free=Enumerable.Range(1,2029).Select(id=>(ushort)id).Where(id=>!used.Contains(id)).ToArray();
        if(free.Length==0)throw new InvalidDataException("MW の道路ポリゴン用の空き ID がありません。");
        var paths=new ushort[network.Edges.Count];
        // Group spatially instead of relying on draft order. A Bézier curve is
        // contained in the convex hull of all four of its control points.
        var segments=network.Edges.Select((e,i)=>
        {
            var a=network.Nodes[e.A];var b=network.Nodes[e.B];
            Vector3[] points=(e.Flags&CriterionCarp.Curved)!=0?[a,e.C1,e.C2,b]:[a,b];
            return (Ordinal:i,Mid:(a+b)*.5f,Points:points);
        }).ToArray();
        var tile=128f;
        var groups=Group();
        while(groups.Length>free.Length&&tile<262144){tile*=2;groups=Group();}
        if(groups.Length>free.Length)throw new InvalidDataException("MW の道路ポリゴンが不足しています。");
        (int Ordinal,Vector3 Mid,Vector3[] Points)[][] Group()=>segments
            .GroupBy(s=>(MathF.Floor(s.Mid.X/tile),MathF.Floor(s.Mid.Z/tile))).Select(g=>g.ToArray()).ToArray();

        using var additions=new MemoryStream();
        using var writer=new BinaryWriter(additions);
        for(int i=0;i<groups.Length;i++)
        {
            ushort key=free[i];
            var group=groups[i];
            var points=group.SelectMany(s=>s.Points).ToArray();
            float l=points.Min(p=>p.X)-9,r=points.Max(p=>p.X)+9,b=-points.Max(p=>p.Z)-9,t=-points.Min(p=>p.Z)+9;
            writer.Write(11);writer.Write(11);writer.Write(key);writer.Write((ushort)4);
            foreach(float v in new[]{l,b,r,t,(l+r)*.5f,(b+t)*.5f,l,b,r,b,r,t,l,t})writer.Write(v);
            var row=(byte[])template!.Clone();
            BinaryPrimitives.WriteUInt16LittleEndian(row.AsSpan(12),key);
            row[14]=1;row.AsSpan(16).Clear();
            BinaryPrimitives.WriteUInt16LittleEndian(row.AsSpan(16),1);
            BinaryPrimitives.WriteUInt16LittleEndian(row.AsSpan(18),key);
            ids.Add(key);rows.Add(key,row);
            foreach(var segment in group)paths[segment.Ordinal]=key;
        }
        ids.Sort();
        int rowBytes=rows.Values.Sum(row=>row.Length);
        int indexBytes=Math.Max(index.Size,8+2*ids.Count);
        int growth=checked((int)additions.Length+rowBytes-visible.Size+indexBytes-index.Size);
        int padding=(-growth)&127;
        using var output=new MemoryStream();
        using var dest=new BinaryWriter(output);
        dest.Write(master,0,parent.Start-4);
        dest.Write(parent.Size+growth+padding);
        foreach(var c in children)
        {
            dest.Write(c.Id);
            switch(c.Id)
            {
                case 0x34151:
                    dest.Write(indexBytes+padding);dest.Write(U32(master,index.Start));dest.Write(ids.Count);
                    foreach(var id in ids)dest.Write(id);
                    dest.Write(new byte[indexBytes+padding-8-2*ids.Count]);
                    break;
                case 0x34152:
                    dest.Write(c.Size+(int)additions.Length);dest.Write(master,c.Start,c.Size);additions.WriteTo(output);
                    break;
                case 0x34153:
                    dest.Write(rowBytes);
                    foreach(var row in rows.Values)dest.Write(row);
                    break;
                default:
                    dest.Write(c.Size);dest.Write(master,c.Start,c.Size);
                    break;
            }
        }
        dest.Write(master,parent.End,master.Length-parent.End);
        Require(output.Length==master.Length+growth+padding);
        return (output.ToArray(),paths);
    }
}
