using System.Buffers.Binary;
using System.IO.Compression;

namespace ZL;

internal sealed class CriterionBundle
{
    internal sealed record Resource(CriterionBundle Bundle, uint Id, uint Type, int ImportOffset, int ImportCount, Block[] Blocks)
    {
        public byte[] Read(FileStream file, int slot = 0)
        {
            var block = Blocks[slot];
            if (block.Size == 0 || block.Stored == 0) return [];
            file.Position = block.Offset;
            byte[] stored = new byte[block.Stored];
            file.ReadExactly(stored);
            if (!Bundle.Compressed || block.Stored == block.Size &&
                (stored.Length < 2 || stored[0] != 0x78 || ((stored[0] << 8) | stored[1]) % 31 != 0)) return stored;
            using var input = new MemoryStream(stored, writable: false);
            using var zlib = new ZLibStream(input, CompressionMode.Decompress);
            byte[] result = new byte[block.Size];
            zlib.ReadExactly(result);
            if (zlib.ReadByte() != -1) throw new InvalidDataException("HPR リソースのサイズが一致しません。");
            return result;
        }

        public Dictionary<int,uint> Imports(byte[] data)
        {
            if (!Fits(data,ImportOffset,ImportCount*16)) throw new InvalidDataException("HPR 参照テーブルが範囲外です。");
            var result = new Dictionary<int,uint>(ImportCount);
            for (int i = 0; i < ImportCount; i++)
            {
                int at = ImportOffset + 16*i;
                result.TryAdd(I32(data,at+8),U32(data,at));
            }
            return result;
        }
    }

    internal readonly record struct Block(long Offset, int Size, int Stored);
    public string Path { get; }
    public bool Compressed { get; }
    public bool Fairhaven { get; }
    public Dictionary<(uint Type, uint Id),Resource> Resources { get; } = [];

    public CriterionBundle(string path,bool fairhaven=false)
    {
        Path = path;
        Fairhaven=fairhaven;
        using var file = File.OpenRead(path);
        var header = new byte[44];
        file.ReadExactly(header);
        bool format=fairhaven ? U16(header,4)==5 && U16(header,6)==1 : U32(header,4)==3 && U32(header,8)==1;
        if (U32(header,0) != 0x32646E62 || !format)
            throw new InvalidDataException("Criterion PC バンドルの形式に対応していません。");
        int headerShift=fairhaven?4:0, stride=fairhaven?72:80, slotShift=fairhaven?8:0;
        int count = I32(header,16-headerShift), tableAt = I32(header,20-headerShift);
        if (count is < 1 or > 100000 || tableAt < 44 || tableAt+(long)stride*count > file.Length)
            throw new InvalidDataException("HPR バンドルの索引が範囲外です。");
        Compressed = (U32(header,40-headerShift) & 1) != 0;
        byte[] table = new byte[stride*count];
        file.Position = tableAt;
        file.ReadExactly(table);
        for (int at = 0; at < table.Length; at += stride)
        {
            uint id = U32(table,at), type = U32(table,at+68-slotShift);
            if (type is not (1 or 2 or 3 or 5 or 0x50 or 0x51 or 0x53 or 0x60 or 0x90 or 0x200 or 0x208 or 0x701)) continue;
            var blocks = new Block[4];
            for (int slot = 0; slot < blocks.Length; slot++)
            {
                int size = I32(table, at+16-slotShift+slot*4) & 0x0fffffff;
                int stored = I32(table, at+32-slotShift+slot*4) & 0x0fffffff;
                long offset = (long)U32(header,24-headerShift+slot*4) + U32(table,at+48-slotShift+slot*4);
                if (stored > 0 && (offset+stored > file.Length || size > 96<<20 || stored > 96<<20))
                    throw new InvalidDataException("HPR リソースが範囲外です。");
                blocks[slot] = new(offset,size,stored);
            }
            Resources.TryAdd((type,id),new(this,id,type,I32(table,at+64-slotShift),U16(table,at+72-slotShift),blocks));
        }
    }

    public static bool Fits(byte[] bytes, int offset, int size) =>
        offset >= 0 && size >= 0 && offset <= bytes.Length-size;
    public static int I32(byte[] bytes, int at) => BinaryPrimitives.ReadInt32LittleEndian(bytes.AsSpan(at));
    public static uint U32(byte[] bytes, int at) => BinaryPrimitives.ReadUInt32LittleEndian(bytes.AsSpan(at));
    public static int Ptr(byte[] bytes, int at) => U32(bytes,at+4) == 0 ? I32(bytes,at) : -1;
    public static ushort U16(byte[] bytes, int at) => BinaryPrimitives.ReadUInt16LittleEndian(bytes.AsSpan(at));
    public static float F32(byte[] bytes, int at) => BitConverter.ToSingle(bytes,at);
}
