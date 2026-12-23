using System.Text.Json;
using System.Text.RegularExpressions;

namespace ZL;

internal static class ReleaseLinks
{
    private sealed record Links(string? GitHubRepository, string? SupportUrl);

    private static Links? Read()
    {
        var config=Path.Combine(AppContext.BaseDirectory,"release-links.json");
        return File.Exists(config) ? JsonSerializer.Deserialize<Links>(Files.ReadFile(config,4096)) : null;
    }

    public static string? Repository() => Read()?.GitHubRepository is { } repository &&
        Regex.IsMatch(repository,@"\A[A-Za-z0-9][A-Za-z0-9-]{0,38}/[A-Za-z0-9_][A-Za-z0-9_.-]{0,99}\z")
        ? repository : null;

    public static Uri? Find(string? kind)
    {
        var links=Read();
        if (kind=="support" && Uri.TryCreate(links?.SupportUrl??"https://ko-fi.com/zakkey",UriKind.Absolute,out var url) &&
            url.Scheme==Uri.UriSchemeHttps && url.IdnHost=="ko-fi.com" && url.IsDefaultPort && url.UserInfo.Length==0)
            return url;
        return null;
    }
}
