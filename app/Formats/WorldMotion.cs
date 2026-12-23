using System.Buffers.Binary;
using System.Text;

namespace ZL;

// EAGL world animation banks store ELF32 data addresses as relocations.
internal sealed class WorldMotion
{
    public sealed record Track(int fps,int width,float[] values);
    public sealed record Part(int parent,uint model,float[] matrix,Track? translation,Track? rotation,Track? scale);
    public sealed record Instance(int tree,int section,float speed,float delay,float[] matrix);
    private sealed record Entity(uint name,uint parent,uint model,uint tree,uint animation,byte channels,float[] matrix);
    private static readonly byte[] ElfMagic=[0x7F,0x45,0x4C,0x46];
    private readonly Dictionary<(uint,uint),Entity> entities=[];
    private readonly List<(uint tree,Instance instance)> placements=[];
    private readonly Dictionary<(uint,string),Track> tracks=[];
    public Part[][] Trees { get; private set; }=[];
    public Instance[] Instances { get; private set; }=[];

    static int S(ReadOnlySpan<byte> a,int p)=>BinaryPrimitives.ReadUInt16LittleEndian(a[p..]);
    static uint U(ReadOnlySpan<byte> a,int p)=>BinaryPrimitives.ReadUInt32LittleEndian(a[p..]);
    static int I(ReadOnlySpan<byte> a,int p)=>checked((int)U(a,p));
    static float F(ReadOnlySpan<byte> a,int p)=>BitConverter.Int32BitsToSingle(unchecked((int)U(a,p)));
    static string Text(ReadOnlySpan<byte> a,int p)
    {
        var tail=a[p..];
        int n=tail.IndexOf((byte)0);
        return n<0||n>192?"":Encoding.ASCII.GetString(tail[..n]);
    }
    static uint Hash(string s)
    {
        uint h=uint.MaxValue;
        foreach(char c in s)h=unchecked(h*33+c);
        return h;
    }
    static float[] Matrix(ReadOnlySpan<byte> data,int offset)
    {
        var m=new float[16];
        for(int i=0;i<16;i++)m[i]=F(data,offset+4*i);
        return m;
    }

    public void Read(uint kind,ReadOnlySpan<byte> bytes)
    {
        if(kind is not (0x37080 or 0x37090 or 0xe34010))return;
        while(bytes.Length>=4&&U(bytes,0)==0x11111111)bytes=bytes[4..];
        if(kind==0xe34010)
        {
            try{ReadBank(bytes);}catch(Exception e)when(e is ArgumentOutOfRangeException or IndexOutOfRangeException or OverflowException){}
            return;
        }
        int stride=kind==0x37080?112:160;
        if(bytes.Length%stride!=0)return;
        for(int i=0;i<bytes.Length;i+=stride)
        {
            var row=bytes.Slice(i,stride);
            var matrix=Matrix(row,kind==0x37080?48:64);
            if(!matrix.All(float.IsFinite))continue;
            if(kind==0x37080)
            {
                uint name=U(row,4),tree=U(row,32);
                entities.TryAdd((tree,name),new(name,U(row,8),U(row,12),tree,U(row,36),row[40],matrix));
            }
            else
            {
                float speed=F(row,16),delay=F(row,24);
                placements.Add((U(row,4),new(-1,unchecked((int)U(row,8)),speed is >0 and <=100?speed:1,
                    delay is >=0 and <=600?delay:0,matrix)));
            }
        }
    }
    public void Finish(Func<uint,bool> hasMesh)
    {
        var trees=new List<Part[]>();var ids=new Dictionary<uint,int>();
        foreach(var group in entities.Values.GroupBy(e=>e.tree))
        {
            var parts=new List<Part>();var numbers=new Dictionary<uint,int>();
            var remaining=group.ToList();
            while(remaining.Count>0)
            {
                int index=remaining.FindIndex(e=>e.name==e.tree||numbers.ContainsKey(e.parent));
                if(index<0)break;
                var e=remaining[index];remaining.RemoveAt(index);
                int parent=e.name==e.tree?-1:numbers[e.parent];
                Track? Channel(string name,int flag)=>(e.channels&flag)!=0?tracks.GetValueOrDefault((e.animation,name)):null;
                uint model=hasMesh(e.model)?e.model:0;
                numbers.Add(e.name,parts.Count);
                parts.Add(new(parent,model,e.matrix,Channel("_t",1),Channel("_q",2),Channel("_s",4)));
            }
            if(parts.All(p=>p.model==0)||parts.All(p=>p.translation==null&&p.rotation==null&&p.scale==null))continue;
            ids[group.Key]=trees.Count;trees.Add([..parts]);
        }
        Trees=[..trees];
        Instances=placements.Where(p=>ids.ContainsKey(p.tree)).Select(p=>p.instance with {tree=ids[p.tree]}).ToArray();
        entities.Clear();placements.Clear();tracks.Clear();
    }

