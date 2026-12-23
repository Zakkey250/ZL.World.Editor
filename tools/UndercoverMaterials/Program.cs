using System.Security.Cryptography;
using System.Text.Json;
using ZL;

if (args.Length is < 2 or > 3)
{
    Console.Error.WriteLine("UndercoverMaterials <ZL Native extraction> <new output directory> [TRACKS directory]");
    return 2;
}
string extraction = Path.GetFullPath(args[0]), output = Path.GetFullPath(args[1]);
using var world = JsonDocument.Parse(File.ReadAllBytes(Path.Join(extraction, "world.json")));
var root = world.RootElement;
if (root.GetProperty("sourceGame").GetString() != "undercover" ||
    root.GetProperty("format").GetString() != "zl-world-mesh@1" ||
    root.GetProperty("extractorVersion").ToString() != "36")
    throw new InvalidDataException("Expected a ZL Native Undercover v36 extraction.");
if (Directory.Exists(output) && Directory.EnumerateFileSystemEntries(output).Any())
    throw new IOException("Choose an empty directory for the material channels.");

string TrackDirectory()
{
    using var source = JsonDocument.Parse(File.ReadAllBytes(Path.Join(extraction, "source.json")));
    return Path.GetDirectoryName(source.RootElement.GetProperty("Path").GetString()) ??
        throw new InvalidDataException("Pass the Undercover TRACKS directory as the third argument.");
}

string tracks = args.Length == 3 ? args[2] : TrackDirectory();
FileInfo Verify(string name)
{
    var file = new FileInfo(Path.Join(tracks, name));
    using var input = file.OpenRead();
    string actual = Convert.ToHexString(SHA256.HashData(input));
    if (!actual.Equals(root.GetProperty("sourceHashes").GetProperty(name).GetString(),
            StringComparison.OrdinalIgnoreCase))
        throw new InvalidDataException($"The source for {name} differs from the saved extraction.");
    return file;
}

var layout = Verify("L8R_MW2.BUN");
var stream = Verify("STREAML8R_MW2.BUN");
int[] sections = root.GetProperty("pages").EnumerateArray().Select(p => p.GetProperty("id").GetInt32()).ToArray();
if (sections.Length == 0) throw new InvalidDataException("The extraction has no sections.");
var parser = new MwWorld(File.ReadAllBytes(layout.FullName),
    new MwSource(stream.FullName, stream.Length, Undercover: true));
parser.WriteUndercoverMaterials(output, sections, legacyPages: true);
using var result = JsonDocument.Parse(File.ReadAllBytes(Path.Join(output, "undercover-materials.json")));
Console.WriteLine(result.RootElement.GetProperty("stats").GetRawText());
Console.WriteLine($"Unresolved source slots: {result.RootElement.GetProperty("missing").GetArrayLength()}");
return 0;
