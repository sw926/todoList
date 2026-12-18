# tests/smoke.ps1 -- SimpleTodo GUI smoke test on a real Windows desktop session.
#
# Drives SimpleTodo.exe through its real UI (window messages, no mocks) and
# verifies each step against both the UI state and the data file (todo.md).
# A screenshot is written to -ShotDir at every step so the run can be reviewed.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File tests\smoke.ps1 -Exe SimpleTodo.exe [-RequireExit]
#
#   -RequireExit  fail if "SimpleTodo.exe --exit" does not stop the running instance
#
# A failed check is recorded and the run continues, so one run reports every
# problem; a timeout or a missing window aborts immediately.
#
# Keep this file pure ASCII: Windows PowerShell 5.1 reads BOM-less scripts using
# the ANSI code page, which would corrupt non-ASCII literals.
param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [string]$ShotDir = 'shots',
    [switch]$RequireExit
)

$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).Path
$ShotDir = [System.IO.Path]::GetFullPath((Join-Path (Get-Location).Path $ShotDir))
New-Item -ItemType Directory -Force -Path $ShotDir | Out-Null

# The data directory deliberately contains a space and non-ASCII characters
# (U+5192 U+70DF), like %APPDATA% under a Chinese user name: the whole file
# layer must cope with UTF-8 paths. SIMPLETODO_DATA_DIR redirects the app there.
$DataDir = Join-Path $env:TEMP ('SimpleTodo ' + [char]0x5192 + [char]0x70DF + ' data')
$env:SIMPLETODO_DATA_DIR = $DataDir
$DataFile = Join-Path $DataDir 'todo.md'
Write-Host "data directory: $DataDir"
# Optional trace of what the app does, written by the app itself.
$LogFile = Join-Path $ShotDir 'simpletodo.log'
$env:SIMPLETODO_LOG = $LogFile
$script:checks = 0
$script:proc = $null
$script:main = [IntPtr]::Zero
$script:dlg = [IntPtr]::Zero

$source = @'
using System;
using System.Text;
using System.Runtime.InteropServices;

public struct RECT { public int Left; public int Top; public int Right; public int Bottom; }

