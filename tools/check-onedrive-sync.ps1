# Checks whether OneDrive has really synced a file (attribute 0x420 is NOT proof after overwriting a file).
# Usage: powershell -ExecutionPolicy Bypass -File tools\check-onedrive-sync.ps1 <path> [-TimeoutMinutes 10]
# Uses the cloud files placeholder state of the directory entry: bit 8 = IN_SYNC.
param(
    [Parameter(Mandatory = $true)][string]$Path,
    [int]$TimeoutMinutes = 10
)
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class CfSync {
    [DllImport("ntdll.dll")] static extern int RtlSetProcessPlaceholderCompatibilityMode(sbyte mode);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr FindFirstFileW(string name, IntPtr data);
    [DllImport("kernel32.dll")] static extern bool FindClose(IntPtr h);
    [DllImport("cldapi.dll")] static extern uint CfGetPlaceholderStateFromFindData(IntPtr data);
    public static long State(string path) {
        RtlSetProcessPlaceholderCompatibilityMode(2);
        IntPtr buf = Marshal.AllocHGlobal(1024);
        try {
            for (int i = 0; i < 1024; i++) Marshal.WriteByte(buf, i, 0);
            IntPtr h = FindFirstFileW(path, buf);
            if (h == new IntPtr(-1)) return -1;
            FindClose(h);
            return (long)CfGetPlaceholderStateFromFindData(buf);
        } finally { Marshal.FreeHGlobal(buf); }
    }
}
'@
$full = (Resolve-Path -LiteralPath $Path).ProviderPath
$deadline = (Get-Date).AddMinutes($TimeoutMinutes)
while ($true) {
    $s = [CfSync]::State($full)
    if ($s -lt 0) { Write-Output "ERROR: cannot query $full"; exit 2 }
    $inSync = ($s -band 8) -ne 0
    Write-Output ("{0} state=0x{1:X} in_sync={2}" -f (Get-Date -Format HH:mm:ss), $s, $inSync)
    if ($inSync) { Write-Output "SYNCED: $full"; exit 0 }
    if ((Get-Date) -gt $deadline) { Write-Output "NOT SYNCED after $TimeoutMinutes minutes: $full"; exit 1 }
    Start-Sleep -Seconds 10
}
