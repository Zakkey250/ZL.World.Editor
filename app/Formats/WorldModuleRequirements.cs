using System.Security.Cryptography;
using System.Text.Json;

namespace ZL;

internal sealed partial class WorldModules
{
    internal sealed record ReferenceFile(string Path, string[] Sha256);
    internal sealed record ReferenceAlternative(string Id, string Name, string Kind, ReferenceFile[] Files);
    internal sealed record ReferenceRequirement(string Id, string Name, bool Required, string Purpose,
        ReferenceAlternative[] Alternatives, string[] SourceVariants);
    internal sealed record VerifiedReference(string Id, string Path, string Alternative,
        Dictionary<string, string> Hashes);

    internal static ReferenceRequirement[] Requirements(Module module) => ParseRequirements(module.Requirements);

    private static ReferenceRequirement[] ParseRequirements(string text)
    {
        using var doc = JsonDocument.Parse(text);
        var root = doc.RootElement;
        if (root.ValueKind != JsonValueKind.Array || root.GetArrayLength() > 32)
            throw new InvalidDataException("requirements は32件以内の配列で指定してください。");
        var result = new List<ReferenceRequirement>();
        var ids = new HashSet<string>(StringComparer.Ordinal);
        foreach (var item in root.EnumerateArray())
        {
            string id = ReadId(item, "id");
            if (!ids.Add(id)) throw new InvalidDataException("追加参照元の ID が重複しています。");
            string name = ReadString(item, "name"), purpose = ReadString(item, "purpose", 512);
            if (!item.TryGetProperty("required", out var required) || required.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
                throw new InvalidDataException("追加参照元の required を指定してください。");
            if (!item.TryGetProperty("alternatives", out var alternatives) || alternatives.ValueKind != JsonValueKind.Array ||
                alternatives.GetArrayLength() is < 1 or > 16)
                throw new InvalidDataException("追加参照元の alternatives を指定してください。");
            var choices = new List<ReferenceAlternative>();
            var choiceIds = new HashSet<string>(StringComparer.Ordinal);
            foreach (var choice in alternatives.EnumerateArray())
            {
                string choiceId = ReadId(choice, "id"), kind = ReadId(choice, "kind");
                if (!choiceIds.Add(choiceId) || kind is not ("game" or "mod" or "resource-pack"))
                    throw new InvalidDataException("追加参照元の種類または代替 ID を確認してください。");
                if (!choice.TryGetProperty("files", out var files) || files.ValueKind != JsonValueKind.Array ||
                    files.GetArrayLength() is < 1 or > 256)
                    throw new InvalidDataException("追加参照元の照合ファイルを指定してください。");
                var checks = new List<ReferenceFile>();
                var paths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                foreach (var file in files.EnumerateArray())
                {
                    string path = string.Join(Path.DirectorySeparatorChar, RelativeParts(ReadString(file, "path", 512)));
                    if (!paths.Add(path) || !file.TryGetProperty("sha256", out var hashes) || hashes.ValueKind != JsonValueKind.Array ||
                        hashes.GetArrayLength() is < 1 or > 16 || hashes.EnumerateArray().Any(hash =>
                            hash.ValueKind != JsonValueKind.String || hash.GetString() is not { Length: 64 } value ||
                            value.Any(c => !char.IsAsciiHexDigit(c))))
                        throw new InvalidDataException("追加参照元のファイルと SHA-256 を確認してください。");
                    checks.Add(new(path, hashes.EnumerateArray().Select(hash => hash.GetString()!.ToLowerInvariant()).ToArray()));
                }
                choices.Add(new(choiceId, ReadString(choice, "name"), kind, checks.ToArray()));
            }
            var variants = new List<string>();
            if (item.TryGetProperty("sourceVariants", out var sourceVariants))
            {
                if (sourceVariants.ValueKind != JsonValueKind.Array || sourceVariants.GetArrayLength() is < 1 or > 32)
                    throw new InvalidDataException("追加参照元の sourceVariants を確認してください。");
                foreach (var variant in sourceVariants.EnumerateArray())
                {
                    if (variant.ValueKind != JsonValueKind.String || variant.GetString() is not { Length: > 0 and <= 64 } value ||
                        !char.IsAsciiLetterOrDigit(value[0]) || value.Any(c => c is not (>= 'a' and <= 'z' or >= '0' and <= '9' or '-' or '_')) || variants.Contains(value))
                        throw new InvalidDataException("追加参照元の sourceVariants を確認してください。");
                    variants.Add(value);
                }
            }
            result.Add(new(id, name, required.GetBoolean(), purpose, choices.ToArray(), variants.ToArray()));
        }
        return result.ToArray();
    }

    internal static async Task<VerifiedReference[]> ValidateReferences(Module module,
        IReadOnlyDictionary<string, string>? selected, CancellationToken cancellation, string? sourceVariant = null)
    {
        var requirements = ApplicableRequirements(module, sourceVariant);
        selected ??= new Dictionary<string, string>();
        if (selected.Keys.Any(id => !requirements.Any(requirement => requirement.Id == id)))
            throw new InvalidDataException("未宣言の追加参照元は使用できません。");
        var result = new List<VerifiedReference>();
        foreach (var requirement in requirements)
        {
            cancellation.ThrowIfCancellationRequested();
            if (!selected.TryGetValue(requirement.Id, out string? path))
            {
                if (requirement.Required) throw new InvalidDataException($"必須の追加参照元 {requirement.Name} を選択してください。");
                continue;
            }
            path = Path.GetFullPath(path);
            if (!Directory.Exists(path)) throw new DirectoryNotFoundException($"追加参照元が見つかりません: {requirement.Name}");
            var measured = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            VerifiedReference? match = null;
            foreach (var alternative in requirement.Alternatives)
            {
                var hashes = new Dictionary<string, string>();
                foreach (var file in alternative.Files)
                {
                    string absolute = Path.Combine(path, file.Path);
                    if (!File.Exists(absolute)) break;
                    if (!measured.TryGetValue(absolute, out string? digest))
                    {
                        await using var stream = File.OpenRead(absolute);
                        digest = Convert.ToHexString(await SHA256.HashDataAsync(stream, cancellation).ConfigureAwait(false)).ToLowerInvariant();
                        measured.Add(absolute, digest);
                    }
                    if (!file.Sha256.Contains(digest, StringComparer.Ordinal)) break;
                    hashes.Add(file.Path.Replace('\\', '/'), digest);
                }
                if (hashes.Count == alternative.Files.Length)
                { match = new(requirement.Id, path, alternative.Id, hashes); break; }
            }
            if (match == null) throw new InvalidDataException($"追加参照元の対応版またはファイルが一致しません: {requirement.Name}");
            result.Add(match);
        }
        return result.ToArray();
    }

    internal static string? SourceVariant(Module module, string? input)
    {
        if (!Requirements(module).Any(requirement => requirement.SourceVariants.Length != 0)) return null;
        if (module.Kind != "converter" || input == null)
            throw new InvalidDataException("原本別の追加参照要件には変換用の sourceVariant が必要です。");
        ValidateWorld(module, input);
        using var document = ReadJson(Path.Combine(input, "world.json"), 8 << 20);
        return ReadId(document.RootElement, "sourceVariant");
    }

    internal static ReferenceRequirement[] ApplicableRequirements(Module module, string? sourceVariant)
    {
        var requirements = Requirements(module);
        if (sourceVariant == null && requirements.Any(requirement => requirement.SourceVariants.Length != 0))
            throw new InvalidDataException("原本別の追加参照要件には変換用の sourceVariant が必要です。");
        return requirements.Where(requirement => requirement.SourceVariants.Length == 0 ||
            requirement.SourceVariants.Contains(sourceVariant, StringComparer.Ordinal)).ToArray();
    }

    private static async Task WriteReferenceReceipt(string output, Module module, VerifiedReference[] verified, CancellationToken cancellation,
        string? sourceVariant, string? receiptFile = null)
    {
        string file = receiptFile ?? Path.Combine(output, "zlmodule-references.json");
        // The editor owns this receipt and does not overwrite a module's file.
        using var stream = new FileStream(file, FileMode.CreateNew, FileAccess.Write, FileShare.None);
        await JsonSerializer.SerializeAsync(stream, new
        {
            schema = 1, module = module.Id, sourceVariant,
            references = ApplicableRequirements(module, sourceVariant).Select(requirement => new
            {
                id = requirement.Id, required = requirement.Required, purpose = requirement.Purpose,
                selected = verified.FirstOrDefault(reference => reference.Id == requirement.Id) is { } reference
                    ? new { alternative = reference.Alternative, hashes = reference.Hashes } : null
            })
        }, cancellationToken: cancellation).ConfigureAwait(false);
    }
}