    private void ReadBank(ReadOnlySpan<byte> source)
    {
        int start=source[..Math.Min(64,source.Length)].IndexOf(ElfMagic);
        if(start<0)return;
        var elf=source[start..];
        if(elf.Length<52||elf[4]!=1||elf[5]!=1)return;
        int header=I(elf,32),size=S(elf,46),count=S(elf,48),names=S(elf,50);
        if(size<40||count is <1 or >512||names>=count||header+(long)size*count>elf.Length)return;
        var sections=new (int name,int type,int at,int length,int link,int info)[count];
        for(int j=0;j<count;j++)
        {
            var row=elf.Slice(header+j*size,size);
            sections[j]=(I(row,0),I(row,4),I(row,16),I(row,20),I(row,24),I(row,28));
            if((long)sections[j].at+sections[j].length>elf.Length&&sections[j].type!=8)return;
        }
        var str=elf.Slice(sections[names].at,sections[names].length);
        int dataIndex=-1;
        for(int j=0;j<count;j++)if(sections[j].type==1&&Text(str,sections[j].name)==".data"){dataIndex=j;break;}
        if(dataIndex<0)return;
        var section=sections[dataIndex];
        var data=elf.Slice(section.at,section.length);
        var pointers=new HashSet<int>();int bank=-1;
        foreach(var s in sections)
        {
            if(s.type==9&&s.info==dataIndex)
                for(int i=0;i+8<=s.length;i+=8)pointers.Add(I(elf,s.at+i));
            if(s.type!=2||s.link>=count)continue;
            var strings=elf.Slice(sections[s.link].at,sections[s.link].length);
            for(int i=0;i+16<=s.length;i+=16)
                if(Text(strings,I(elf,s.at+i))=="__AnimationBank:::bank")bank=I(elf,s.at+i+4);
        }
        if(bank<0||bank+24>data.Length)return;
        int array=Ptr(data,pointers,bank+16),nameArray=Ptr(data,pointers,bank+20);
        if(array<0||nameArray<0)return;
        int tracksCount=Math.Min(I(data,bank+4),256);
        for(int i=0;i<tracksCount;i++)
        {
            int nameAt=Ptr(data,pointers,nameArray+i*4),address=Ptr(data,pointers,array+i*4);
            if(nameAt<0||address<0)continue;
            string name=Text(data,nameAt);
            if(name.Length<3||name[^2]!='_'||name[^1] is not ('t' or 'q' or 's'))continue;
            try
            {
                var track=Decode(data,pointers,address,name[^1]);
                if(track!=null)tracks[(Hash(name[..^2]),name[^2..])]=track;
            }
            catch(Exception e)when(e is ArgumentOutOfRangeException or IndexOutOfRangeException or OverflowException){}
        }
    }
    static int Ptr(ReadOnlySpan<byte> data,HashSet<int> reloc,int at)=>reloc.Contains(at)&&U(data,at)<data.Length?I(data,at):-1;

