using System.Buffers.Binary;
using System.Collections.Concurrent;

namespace ZL;

internal sealed partial class MwWorld
{
    // Keep the original hash usable by opaque draws. A sign atlas can even
    // bind two different masks on the same diffuse map.
    private readonly record struct UndercoverCutout(uint Source, uint Mask, byte Alpha);
    private readonly ConcurrentDictionary<uint, UndercoverCutout> undercoverCutouts = new();

    private static int UndercoverMaskSlot(uint effect) => effect switch
    {
        // matte alpha, constant alpha bias, branches, foliage and scrub
        0xa5356b04 or 0x99f1e4f0 or 0x6f837ecd or 0x87a1a883 or 0x8e0d6a1b or 0xe643efd6
            or 0x39ffaf87 or 0x1b801884 or 0xc7bf7382 or 0x170e6ebf => 1,
        // diffuse spec alpha, diffuse spec alpha bias, dirt overlay
        0x3d2276dc or 0x47816d49 or 0xd5289f76 or 0xcca7bd31 or 0xee3e7019 => 2,
        _ => -1
    };

    private uint UndercoverMaterialId(uint source, uint mask, uint effect)
    {
        if (!textures.TryGetValue(source, out var color) || !textures.TryGetValue(mask, out var opacity) ||
            color.Codec != 0x31545844 || opacity.Codec != 0x31545844 ||
            !color.Name.EndsWith("_D", StringComparison.OrdinalIgnoreCase) ||
            !opacity.Name.EndsWith("_O", StringComparison.OrdinalIgnoreCase)) return source;
        byte alpha = color.Alpha != 0 ? color.Alpha :
            effect is 0xee3e7019 or 0x170e6ebf || color.Name.StartsWith("ORG_GRASSLONG", StringComparison.OrdinalIgnoreCase)
            ? (byte)2 : (byte)1;
        var pair = new UndercoverCutout(source, mask, alpha);
        uint key = unchecked(((source * 16777619u) ^ mask) * 16777619u ^ alpha);
        while (key == 0 || textures.ContainsKey(key) || undercoverCutouts.GetOrAdd(key, pair) != pair)
            key = unchecked(key + 1);
        return key;
    }

    // Direct UC preview uses the editor's existing uncompressed RGBA path,
    // which generates its mip chain on upload. Packed MW output is baked
    // offline from the raw channels in the sidecar.
    private Stream UndercoverPixels(UndercoverCutout pair)
    {
        var color = textures[pair.Source];
        var mask = textures[pair.Mask];
        int width = Math.Max(color.Width, mask.Width), height = Math.Max(color.Height, mask.Height);
        var pixels = new byte[20 + width * height * 4];
        BinaryPrimitives.WriteInt32LittleEndian(pixels, width);
        BinaryPrimitives.WriteInt32LittleEndian(pixels.AsSpan(4), height);
        BinaryPrimitives.WriteUInt32LittleEndian(pixels.AsSpan(8), 0x41424752);
        BinaryPrimitives.WriteInt32LittleEndian(pixels.AsSpan(16), 1);
        byte peak = 0;
        ReadChannel(color, false);
        ReadChannel(mask, true);
        // Some glass and skid-mark masks contain only partial coverage. The
        // editor's 0.42 cutout threshold would discard the entire surface.
        int alpha = pair.Alpha == 1 && peak is > 0 and < 108 ? 2 : pair.Alpha;
        BinaryPrimitives.WriteInt32LittleEndian(pixels.AsSpan(12), alpha);
        return new MemoryStream(pixels, writable: false);

        void ReadChannel(Texture texture, bool isMask)
        {
            using var input = texture.Pack == null ? OpenStream() : File.OpenRead(texture.Pack);
            input.Position = texture.Offset;
            int w = texture.Width, h = texture.Height;
            var bytes = new byte[((w + 3) / 4) * ((h + 3) / 4) * 8];
            input.ReadExactly(bytes);
            var rgb = DecodeUndercoverBc1(bytes, w, h);
            for (int y = 0; y < height; y++)
            {
                float v = Math.Clamp((y + .5f) * h / height - .5f, 0, h - 1);
                int y0 = (int)v, y1 = Math.Min(y0 + 1, h - 1);
                for (int x = 0; x < width; x++)
                {
                    float u = Math.Clamp((x + .5f) * w / width - .5f, 0, w - 1);
                    int x0 = (int)u, x1 = Math.Min(x0 + 1, w - 1);
                    int target = 20 + (y * width + x) * 4;
                    byte Sample(int channel)
                    {
                        float Row(int row)
                        {
                            byte a = rgb[(row * w + x0) * 3 + channel], b = rgb[(row * w + x1) * 3 + channel];
                            return a + (b - a) * (u - x0);
                        }
                        float first = Row(y0);
                        return (byte)MathF.Round(first + (Row(y1) - first) * (v - y0));
                    }
                    if (isMask)
                    {
                        byte coverage = (byte)((299 * Sample(0) + 587 * Sample(1) + 114 * Sample(2) + 500) / 1000);
                        pixels[target + 3] = coverage;
                        peak = Math.Max(peak, coverage);
                    }
                    else
                        for (int c = 0; c < 3; c++) pixels[target + c] = Sample(c);
                }
            }
        }
    }

    private static byte[] DecodeUndercoverBc1(ReadOnlySpan<byte> bytes, int width, int height)
    {
        var rgb = new byte[width * height * 3];
        Span<byte> palette = stackalloc byte[12];
        static void Expand(int rgb565, Span<byte> target)
        {
            target[0] = (byte)(((rgb565 >> 11) * 255 + 15) / 31);
            target[1] = (byte)((((rgb565 >> 5) & 63) * 255 + 31) / 63);
            target[2] = (byte)(((rgb565 & 31) * 255 + 15) / 31);
        }
        for (int y = 0; y < height; y += 4)
        for (int x = 0; x < width; x += 4)
        {
            int a = BinaryPrimitives.ReadUInt16LittleEndian(bytes);
            int b = BinaryPrimitives.ReadUInt16LittleEndian(bytes[2..]);
            uint selectors = BinaryPrimitives.ReadUInt32LittleEndian(bytes[4..]);
            bytes = bytes[8..];
            Expand(a, palette);
            Expand(b, palette[3..]);
            for (int c = 0; c < 3; c++)
            {
                int first = palette[c], second = palette[c + 3];
                palette[c + 6] = (byte)(a > b ? (2 * first + second) / 3 : (first + second) / 2);
                palette[c + 9] = (byte)(a > b ? (first + 2 * second) / 3 : 0);
            }
            for (int i = 0; i < 16; i++, selectors >>= 2)
            {
                int px = x + i % 4, py = y + i / 4;
                if (px >= width || py >= height) continue;
                palette.Slice((int)(selectors & 3) * 3, 3).CopyTo(rgb.AsSpan((py * width + px) * 3, 3));
            }
        }
        return rgb;
    }
}
