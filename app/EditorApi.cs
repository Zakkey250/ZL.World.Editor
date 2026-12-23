using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace ZL;

internal sealed class EditorApi : IDisposable
{
    private sealed record Mutation(string id, JsonElement request);
    private const int MaxBody = 5 * 1024 * 1024;
    private readonly HttpListener listener = new();
    private readonly object gate = new();
    private readonly Queue<Mutation> pending = new();
    private readonly Dictionary<string, (DateTime expires, object? result)> receipts = new();
    private readonly string token = Convert.ToHexString(RandomNumberGenerator.GetBytes(32));
    private readonly string descriptor;
    private JsonElement context = JsonSerializer.SerializeToElement<object?>(null);

    public string Url { get; }
    public string Descriptor => descriptor;

    public EditorApi()
    {
        var probe = new TcpListener(IPAddress.Loopback, 0);
        probe.Start();
        int port = ((IPEndPoint)probe.LocalEndpoint).Port;
        probe.Stop();
        Url = $"http://127.0.0.1:{port}/";
        listener.Prefixes.Add(Url);
        string root = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "ZLWorldEditor", "api");
        Directory.CreateDirectory(root);
        descriptor = Path.Combine(root, $"{Environment.ProcessId}.json");
        listener.Start();
        try { Files.Atomic(descriptor, file => JsonSerializer.Serialize(file, new { url = Url, token, pid = Environment.ProcessId })); }
        catch { listener.Close(); throw; }
        _ = Serve();
    }

    public object? Poll(JsonElement value)
    {
        lock (gate)
        {
            context = value.GetProperty("context").Clone();
            if (value.TryGetProperty("receipt", out var receipt) && receipt.ValueKind == JsonValueKind.Object)
            {
                var id = receipt.GetProperty("id").GetString()!;
                if (receipts.ContainsKey(id))
                    receipts[id] = (DateTime.UtcNow.AddMinutes(5), receipt.GetProperty("result").Clone());
            }
            if (value.GetProperty("ready").GetBoolean() && pending.TryDequeue(out var next))
                return next;
            return null;
        }
    }

    private async Task Serve()
    {
        while (listener.IsListening)
        {
            HttpListenerContext connection;
            try { connection = await listener.GetContextAsync().ConfigureAwait(false); }
            catch (Exception ex) when (ex is HttpListenerException or ObjectDisposedException) { return; }
            _ = ProcessRequest(connection);
        }
    }

    private async Task ProcessRequest(HttpListenerContext connection)
    {
        var req = connection.Request;
        using var response = connection.Response;
        response.ContentType = "application/json; charset=utf-8";
        response.Headers["Cache-Control"] = "no-store";
        async Task Send(int status, object? data)
        {
            response.StatusCode = status;
            await JsonSerializer.SerializeAsync(response.OutputStream, data).ConfigureAwait(false);
        }
        try
        {
            if (req.RemoteEndPoint is null || !IPAddress.IsLoopback(req.RemoteEndPoint.Address) ||
                req.Headers["Origin"] is not null || !CryptographicOperations.FixedTimeEquals(
                    Encoding.UTF8.GetBytes(req.Headers["Authorization"] ?? ""), Encoding.UTF8.GetBytes("Bearer " + token)))
            { await Send(401, new { error = "Local API authentication required" }); return; }
            string route = req.Url!.AbsolutePath;
            if (req.HttpMethod == "GET" && route == "/v1/context")
            {
                JsonElement snapshot;
                lock (gate) snapshot = context;
                await Send(200, snapshot);
                return;
            }
            const string operations = "/v1/operations";
            if (req.HttpMethod == "GET" && route.StartsWith(operations + "/", StringComparison.Ordinal))
            {
                bool found;
                object? result;
                lock (gate)
                {
                    found = receipts.TryGetValue(route[(operations.Length + 1)..], out var receipt);
                    result = receipt.result;
                }
                if (found) await Send(result is null ? 202 : 200, result ?? new { state = "pending" });
                else await Send(404, new { error = "Unknown operation" });
                return;
            }
            if (req.HttpMethod != "POST" || route is not (operations or "/v1/buildings"))
            { await Send(404, new { error = "Unknown endpoint" }); return; }
            if (req.ContentLength64 is <= 0 or > MaxBody || req.ContentType?.StartsWith("application/json", StringComparison.OrdinalIgnoreCase) != true)
            { await Send(400, new { error = "A JSON body of at most 5 MiB is required" }); return; }
            var body = new byte[(int)req.ContentLength64];
            using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(10));
            await req.InputStream.ReadExactlyAsync(body, timeout.Token).ConfigureAwait(false);
            using var parsed = JsonDocument.Parse(body, new JsonDocumentOptions { MaxDepth = 24 });
            var operation = parsed.RootElement;
            if (operation.ValueKind != JsonValueKind.Object ||
                !operation.TryGetProperty("scope", out var scope) || scope.ValueKind != JsonValueKind.String ||
                !operation.TryGetProperty("revision", out var revision) || !revision.TryGetInt32(out _) ||
                !operation.TryGetProperty("kind", out var kind) || kind.ValueKind != JsonValueKind.String ||
                kind.GetString() is not ("buildings" or "roadTerrain") ||
                (route == "/v1/buildings" && kind.GetString() != "buildings"))
            { await Send(400, new { error = "scope, revision and a supported operation kind are required" }); return; }
            string? id = null, blocked = null;
            lock (gate)
            {
                foreach (string expired in receipts.Where(x => x.Value.expires < DateTime.UtcNow).Select(x => x.Key).ToArray())
                    receipts.Remove(expired);
                if (context.ValueKind != JsonValueKind.Object || context.GetProperty("scope").GetString() != scope.GetString() ||
                    context.GetProperty("revision").GetInt32() != revision.GetInt32())
                    blocked = "The active editor selection or revision changed";
                else if (pending.Count >= 8 || receipts.Count >= 128)
                    blocked = "The editor queue is full";
                else
                {
                    id = Guid.NewGuid().ToString("N");
                    receipts[id] = (DateTime.UtcNow.AddMinutes(5), null);
                    pending.Enqueue(new Mutation(id, operation.Clone()));
                }
            }
            if (id is null) await Send(409, new { error = blocked });
            else await Send(202, new { id });
        }
        catch (Exception ex) when (ex is JsonException or InvalidOperationException or IOException or OperationCanceledException)
        {
            try { await Send(400, new { error = "Invalid or incomplete request" }); } catch { }
        }
        catch (HttpListenerException) { }
        catch (ObjectDisposedException) { }
    }

    public void Dispose()
    {
        listener.Close();
        try { File.Delete(descriptor); } catch (IOException) { }
    }
}
