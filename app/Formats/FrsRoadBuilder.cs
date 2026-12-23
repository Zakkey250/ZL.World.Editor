using System.Runtime.InteropServices;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace ZL;

[ComVisible(true)]
[ClassInterface(ClassInterfaceType.AutoDispatch)]
public sealed class FrsRoadBuilder
{
    private const string Library = "ZL.FrsRoadBuilder.dll";

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    private static extern IntPtr ZlBuildFrsRoads([MarshalAs(UnmanagedType.LPUTF8Str)] string input);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    private static extern void ZlFreeFrsRoads(IntPtr output);

    internal static JsonElement ExportCarp(JsonElement network,string input,string output)
    {
        var request=JsonNode.Parse(network.GetRawText()) as JsonObject
            ?? throw new InvalidDataException("FRS 道路データが無効です。");
        request["carp"]=new JsonObject { ["input"]=input, ["output"]=output };
        using var result=JsonDocument.Parse(new FrsRoadBuilder().Build(request.ToJsonString()));
        if(result.RootElement.TryGetProperty("error",out var error))
            throw new InvalidDataException(error.GetString());
        return result.RootElement.Clone();
    }

    public string Build(string input)
    {
        var result = ZlBuildFrsRoads(input);
        if (result == IntPtr.Zero) throw new OutOfMemoryException();
        try { return Marshal.PtrToStringUTF8(result)!; }
        finally { ZlFreeFrsRoads(result); }
    }
}
