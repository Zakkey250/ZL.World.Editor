namespace ZL;

internal sealed record ExportPlacedWorld(string Game, string File, long Bytes, float[] Position, float[] Pivot,
    float Rotation, float Scale, ExportNativeContact[]? ContactEdits = null,RemovedFaces[]? MeshEdits=null);

internal static class Ug2PlacedWorld
{
    internal static MwWorld OpenPalmont(ExportPlacedWorld placement)
    {
        if (placement.Game != "carbon" || !Path.IsPathFullyQualified(placement.File) ||
            !GameLibrary.Get(placement.Game).Matches(placement.File))
            throw new InvalidDataException("UG2 のワールドアセンブリ書き出しには Carbon の Palmont が必要です。");
        var directory = Path.GetDirectoryName(placement.File)!;
        string layout = Path.Combine(directory, "L5RA.BUN");
        var stream = new FileInfo(Path.Combine(directory, "STREAML5RA.BUN"));
        if (stream.Length != placement.Bytes)
            throw new InvalidDataException("ワールドアセンブリの参照元のサイズが保存時から変わっています。");
        return new MwWorld(Files.ReadFile(layout,32<<20), new MwSource(stream.FullName,stream.Length,Carbon:true));
    }
}
