using System.Net;
using System.Security.Cryptography;
using System.Text.Json;
using ZL;

internal static class ReleaseUpdateChecks
{
    public static async Task Run()
    {
        using var server = new ReleaseServer();
        using var http = new HttpClient(server);
        var update = new ReleaseUpdate(http, "Example/Editor", "test-token");
        var installed = await update.Check("0.1.0-preview.7+build", default);
        if (installed?.Tag != "v0.1.0-preview.10" || installed.AssetId != 10)
            throw new Exception("Numeric preview version or release asset filtering");
        server.IncludeStable = true;
        if (await update.Check("0.1.0", default) is not { Tag: "v0.2.0" })
            throw new Exception("Stable installations should skip prereleases");
        if (await update.Check("0.2.0", default) is not null)
            throw new Exception("Same version offered again");

        using var destination = new MemoryStream();
        await update.Download(installed, destination, default);
        if (!destination.ToArray().SequenceEqual(server.Setup)) throw new Exception("Downloaded bytes mismatch");
        server.Tamper = true;
        try { await update.Download(installed, Stream.Null, default); }
        catch (InvalidDataException) { Console.WriteLine("GitHub release filtering, authenticated API, CDN and SHA-256 checks passed."); return; }
        throw new Exception("A tampered binary was accepted");
    }

    private sealed class ReleaseServer : HttpMessageHandler
    {
        public readonly byte[] Setup = [77, 90, 11, 22, 33];
        public bool IncludeStable;
        public bool Tamper;
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken cancellationToken)
        {
            var url = request.RequestUri ?? throw new Exception("Missing GitHub URL");
            if (url.Host == "release-assets.githubusercontent.com")
            {
                if (request.Headers.Authorization != null) throw new Exception("GitHub token forwarded to CDN");
                return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK)
                    { Content = new ByteArrayContent(Tamper ? [77, 90, 22, 11, 33] : Setup) });
            }
            if (url.Host != "api.github.com" || request.Headers.Authorization?.Parameter != "test-token")
                throw new Exception("GitHub requests must target the authenticated API");
            if (url.AbsolutePath.EndsWith("/assets/10", StringComparison.Ordinal))
            {
                var redirect = new HttpResponseMessage(HttpStatusCode.Found);
                redirect.Headers.Location = new Uri("https://release-assets.githubusercontent.com/setup");
                return Task.FromResult(redirect);
            }
            var digest = "sha256:" + Convert.ToHexString(SHA256.HashData(Setup));
            object Release(string tag, int id, bool prerelease, bool draft = false, string? name = null, string? hash = null)
                => new { tag_name = tag, prerelease, draft, assets = new[] { new
                    { name = name ?? ReleaseUpdate.InstallerName, id, digest = hash ?? digest, state = "uploaded", size = Setup.Length } } };
            var releases = new List<object> {
                    Release("v2.0.0", 1, false, draft:true), Release("v0.1.0-preview.10", 10, true),
                    Release("v0.1.0-preview.9", 9, true), Release("v0.2.0-preview.99", 99, true, name:"wrong.exe"),
                    Release("v0.2.0-preview.100", 100, true, hash:"sha256:bad") };
            if (IncludeStable) releases.Add(Release("v0.2.0", 2, false));
            return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK)
            {
                Content = new StringContent(JsonSerializer.Serialize(releases))
            });
        }
    }
}
