using System.Net;
using System.Net.Http.Headers;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace ZL;

internal sealed class ReleaseUpdate(HttpClient http, string repository, string? token)
{
    internal const string InstallerName = "ZL-World-Editor-Setup-win-x64.exe";
    private const int MaxInstallerBytes = 256 << 20;
    internal sealed record Candidate(string Tag, long AssetId, long Size, byte[] Hash);

    internal static async Task<(ReleaseUpdate Updater, Candidate? Candidate)?> CheckWithCredential(
        HttpClient http, string repository, string installed, string? environmentToken,
        Func<string?> read, Func<string?> prompt, Action<string> save, CancellationToken cancel)
    {
        string? environment = Normalize(environmentToken);
        if (environment != null && await TryCheck(environment) is { } overridden) return overridden;
        string? stored = Normalize(read());
        if ((stored != environment || environment == null) && await TryCheck(stored) is { } known) return known;

        string? entered = prompt();
        if (entered == null) return null;
        string? token = Normalize(entered);
        if (token == null || await TryCheck(token) is not { } verified)
            throw new InvalidDataException("GitHub リリースを読み取れませんでした。トークンのアクセス権を確認してください。");
        save(token);
        return verified;

        static string? Normalize(string? token)
        {
            token = token?.Trim();
            return token is { Length: > 0 and <= ReleaseCredential.MaxTokenLength } &&
                token.All(character => character is > ' ' and <= '~') ? token : null;
        }

        async Task<(ReleaseUpdate, Candidate?)?> TryCheck(string? token)
        {
            var updater = new ReleaseUpdate(http, repository, token);
            try { return (updater, await updater.Check(installed, cancel)); }
            catch (HttpRequestException error) when (error.StatusCode is
                HttpStatusCode.Unauthorized or HttpStatusCode.NotFound or HttpStatusCode.Forbidden)
            { return null; }
        }
    }

    public async Task<Candidate?> Check(string installed, CancellationToken cancel)
    {
        var current = ReleaseVersion.Parse(installed)
            ?? throw new InvalidDataException("現在のバージョンを判定できませんでした。");
        using var request = ApiRequest("releases?per_page=30", "application/vnd.github+json");
        using var response = await http.SendAsync(request, cancel);
        if (response.StatusCode == HttpStatusCode.TooManyRequests ||
            response.StatusCode == HttpStatusCode.Forbidden && (response.Headers.RetryAfter != null ||
                response.Headers.TryGetValues("X-RateLimit-Remaining", out var remaining) && remaining.Contains("0")))
            throw new InvalidDataException("GitHub API の利用上限に達しました。時間を置いてからもう一度お試しください。");
        response.EnsureSuccessStatusCode();
        using var releases = JsonDocument.Parse(await response.Content.ReadAsStreamAsync(cancel));
        Candidate? candidate = null;
        var best = current;
        foreach (var release in releases.RootElement.EnumerateArray())
        {
            if (release.GetProperty("draft").GetBoolean() ||
                (current.PreRelease.Length == 0 && release.GetProperty("prerelease").GetBoolean())) continue;
            var tag = release.GetProperty("tag_name").GetString();
            var version = ReleaseVersion.Parse(tag);
            if (version is null || (current.PreRelease.Length == 0 && version.PreRelease.Length != 0) ||
                version.CompareTo(best) <= 0) continue;
            foreach (var asset in release.GetProperty("assets").EnumerateArray())
            {
                if (asset.GetProperty("name").GetString() != InstallerName ||
                    asset.GetProperty("state").GetString() != "uploaded" ||
                    !asset.TryGetProperty("digest", out var hash) || hash.GetString() is not { } digest ||
                    !Regex.IsMatch(digest, @"\Asha256:[0-9a-fA-F]{64}\z") ||
                    !asset.GetProperty("size").TryGetInt64(out var size) || size <= 0 || size > MaxInstallerBytes) continue;
                candidate = new Candidate(tag!, asset.GetProperty("id").GetInt64(), size, Convert.FromHexString(digest[7..]));
                best = version;
                break;
            }
        }
        return candidate;
    }

