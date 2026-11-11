// SPDX-License-Identifier: GPL-2.0-or-later
// Read-only verification against an EXPLICIT original catalog. Never searches
// installed catalogs, stages a package, or changes catalog registration.
using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;

public static class XoneRecoveryCatalogV1
{
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct CatalogInfo
    {
        public uint Size, Version;
        [MarshalAs(UnmanagedType.LPWStr)] public string CatalogPath;
        [MarshalAs(UnmanagedType.LPWStr)] public string MemberTag;
        [MarshalAs(UnmanagedType.LPWStr)] public string MemberPath;
        public IntPtr MemberFile, Hash;
        public uint HashLength;
        public IntPtr CatalogContext, Admin;
    }
    [StructLayout(LayoutKind.Sequential)]
    struct TrustData
    {
        public uint Size;
        public IntPtr PolicyCallback, SipClient;
        public uint UIChoice, RevocationChecks, UnionChoice;
        public IntPtr Catalog;
        public uint StateAction;
        public IntPtr StateData, UrlReference;
        public uint ProviderFlags, UIContext;
        public IntPtr SignatureSettings;
    }
    [DllImport("wintrust.dll", CharSet = CharSet.Unicode, ExactSpelling = true, SetLastError = true)]
    static extern bool CryptCATAdminAcquireContext2(out IntPtr context, IntPtr subsystem,
        string algorithm, IntPtr strongHashPolicy, uint flags);
    [DllImport("wintrust.dll", ExactSpelling = true, SetLastError = true)]
    static extern bool CryptCATAdminCalcHashFromFileHandle2(IntPtr context, IntPtr file,
        ref uint length, [Out] byte[] hash, uint flags);
    [DllImport("wintrust.dll", ExactSpelling = true)]
    static extern bool CryptCATAdminReleaseContext(IntPtr context, uint flags);
    [DllImport("wintrust.dll", ExactSpelling = true)]
    static extern int WinVerifyTrust(IntPtr window, ref Guid action, ref TrustData data);
    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, ExactSpelling = true, SetLastError = true)]
    static extern bool SetupGetInfDriverStoreLocationW(string inf, IntPtr platform,
        string locale, StringBuilder buffer, uint size, out uint required);

    public static string DriverStoreInf(string publishedInf)
    {
        uint required;
        StringBuilder path = new StringBuilder(32768);
        if (!SetupGetInfDriverStoreLocationW(publishedInf, IntPtr.Zero, null, path, (uint)path.Capacity, out required))
            throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error(), "Cannot resolve the published driver store package.");
        return path.ToString();
    }

    // WinVerifyTrust validates the file's SIP hash AND its membership in this
    // particular signed catalog. An independently signed but unrelated SYS fails.
    // https://learn.microsoft.com/windows/win32/api/wintrust/ns-wintrust-wintrust_catalog_info
    public static bool Verify(string catalog, string member)
    {
        foreach (string algorithm in new string[] { "SHA256", "SHA1" })
        {
            IntPtr admin = IntPtr.Zero, info = IntPtr.Zero;
            bool marshaled = false;
            try
            {
                if (!CryptCATAdminAcquireContext2(out admin, IntPtr.Zero, algorithm, IntPtr.Zero, 0))
                    continue;
                using (FileStream file = new FileStream(member, FileMode.Open, FileAccess.Read, FileShare.Read))
                {
                    uint length = 0;
                    IntPtr handle = file.SafeFileHandle.DangerousGetHandle();
                    if (!CryptCATAdminCalcHashFromFileHandle2(admin, handle, ref length, null, 0) || length == 0 || length > 128)
                        continue;
                    byte[] hash = new byte[length];
                    if (!CryptCATAdminCalcHashFromFileHandle2(admin, handle, ref length, hash, 0))
                        continue;
                    CatalogInfo ci = new CatalogInfo();
                    ci.Size = (uint)Marshal.SizeOf(typeof(CatalogInfo));
                    ci.CatalogPath = Path.GetFullPath(catalog);
                    ci.MemberTag = BitConverter.ToString(hash).Replace("-", "");
                    ci.MemberPath = Path.GetFullPath(member);
                    ci.MemberFile = handle;
                    ci.Admin = admin;
                    info = Marshal.AllocHGlobal((int)ci.Size);
                    Marshal.StructureToPtr(ci, info, false);
                    marshaled = true;
                    TrustData data = new TrustData();
                    data.Size = (uint)Marshal.SizeOf(typeof(TrustData));
                    data.UIChoice = 2; // WTD_UI_NONE
                    data.UnionChoice = 2; // WTD_CHOICE_CATALOG
                    data.Catalog = info;
                    data.StateAction = 1; // WTD_STATEACTION_VERIFY
                    data.ProviderFlags = 0x1000; // WTD_CACHE_ONLY_URL_RETRIEVAL
                    Guid action = new Guid("00AAC56B-CD44-11D0-8CC2-00C04FC295EE");
                    int status;
                    try { status = WinVerifyTrust(new IntPtr(-1), ref action, ref data); }
                    finally
                    {
                        data.StateAction = 2; // WTD_STATEACTION_CLOSE, also after failure
                        WinVerifyTrust(new IntPtr(-1), ref action, ref data);
                    }
                    if (status == 0) return true;
                }
            }
            finally
            {
                if (marshaled) Marshal.DestroyStructure(info, typeof(CatalogInfo));
                if (info != IntPtr.Zero) Marshal.FreeHGlobal(info);
                if (admin != IntPtr.Zero) CryptCATAdminReleaseContext(admin, 0);
            }
        }
        return false;
    }
}