    private static Track? Decode(ReadOnlySpan<byte> d,HashSet<int> pointers,int p,char channel)
    {
        int fps=30,width=channel=='q'?4:3,slot=channel=='t'?8:channel=='q'?4:0;
        if(S(d,p)==15)
        {
            int attrs=Ptr(d,pointers,p+4);
            if(attrs>=0)for(int k=0;k<Math.Min(I(d,attrs),16);k++)
                if(S(d,attrs+4+8*k)==1&&d[attrs+8+8*k]>0)fps=d[attrs+8+8*k];
            p=S(d,p+8)>0?Ptr(d,pointers,p+12):-1;
            if(p<0)return null;
        }
        int type=S(d,p),frames;
        float[] values;
        if(type==0)
        {
            int n=I(d,p+8);frames=I(d,p+12);
            if(n!=width||frames is <1 or >24000)return null;
            values=new float[frames*width];
            for(int i=0;i<values.Length;i++)values[i]=F(d,p+32+4*i);
        }
        else if(type==11&&channel=='q')
        {
            int tab=Ptr(d,pointers,p+4);
            if(tab<0)return null;
            int dofs=S(d,tab),bits=d[tab+2];frames=S(d,p+8);
            if(dofs is <4 or >16||dofs%4!=0||bits is not (4 or 8 or 16)||frames is <1 or >24000)return null;
            int bone=0;
            for(int b=0;b<dofs/4;b++)if(S(d,p+10+b*2)%12==slot){bone=b;break;}
            var curr=new float[4];var minimum=new float[4];var range=new float[4];
            for(int j=0;j<4;j++){
                int at=tab+4+(bone*4+j)*12;minimum[j]=F(d,at);range[j]=F(d,at+4);curr[j]=F(d,at+8);
            }
            values=new float[frames*4];
            int data=tab+4+12*dofs,step=dofs*bits/8;
            for(int i=0;i<frames;i++)
            {
                if(i>0)for(int j=0;j<4;j++){
                    int k=bone*4+j,at=data+(i-1)*step;
                    int v=bits==16?S(d,at+k*2):bits==8?d[at+k]:(d[at+k/2]>>((k&1)*4))&15;
                    curr[j]+=minimum[j]+range[j]*v;
                }
                float length=MathF.Sqrt(curr.Sum(x=>x*x));
                if(length<1e-6f)values[i*4+3]=1;
                else for(int j=0;j<4;j++)values[i*4+j]=curr[j]/length;
            }
        }
        else if(type is 20 or 21&&channel!='q')
        {
            int n=type==20?3:1,dofTable=Ptr(d,pointers,p+4),bones=S(d,p+14),
                power=d[p+16],constants=d[p+17];frames=S(d,p+12);
            if(frames is <1 or >24000||bones>32||power>12||constants>48)return null;
            values=new float[frames*width];
            if(channel=='s')Array.Fill(values,1f);
            int bin=1<<power, head=p+20, bins=head+12*n*bones, frameSize=n*bones;
            int binSize=((bin+1)*frameSize+1)&~1;
            int end=bins+binSize*(frames/bin);
            if(frames%bin!=0)end=(end+(frames%bin+1)*frameSize+1)&~1;
            int constData=(end+constants*2+3)&~3;
            var dofs=new List<(int channel,int byteIndex,float min,float range,float delta,float step)>();
            int target=-1;
            for(int j=0;j<bones&&dofTable>=0;j++){
                int id=S(d,dofTable+j*2);
                if(id%12<slot||id%12+n>slot+width)continue;
                target=target<0?id/12:target;if(id/12!=target)continue;
                int b=head+j*12*n;
                for(int c=0;c<n;c++){
                    float min=F(d,b+4*c),range=F(d,b+4*n+4*c);
                    dofs.Add((id%12-slot+c,j*n+c,min,range/65535,range*(S(d,b+8*n+2*c)*(2f/65535)-1),
                        range*S(d,b+10*n+2*c)*(2f/(65535*255))));
                }
            }
            for(int j=0;j<constants;j++){
                int id=S(d,end+2*j);
                if(id%12<slot||id%12+n>slot+width||target>=0&&id/12!=target)continue;
                for(int f=0;f<frames;f++)for(int c=0;c<n;c++)values[f*width+id%12-slot+c]=F(d,constData+4*(j*n+c));
            }
            foreach(var x in dofs){
                float v=0;
                for(int f=0;f<frames;f++){
                    int at=bins+(f/bin)*binSize,r=f%bin;
                    v=r==0?x.min+x.range*S(d,at+2*x.byteIndex):v+x.delta+x.step*d[at+(r+1)*frameSize+x.byteIndex];
                    values[f*width+x.channel]=v;
                }
            }
        }
        else return null;
        return values.All(float.IsFinite)?new(fps,width,values):null;
    }
}