    public async Task Download(Candidate candidate, Stream output, CancellationToken cancel)
    {
        using var request = ApiRequest($"releases/assets/{candidate.AssetId}", "application/octet-stream");
        using var asset = await http.SendAsync(request, HttpCompletionOption.ResponseHeadersRead, cancel);
        if (asset.StatusCode == HttpStatusCode.Found)
        {
            var url = asset.Headers.Location;
            if (url is null || !url.IsAbsoluteUri || url.Scheme != "https" || !url.IsDefaultPort ||
                url.UserInfo.Length != 0 || url.IdnHost is not ("release-assets.githubusercontent.com" or
                    "objects.githubusercontent.com" or "github-releases.githubusercontent.com"))
                throw new InvalidDataException("更新ファイルの配信元を確認できませんでした。");
            using var payload = await http.GetAsync(url, HttpCompletionOption.ResponseHeadersRead, cancel);
            await WriteVerified(payload, candidate, output, cancel);
            return;
        }
        await WriteVerified(asset, candidate, output, cancel);
    }

    private static async Task WriteVerified(HttpResponseMessage response, Candidate candidate, Stream output,
        CancellationToken cancel)
    {
        response.EnsureSuccessStatusCode();
        using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        using var input = await response.Content.ReadAsStreamAsync(cancel);
        var buffer = new byte[64 << 10];
        long bytes = 0;
        int count;
        while ((count = await input.ReadAsync(buffer, cancel)) != 0)
        {
            bytes += count;
            if (bytes > candidate.Size) break;
            hash.AppendData(buffer, 0, count);
            await output.WriteAsync(buffer.AsMemory(0, count), cancel);
        }
        if (bytes != candidate.Size || !CryptographicOperations.FixedTimeEquals(hash.GetHashAndReset(), candidate.Hash))
            throw new InvalidDataException("更新ファイルの SHA-256 またはサイズが一致しません。");
    }

    private HttpRequestMessage ApiRequest(string path, string accept)
    {
        var request = new HttpRequestMessage(HttpMethod.Get, $"https://api.github.com/repos/{repository}/{path}");
        request.Headers.Accept.ParseAdd(accept);
        request.Headers.UserAgent.ParseAdd("ZLWorldEditor/1");
        request.Headers.Add("X-GitHub-Api-Version", "2022-11-28");
        if (!string.IsNullOrEmpty(token)) request.Headers.Authorization = new AuthenticationHeaderValue("Bearer", token);
        return request;
    }

    private sealed record ReleaseVersion(Version Core, string[] PreRelease) : IComparable<ReleaseVersion>
    {
        public static ReleaseVersion? Parse(string? tag)
        {
            var match = Regex.Match(tag ?? "", @"\A[vV]?(\d+\.\d+\.\d+)(?:-([a-zA-Z0-9-]+(?:\.[a-zA-Z0-9-]+)*))?(?:\+[a-zA-Z0-9.-]+)?\z");
            return match.Success && Version.TryParse(match.Groups[1].Value, out var core)
                ? new ReleaseVersion(core, match.Groups[2].Success ? match.Groups[2].Value.Split('.') : []) : null;
        }

        public int CompareTo(ReleaseVersion? other)
        {
            if (other is null) return 1;
            int core = Core.CompareTo(other.Core);
            if (core != 0) return core;
            if (PreRelease.Length == 0 || other.PreRelease.Length == 0)
                return (PreRelease.Length == 0).CompareTo(other.PreRelease.Length == 0);
            for (int i = 0; i < Math.Min(PreRelease.Length, other.PreRelease.Length); i++)
            {
                bool left = long.TryParse(PreRelease[i], out var leftNumber);
                bool right = long.TryParse(other.PreRelease[i], out var rightNumber);
                int part = left && right ? leftNumber.CompareTo(rightNumber) :
                    left != right ? right.CompareTo(left) : string.CompareOrdinal(PreRelease[i], other.PreRelease[i]);
                if (part != 0) return part;
            }
            return PreRelease.Length.CompareTo(other.PreRelease.Length);
        }
    }
}
