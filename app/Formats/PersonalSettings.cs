namespace ZL;

internal static class PersonalSettings
{
    private const string OverrideVariable = "ZL_WORLD_EDITOR_SETTINGS_ROOT";
    private static readonly string[] LegacyFiles = ["language.json", "games.json", "classification-database.json"];
    private static readonly Lazy<string> Location = new(Initialize);

    public static string Root => Location.Value;
    public static string Assets => Directory.CreateDirectory(Path.Combine(Root,"Assets")).FullName;

    public static string ResolveFile(string name)
    {
        if (string.IsNullOrWhiteSpace(name) || name is "." or ".." || Path.GetFileName(name) != name ||
            name.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0)
            throw new ArgumentException("A personal settings file must have a file name within the settings folder.",nameof(name));
        return Path.Combine(Root,name);
    }

    private static string Initialize()
    {
        if (Environment.GetEnvironmentVariable(OverrideVariable) is { Length: > 0 } path)
        {
            if (!Path.IsPathFullyQualified(path))
                throw new ArgumentException($"{OverrideVariable} must be an absolute path.");
            return Prepare(path,null);
        }
        string documents = Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments,Environment.SpecialFolderOption.DoNotVerify);
        if (!Path.IsPathFullyQualified(documents))
            throw new DirectoryNotFoundException("個人設定用のドキュメントフォルダーが見つかりません。");
        string legacy = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"ZLWorldEditor");
        return Prepare(Path.Combine(documents,"ZL World Editor"), legacy);
    }

    // Use the same no-overwrite migration when two application instances start together.
    internal static string Prepare(string root,string? legacy)
    {
        string fullPath = Directory.CreateDirectory(root).FullName;
        Directory.CreateDirectory(Path.Combine(fullPath,"Assets"));
        if (legacy == null) return fullPath;
        foreach (string name in LegacyFiles)
        {
            string source = Path.Combine(legacy,name), target = Path.Combine(fullPath,name);
            if (File.Exists(target) || !File.Exists(source) ||
                (File.GetAttributes(source) & FileAttributes.ReparsePoint) != 0) continue;
            string temporary = target + "." + Guid.NewGuid().ToString("N") + ".tmp";
            try
            {
                File.Copy(source,temporary,overwrite:false);
                File.Move(temporary,target,overwrite:false);
            }
            catch (IOException) when (File.Exists(target)) { }
            finally { if (File.Exists(temporary)) File.Delete(temporary); }
        }
        return fullPath;
    }
}
