using System.Runtime.InteropServices;

namespace ZL;

internal sealed class ReleaseCredential(string repository)
{
    private const uint GenericCredential = 1, PersistOnThisComputer = 2;
    private const int NotFound = 1168;
    internal const int MaxTokenLength = 512;
    private readonly string target = "ZLWorldEditor:GitHub:" + repository.ToLowerInvariant();

    public string? Read()
    {
        if (!CredRead(target, GenericCredential, 0, out var address))
        {
            if (Marshal.GetLastPInvokeError() == NotFound) return null;
            throw new IOException("Windows 資格情報マネージャーから更新トークンを読み取れませんでした。");
        }
        try
        {
            var credential = Marshal.PtrToStructure<Credential>(address);
            return credential.BlobSize is > 0 and <= MaxTokenLength * sizeof(char) &&
                credential.BlobSize % sizeof(char) == 0 && credential.Blob != IntPtr.Zero
                ? Marshal.PtrToStringUni(credential.Blob, (int)credential.BlobSize / sizeof(char))
                : null;
        }
        finally { CredFree(address); }
    }

    public void Save(string token)
    {
        if (token.Length is 0 or > MaxTokenLength || token.Any(char.IsControl))
            throw new ArgumentException("Invalid update token.", nameof(token));
        IntPtr blob = Marshal.StringToCoTaskMemUni(token);
        try
        {
            var credential = new Credential
            {
                Type = GenericCredential, TargetName = target, Blob = blob,
                BlobSize = (uint)(token.Length * sizeof(char)), Persist = PersistOnThisComputer,
                UserName = "GitHub"
            };
            if (!CredWrite(ref credential, 0))
                throw new IOException("Windows 資格情報マネージャーに更新トークンを保存できませんでした。");
        }
        finally { Marshal.ZeroFreeCoTaskMemUnicode(blob); }
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct Credential
    {
        public uint Flags, Type;
        public string? TargetName, Comment;
        public System.Runtime.InteropServices.ComTypes.FILETIME LastWritten;
        public uint BlobSize;
        public IntPtr Blob;
        public uint Persist, AttributeCount;
        public IntPtr Attributes;
        public string? TargetAlias, UserName;
    }

    [DllImport("Advapi32.dll", EntryPoint = "CredReadW", CharSet = CharSet.Unicode, ExactSpelling = true, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool CredRead(string name, uint type, uint flags, out IntPtr credential);

    [DllImport("Advapi32.dll", EntryPoint = "CredWriteW", CharSet = CharSet.Unicode, ExactSpelling = true, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool CredWrite(ref Credential credential, uint flags);

    [DllImport("Advapi32.dll", ExactSpelling = true)]
    private static extern void CredFree(IntPtr buffer);
}