public static class Smoke
{
    public delegate bool EnumProc(IntPtr h, IntPtr l);

    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    public static extern IntPtr FindWindow(string cls, string title);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
    // SetWindowText only updates the window manager's copy of the text when the
    // window belongs to another process; the control itself never sees it. For a
    // control in another process WM_SETTEXT must be sent directly (the system
    // marshals it), and its real content read back with WM_GETTEXT.
    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "SendMessageTimeoutW", SetLastError = true)]
    public static extern IntPtr SendMessageText(IntPtr h, uint msg, IntPtr wp, string lp, uint flags, uint timeout, out IntPtr result);
    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "SendMessageTimeoutW", SetLastError = true)]
    public static extern IntPtr SendMessageRead(IntPtr h, uint msg, IntPtr wp, StringBuilder lp, uint flags, uint timeout, out IntPtr result);
    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "GetClassNameW")]
    public static extern int GetClassName(IntPtr h, StringBuilder sb, int max);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
    [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr h, uint cmd);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
    [DllImport("user32.dll")] public static extern int GetSystemMetrics(int n);

    [DllImport("kernel32.dll", SetLastError = true)] public static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
    [DllImport("kernel32.dll", SetLastError = true)] public static extern IntPtr VirtualAllocEx(IntPtr proc, IntPtr addr, UIntPtr size, uint type, uint protect);
    [DllImport("kernel32.dll", SetLastError = true)] public static extern bool VirtualFreeEx(IntPtr proc, IntPtr addr, UIntPtr size, uint type);
    [DllImport("kernel32.dll", SetLastError = true)] public static extern bool WriteProcessMemory(IntPtr proc, IntPtr addr, byte[] buf, UIntPtr size, out UIntPtr done);
    [DllImport("kernel32.dll", SetLastError = true)] public static extern bool ReadProcessMemory(IntPtr proc, IntPtr addr, byte[] buf, UIntPtr size, out UIntPtr done);
    [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);

    public const int LVHT_ONITEMSTATEICON = 0x0008;

    public static IntPtr MainWindow { get { return FindWindow("SimpleTodoMainWnd", null); } }
    public static IntPtr ListWnd
    {
        get { IntPtr m = MainWindow; return m == IntPtr.Zero ? IntPtr.Zero : GetDlgItem(m, 1001); }
    }

    public static int ItemCount()
    {
        IntPtr l = ListWnd;
        return l == IntPtr.Zero ? -1 : (int)SendMessage(l, 0x1004, IntPtr.Zero, IntPtr.Zero);
    }

    public static bool SetControlText(IntPtr h, string text)
    {
        IntPtr result;
        return SendMessageText(h, 0x000C, IntPtr.Zero, text, 0x0002, 5000, out result) != IntPtr.Zero;
    }

    public static string ControlText(IntPtr h)
    {
        StringBuilder sb = new StringBuilder(4096);
        IntPtr result;
        SendMessageRead(h, 0x000D, (IntPtr)sb.Capacity, sb, 0x0002, 5000, out result);
        return sb.ToString();
    }

    // LM_COUNT, the link list's own message (no pointers involved): tells whether the
    // detail dialog has finished loading its links.
    public static int LinkCount(IntPtr dlg)
    {
        IntPtr lv = GetDlgItem(dlg, 2303);
        return lv == IntPtr.Zero ? -1 : (int)SendMessage(lv, 0x0403, IntPtr.Zero, IntPtr.Zero);
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct GUITHREADINFO
    {
        public uint cbSize; public uint flags;
        public IntPtr hwndActive, hwndFocus, hwndCapture, hwndMenuOwner, hwndMoveSize, hwndCaret;
        public RECT rcCaret;
    }
    [DllImport("user32.dll")] public static extern bool GetGUIThreadInfo(uint tid, ref GUITHREADINFO info);
    [DllImport("user32.dll")] public static extern IntPtr GetParent(IntPtr h);

    // True once the dialog is the active window of its thread and the keyboard focus
    // is on one of its controls: the dialog manager does this after WM_INITDIALOG,
    // whose handlers reset the controls. Input written earlier is wiped.
    public static bool DialogReady(IntPtr dlg)
    {
        uint pid;
        GUITHREADINFO gi = new GUITHREADINFO();
        gi.cbSize = (uint)Marshal.SizeOf(typeof(GUITHREADINFO));
        return GetGUIThreadInfo(GetWindowThreadProcessId(dlg, out pid), ref gi) &&
               gi.hwndActive == dlg && gi.hwndFocus != IntPtr.Zero && GetParent(gi.hwndFocus) == dlg;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    public struct ACTCTX
    {
        public uint cbSize; public uint dwFlags;
        public string lpSource; public ushort wProcessorArchitecture; public ushort wLangId;
        public string lpAssemblyDirectory; public IntPtr lpResourceName;
        public string lpApplicationName; public IntPtr hModule;
    }
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern IntPtr CreateActCtx(ref ACTCTX act);
    [DllImport("kernel32.dll")] public static extern void ReleaseActCtx(IntPtr h);

    // What the app gets when it activates manifest #2 at run time: 0, or the Win32 error.
    public static int TryActCtx(string exe, ushort resourceId)
    {
        ACTCTX act = new ACTCTX();
        act.cbSize = (uint)Marshal.SizeOf(typeof(ACTCTX));
        act.dwFlags = 0x00000008;               // ACTCTX_FLAG_RESOURCE_NAME_VALID
        act.lpSource = exe;
        act.lpResourceName = (IntPtr)resourceId;
        IntPtr h = CreateActCtx(ref act);
        if (h == (IntPtr)(-1)) return Marshal.GetLastWin32Error();
        ReleaseActCtx(h);
        return 0;
    }

    // 2 = checked, 1 = unchecked, 0 = no state image
    public static int CheckState(int index)
    {
        IntPtr l = ListWnd;
        if (l == IntPtr.Zero) return -1;
        return ((int)SendMessage(l, 0x102C, (IntPtr)index, (IntPtr)0xF000) & 0xF000) >> 12;
    }

    public static string ClassName(IntPtr h)
    {
        StringBuilder sb = new StringBuilder(128);
        GetClassName(h, sb, sb.Capacity);
        return sb.ToString();
    }

    // The #32770 dialog (or message box) owned by `owner`.
    public static IntPtr OwnedDialog(IntPtr owner)
    {
        if (owner == IntPtr.Zero) return IntPtr.Zero;
        IntPtr found = IntPtr.Zero;
        EnumWindows(delegate(IntPtr h, IntPtr l)
        {
            if (GetWindow(h, 4) == owner && ClassName(h) == "#32770") { found = h; return false; }
            return true;
        }, IntPtr.Zero);
        return found;
    }

    public static IntPtr[] WindowsOfClass(string cls)
    {
        System.Collections.Generic.List<IntPtr> res = new System.Collections.Generic.List<IntPtr>();
        EnumWindows(delegate(IntPtr h, IntPtr l)
        {
            if (IsWindowVisible(h) && ClassName(h) == cls) res.Add(h);
            return true;
        }, IntPtr.Zero);
        return res.ToArray();
    }

    // ListView messages carry pointers, which are not marshalled across
    // processes: allocate the buffer inside the target process instead.
    static IntPtr RemoteAlloc(IntPtr list, out IntPtr proc)
    {
        uint pid;
        GetWindowThreadProcessId(list, out pid);
        proc = OpenProcess(0x0438, false, pid);
        if (proc == IntPtr.Zero) return IntPtr.Zero;
        return VirtualAllocEx(proc, IntPtr.Zero, new UIntPtr(64), 0x3000, 0x04);
    }

    static void RemoteFree(IntPtr proc, IntPtr mem)
    {
        if (mem != IntPtr.Zero) VirtualFreeEx(proc, mem, UIntPtr.Zero, 0x8000);
        if (proc != IntPtr.Zero) CloseHandle(proc);
    }

    // Client rect of an item: code 0 = LVIR_BOUNDS (the row), 2 = LVIR_LABEL.
    // An empty rect is returned when the rect cannot be read.
    public static RECT ItemRect(int index, int code)
    {
        RECT res = new RECT();
        IntPtr list = ListWnd, proc;
        if (list == IntPtr.Zero) return res;
        IntPtr mem = RemoteAlloc(list, out proc);
        if (mem == IntPtr.Zero) { RemoteFree(proc, mem); return res; }
        UIntPtr done;
        WriteProcessMemory(proc, mem, BitConverter.GetBytes(code), new UIntPtr(4), out done);
        int ok = (int)SendMessage(list, 0x100E, (IntPtr)index, mem);
        byte[] buf = new byte[16];
        ReadProcessMemory(proc, mem, buf, new UIntPtr(16), out done);
        RemoteFree(proc, mem);
        if (ok == 0) return res;
        res.Left = BitConverter.ToInt32(buf, 0);
        res.Top = BitConverter.ToInt32(buf, 4);
        res.Right = BitConverter.ToInt32(buf, 8);
        res.Bottom = BitConverter.ToInt32(buf, 12);
        return res;
    }

    // LVM_HITTEST flags for a client point; -1 when the test cannot run.
    public static int HitTest(int x, int y)
    {
        IntPtr list = ListWnd, proc;
        if (list == IntPtr.Zero) return -1;
        IntPtr mem = RemoteAlloc(list, out proc);
        if (mem == IntPtr.Zero) { RemoteFree(proc, mem); return -1; }
        UIntPtr done;
        byte[] buf = new byte[24];
        BitConverter.GetBytes(x).CopyTo(buf, 0);
        BitConverter.GetBytes(y).CopyTo(buf, 4);
        WriteProcessMemory(proc, mem, buf, new UIntPtr(24), out done);
        SendMessage(list, 0x1012, (IntPtr)(-1), mem);
        ReadProcessMemory(proc, mem, buf, new UIntPtr(24), out done);
        RemoteFree(proc, mem);
        return BitConverter.ToInt32(buf, 8);
    }

    static IntPtr MakeLParam(int x, int y)
    {
        return (IntPtr)(((long)(ushort)y << 16) | (long)(ushort)x);
    }

    public static void Click(IntPtr h, int x, int y)
    {
        IntPtr lp = MakeLParam(x, y);
        PostMessage(h, 0x0201, (IntPtr)1, lp);
        PostMessage(h, 0x0202, IntPtr.Zero, lp);
    }

    public static void DoubleClick(IntPtr h, int x, int y)
    {
        IntPtr lp = MakeLParam(x, y);
        PostMessage(h, 0x0201, (IntPtr)1, lp);
        PostMessage(h, 0x0202, IntPtr.Zero, lp);
        PostMessage(h, 0x0203, (IntPtr)1, lp);
    }

    public static void Key(IntPtr h, int vk)
    {
        PostMessage(h, 0x0100, (IntPtr)vk, IntPtr.Zero);
        PostMessage(h, 0x0101, (IntPtr)vk, IntPtr.Zero);
    }

    public static void Shot(IntPtr h, string path)
    {
        RECT r;
        GetWindowRect(h, out r);
        int w = r.Right - r.Left, hh = r.Bottom - r.Top;
        if (w <= 0 || hh <= 0) return;
        using (System.Drawing.Bitmap bmp = new System.Drawing.Bitmap(w, hh))
        {
            using (System.Drawing.Graphics g = System.Drawing.Graphics.FromImage(bmp))
            {
                IntPtr hdc = g.GetHdc();
                PrintWindow(h, hdc, 2);
                g.ReleaseHdc(hdc);
            }
            bmp.Save(path, System.Drawing.Imaging.ImageFormat.Png);
        }
    }

    public static bool DesktopShot(string path)
    {
        try
        {
            int w = GetSystemMetrics(0), hh = GetSystemMetrics(1);
            if (w <= 0 || hh <= 0) return false;
            using (System.Drawing.Bitmap bmp = new System.Drawing.Bitmap(w, hh))
            {
                using (System.Drawing.Graphics g = System.Drawing.Graphics.FromImage(bmp))
                {
                    g.CopyFromScreen(0, 0, 0, 0, new System.Drawing.Size(w, hh));
                }
                bmp.Save(path, System.Drawing.Imaging.ImageFormat.Png);
            }
            return true;
        }
        catch { return false; }
    }
}
'@
Add-Type -TypeDefinition $source -ReferencedAssemblies System.Drawing

# ---------------------------------------------------------------- helpers

function Fail([string]$Message) {
    Write-Host "FAIL: $Message"
    try { [Smoke]::DesktopShot((Join-Path $ShotDir 'FAIL-desktop.png')) | Out-Null } catch { }
    throw $Message
}

# Record a failed check and keep going.
function Check([bool]$Condition, [string]$What) {
    if ($Condition) { Write-Host "ok: $What" }
    else { Write-Host "CHECK FAILED: $What"; $script:checks++ }
}

function Wait-Until([scriptblock]$Condition, [string]$What, [int]$Seconds = 10) {
    $deadline = (Get-Date).AddSeconds($Seconds)
    while ((Get-Date) -lt $deadline) {
        if (& $Condition) { return }
        Start-Sleep -Milliseconds 100
    }
    Fail "timeout ($Seconds s) waiting for: $What"
}

# Same, but returns $false on timeout instead of aborting.
function Wait-Soft([scriptblock]$Condition, [string]$What, [int]$Seconds = 20) {
    $deadline = (Get-Date).AddSeconds($Seconds)
    while ((Get-Date) -lt $deadline) {
        if (& $Condition) { return $true }
        Start-Sleep -Milliseconds 200
    }
    Write-Host "timeout ($Seconds s) waiting for: $What"
    return $false
}

# Wait for a dialog owned by the main window. The dialog window exists before it is
# initialized (WM_INITDIALOG), and initialization resets its controls, so nothing may be
# typed into it until it is on screen.
function Wait-Dialog([string]$What) {
    $script:dlg = [IntPtr]::Zero
    Wait-Until { $script:dlg = [Smoke]::OwnedDialog($script:main); ($script:dlg -ne [IntPtr]::Zero) } $What 5
    Wait-Until { [Smoke]::IsWindowVisible($script:dlg) } "$What to become visible" 5
    # Initializing a dialog can take a moment on a cold session (input framework, theming).
    if (-not (Wait-Soft { [Smoke]::DialogReady($script:dlg) } "$What to finish initializing" 10)) {
        Start-Sleep -Milliseconds 1000
    }
    Start-Sleep -Milliseconds 150
}

# Set a control's text and make sure it stuck (retries if the dialog was still initializing).
function Set-Text([IntPtr]$Control, [string]$Text, [string]$What) {
    for ($i = 0; $i -lt 20; $i++) {
        [void][Smoke]::SetControlText($Control, $Text)
        Start-Sleep -Milliseconds 100
        if ([Smoke]::ControlText($Control) -eq $Text) { return }
    }
    Fail "$What did not keep its text (read back '$([Smoke]::ControlText($Control))')"
}

# Informational: whether this machine can activate the Common-Controls v6 manifest.
# The app activates it at run time and falls back to the in-box comctl32 when it fails.
function Show-ActCtxInfo {
    try {
        $err = [Smoke]::TryActCtx($Exe, 2)
        if ($err -eq 0) { Write-Host 'activation context for manifest #2 (Common-Controls v6): OK' }
        else { Write-Host ('activation context for manifest #2 (Common-Controls v6): FAILED, Win32 error {0} (0x{0:X8})' -f $err) }
        $sx = @(Get-ChildItem (Join-Path $env:windir 'WinSxS') -Filter '*common-controls*' -ErrorAction SilentlyContinue | ForEach-Object { $_.Name })
        if ($sx.Count) { $sx | ForEach-Object { Write-Host "WinSxS: $_" } } else { Write-Host 'WinSxS: no *common-controls* entries' }
    } catch { Write-Host "activation context probe skipped: $_" }
}

function Shot([IntPtr]$Handle, [string]$Name) {
    Start-Sleep -Milliseconds 300
    if ($Handle -ne [IntPtr]::Zero) { [Smoke]::Shot($Handle, (Join-Path $ShotDir $Name)) }
    Write-Host "screenshot: $Name"
}

function Read-Data { [System.IO.File]::ReadAllText($DataFile, [System.Text.Encoding]::UTF8) }
function Check-Data([string]$Needle, [string]$What) {
    Check ((Read-Data).Contains($Needle)) "todo.md contains '$What'"
}
function Check-NoData([string]$Needle, [string]$What) {
    Check (-not (Read-Data).Contains($Needle)) "todo.md no longer contains '$What'"
}

function Report-Memory([string]$When) {
    $script:proc.Refresh()
    $ws = [int]($script:proc.WorkingSet64 / 1KB)
    $priv = [int]($script:proc.PrivateMemorySize64 / 1KB)
    Write-Host "memory ${When}: working set ${ws} KB, private ${priv} KB"
}

function Show-StartErrors {
    # A manifest the loader rejects shows up here with the exact reason.
    try {
        $events = Get-WinEvent -FilterHashtable @{ LogName = 'Application'; ProviderName = 'SideBySide' } -MaxEvents 3 -ErrorAction Stop
        foreach ($e in $events) { Write-Host ('SideBySide event: ' + ($e.Message -replace "`r?`n", ' | ')) }
    } catch { Write-Host 'no SideBySide events could be read' }
}

function Start-App {
    $script:proc = $null
    try {
        $script:proc = Start-Process -FilePath $Exe -PassThru
    } catch {
        Show-StartErrors
        Fail "the app could not be started: $_"
    }
    $script:main = [IntPtr]::Zero
    $deadline = (Get-Date).AddSeconds(30)
    while ((Get-Date) -lt $deadline -and $script:main -eq [IntPtr]::Zero -and -not $script:proc.HasExited) {
        $script:main = [Smoke]::MainWindow
        if ($script:main -eq [IntPtr]::Zero) { Start-Sleep -Milliseconds 100 }
    }
    if ($script:main -eq [IntPtr]::Zero) {
        Show-StartErrors
        Fail "main window did not appear within 30 s (exited: $($script:proc.HasExited))"
    }
    Start-Sleep -Milliseconds 400
}

function Stop-App {
    if ($script:proc -and -not $script:proc.HasExited) { $script:proc.Kill() }
}

# A point on the text label of a row, clear of the checkbox column.
function Label-Point([int]$Index) {
    $r = [Smoke]::ItemRect($Index, 2)
    if ($r.Right -le $r.Left) { Fail "cannot read the label rect of item $Index" }
    $w = $r.Right - $r.Left
    $x = $r.Left + [int]($w / 4)
    $y = [int](($r.Top + $r.Bottom) / 2)
    return @($x, $y)
}

function Select-Item([int]$Index) {
    $p = Label-Point $Index
    [Smoke]::Click([Smoke]::ListWnd, $p[0], $p[1])
    Start-Sleep -Milliseconds 200
}

function Add-Task([string]$Text) {
    $btn = [Smoke]::GetDlgItem($script:main, 1002)
    if ($btn -eq [IntPtr]::Zero) { Fail 'add button (id 1002) not found' }
    [Smoke]::PostMessage($script:main, 0x0111, [IntPtr]1002, $btn) | Out-Null
    $before = [Smoke]::ItemCount()
    Wait-Dialog 'add dialog'
    $edit = [Smoke]::GetDlgItem($script:dlg, 2201)
    if ($edit -eq [IntPtr]::Zero) { Fail 'add dialog has no edit control (id 2201)' }
    Set-Text $edit $Text 'the add dialog input'
    [Smoke]::PostMessage($script:dlg, 0x0111, [IntPtr]1, [IntPtr]::Zero) | Out-Null
    Wait-Until { -not [Smoke]::IsWindow($script:dlg) } 'add dialog to close' 5
    Wait-Until { [Smoke]::ItemCount() -gt $before } 'the new task to appear in the list' 5
}

function Open-Detail([int]$Index) {
    $p = Label-Point $Index
    [Smoke]::DoubleClick([Smoke]::ListWnd, $p[0], $p[1])
    Wait-Dialog 'detail dialog'
    Wait-Until { ([Smoke]::LinkCount($script:dlg) -gt 0) } 'the detail dialog to list its links' 5
}

# Ask the running instance to quit; returns $true when it exited by itself.
function Request-Exit {
    $helper = Start-Process -FilePath $Exe -ArgumentList '--exit' -PassThru
    [void]$helper.WaitForExit(15000)
    if ($script:proc.WaitForExit(15000)) { return $true }
    if ($RequireExit) { Fail "'--exit' did not stop the running instance" }
    Write-Host 'WARN: --exit not supported by this build; killing the process'
    Stop-App
    return $false
}

# U+4E70 U+725B U+5976
$cn = -join [char[]](0x4E70, 0x725B, 0x5976)
$longName = 'A very long task name to check truncation 0123456789 0123456789 0123456789'

try {
    # ------------------------------------------------------------ clean slate
    Get-Process -Name 'SimpleTodo*' -ErrorAction SilentlyContinue | Stop-Process -Force
    if (Test-Path $DataDir) { Remove-Item -Recurse -Force $DataDir }
    New-Item -ItemType Directory -Force -Path $DataDir | Out-Null
    $linkRoot = Join-Path $env:TEMP 'simpletodo-smoke'
    if (Test-Path $linkRoot) { Remove-Item -Recurse -Force $linkRoot }
    $linkDir = Join-Path $linkRoot 'folder with spaces'
    New-Item -ItemType Directory -Force -Path $linkDir | Out-Null
    $linkFile = Join-Path $linkRoot 'notes.txt'
    Set-Content -Path $linkFile -Value 'hello from SimpleTodo smoke test'

    $nl = "`n"
    $seed = '# smoke seed' + $nl + $nl +
        '- [ ] Open file link' + $nl + '  - `' + $linkFile + '`' + $nl + $nl +
        '- [ ] Open folder link' + $nl + '  - `' + $linkDir + '`' + $nl + $nl
    [System.IO.File]::WriteAllText($DataFile, $seed, (New-Object System.Text.UTF8Encoding($false)))

    # ------------------------------------------------------------ 1. start
    Write-Host '--- 1. start with a seeded todo.md ---'
    Start-App
    $n = [Smoke]::ItemCount()
    Check ($n -eq 2) "2 seeded tasks are listed (found $n)"
    Report-Memory 'after start'
    Show-ActCtxInfo
    # What the app decided: which comctl32 it got, and through which activation path.
    if (Test-Path $LogFile) { Get-Content $LogFile | Where-Object { $_ -match '^(start|init|data file|comctl6):' } | ForEach-Object { Write-Host "app: $_" } }
    Shot $script:main '01-start.png'

    # ------------------------------------------------------------ 2. add
    Write-Host '--- 2. add 3 tasks through the add dialog ---'
    Add-Task 'Buy milk'
    Add-Task ('  ' + $cn + '  ')
    Add-Task $longName
    $n = [Smoke]::ItemCount()
    Check ($n -eq 5) "5 tasks after adding 3 (found $n)"
    Check-Data '- [ ] Buy milk' 'the added task'
    Check-Data ('- [ ] ' + $cn) 'the Chinese task name (surrounding blanks trimmed)'
    Shot $script:main '02-added.png'

    # ------------------------------------------------------------ 3. check
    Write-Host '--- 3. click the checkbox of item 2 ---'
    $list = [Smoke]::ListWnd
    $r = [Smoke]::ItemRect(2, 0)
    if ($r.Right -le $r.Left) { Fail 'cannot read the row rect of item 2' }
    $y = [int](($r.Top + $r.Bottom) / 2)
    $checkX = -1
    for ($x = 2; $x -lt 80; $x += 2) {
        if (([Smoke]::HitTest($x, $y) -band [Smoke]::LVHT_ONITEMSTATEICON) -ne 0) { $checkX = $x; break }
    }
    if ($checkX -lt 0) { Fail 'no checkbox under item 2 (LVHT_ONITEMSTATEICON never reported)' }
    Write-Host "checkbox found at x=$checkX y=$y"
    [Smoke]::Click($list, $checkX, $y)
    Wait-Until { [Smoke]::CheckState(2) -eq 2 } 'item 2 to become checked' 5
    Start-Sleep -Milliseconds 300
    Check-Data '- [x] Buy milk' 'the checked task is persisted'
    Shot $script:main '03-checked.png'

    # ------------------------------------------------------------ 4. details
    Write-Host '--- 4. details: file link + description ---'
    Open-Detail 0
    Shot $script:dlg '04-detail.png'
    $lv = [Smoke]::GetDlgItem($script:dlg, 2303)
    if ($lv -eq [IntPtr]::Zero) { Fail 'detail dialog has no link list (id 2303)' }
    $script:notepad = $null
    [Smoke]::Click($lv, 30, 12)
    $opened = Wait-Soft {
        $script:notepad = Get-Process -Name notepad -ErrorAction SilentlyContinue | Select-Object -First 1
        ($script:notepad -ne $null)
    } 'the default .txt handler (notepad)' 20
    Check $opened 'clicking a file link opens the file in its default program'
    if ($script:notepad) { Stop-Process -Id $script:notepad.Id -Force -ErrorAction SilentlyContinue }

    $desc = [Smoke]::GetDlgItem($script:dlg, 2302)
    if ($desc -eq [IntPtr]::Zero) { Fail 'detail dialog has no description box (id 2302)' }
    Set-Text $desc "Line one`r`nLine two" 'the description box'
    Shot $script:dlg '05-detail-filled.png'
    [Smoke]::PostMessage($script:dlg, 0x0111, [IntPtr]1, [IntPtr]::Zero) | Out-Null
    Wait-Until { -not [Smoke]::IsWindow($script:dlg) } 'detail dialog to close' 5
    Check-Data '  > Line one' 'the saved description (line 1)'
    Check-Data '  > Line two' 'the saved description (line 2)'

    # ------------------------------------------------------------ 5. folder link
    Write-Host '--- 5. details: folder link ---'
    $script:before = [Smoke]::WindowsOfClass('CabinetWClass')
    Open-Detail 1
    Shot $script:dlg '06-detail-folder.png'
    $lv = [Smoke]::GetDlgItem($script:dlg, 2303)
    [Smoke]::Click($lv, 30, 12)
    $script:win = [IntPtr]::Zero
    $opened = Wait-Soft {
        $script:win = [IntPtr]::Zero
        foreach ($w in [Smoke]::WindowsOfClass('CabinetWClass')) {
            if ($script:before -notcontains $w) { $script:win = $w }
        }
        ($script:win -ne [IntPtr]::Zero)
    } 'an Explorer window' 20
    Check $opened 'clicking a folder link opens the folder in Explorer'
    if ($script:win -ne [IntPtr]::Zero) {
        [Smoke]::PostMessage($script:win, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
    }
    [Smoke]::PostMessage($script:dlg, 0x0111, [IntPtr]2, [IntPtr]::Zero) | Out-Null
    Wait-Until { -not [Smoke]::IsWindow($script:dlg) } 'detail dialog to close' 5
    Shot $script:main '07-after-details.png'

    # ------------------------------------------------------------ 6. delete
    Write-Host '--- 6. delete item 4 (Delete key + confirmation) ---'
    Select-Item 4
    [Smoke]::Key([Smoke]::ListWnd, 0x2E)
    Wait-Dialog 'delete confirmation'
    Shot $script:dlg '08-confirm-delete.png'
    [Smoke]::PostMessage($script:dlg, 0x0111, [IntPtr]6, [IntPtr]::Zero) | Out-Null
    Wait-Until { -not [Smoke]::IsWindow($script:dlg) } 'confirmation to close' 5
    $n = [Smoke]::ItemCount()
    Check ($n -eq 4) "4 tasks after the delete (found $n)"
    Check-NoData $longName 'the deleted task'
    Shot $script:main '09-after-delete.png'

    # ------------------------------------------------------------ 7. tray
    Write-Host '--- 7. closing the window hides it to the tray ---'
    [Smoke]::PostMessage($script:main, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
    Wait-Until { -not [Smoke]::IsWindowVisible($script:main) } 'main window to hide' 5
    Check (-not $script:proc.HasExited) 'the process is still running after the window is closed'
    Start-Sleep -Milliseconds 500
    Report-Memory 'while hidden in the tray'
    try { [Smoke]::DesktopShot((Join-Path $ShotDir '10-hidden-desktop.png')) | Out-Null } catch { }

    # ------------------------------------------------------------ 8. second launch
    Write-Host '--- 8. a second launch shows the existing window ---'
    $second = Start-Process -FilePath $Exe -PassThru
    Wait-Until { $second.HasExited } 'second instance to exit' 15
    Check ($second.ExitCode -eq 0) "second instance exits cleanly (code $($second.ExitCode))"
    Wait-Until { [Smoke]::IsWindowVisible($script:main) } 'main window to reappear' 5
    Check (-not $script:proc.HasExited) 'the first instance is still the one running'
    Shot $script:main '11-reshown.png'

    # ------------------------------------------------------------ 9. exit + restart
    Write-Host '--- 9. --exit, then restart ---'
    $exited = Request-Exit
    if ($exited) { Check ($script:proc.ExitCode -eq 0) "clean exit (code $($script:proc.ExitCode))" }
    # "<!-- " + U+7A97 U+53E3 + ":"
    Check-Data (('<!-- ' + [char]0x7A97 + [char]0x53E3 + ':')) 'the window placement line'

    Start-App
    $n = [Smoke]::ItemCount()
    Check ($n -eq 4) "4 tasks after the restart (found $n)"
    Check ([Smoke]::CheckState(2) -eq 2) 'the checked state survived the restart'
    Shot $script:main '12-restarted.png'
    [void](Request-Exit)
}
finally {
    Stop-App
    Get-Process -Name notepad -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    if ($linkRoot -and (Test-Path $linkRoot)) { Remove-Item -Recurse -Force $linkRoot -ErrorAction SilentlyContinue }
    if (Test-Path $DataFile) { Copy-Item $DataFile (Join-Path $ShotDir 'todo.md') -Force }
    if (Test-Path $LogFile) { Write-Host '--- simpletodo.log ---'; Get-Content $LogFile | ForEach-Object { Write-Host $_ } }
}

if ($script:checks -gt 0) {
    Write-Host "RESULT: $($script:checks) check(s) FAILED"
    exit 1
}
Write-Host 'RESULT: ALL CHECKS PASSED'
exit 0
