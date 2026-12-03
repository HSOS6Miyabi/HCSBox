# Focused checkpoint UIA diagnostics. No desktop input or app operations.
if (-not ('NanaBoxCheckpointLookupProbe' -as [type])) {
Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
public static class NanaBoxCheckpointLookupProbe {
    private delegate bool Callback(IntPtr h,IntPtr unused);
    [DllImport("user32.dll")] private static extern bool EnumWindows(Callback callback,IntPtr unused);
    [DllImport("user32.dll")] private static extern bool EnumChildWindows(IntPtr h,Callback callback,IntPtr unused);
    [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr h,out uint pid);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] private static extern int GetClassNameW(IntPtr h,StringBuilder text,int count);
    [DllImport("user32.dll",SetLastError=true)] private static extern IntPtr SendMessageTimeoutW(IntPtr h,uint message,UIntPtr wparam,IntPtr lparam,uint flags,uint timeout,out UIntPtr result);
    // A provider call can outlive a PowerShell wall-clock loop. Run each
    // lookup on a background MTA with a real caller wait limit. On timeout the
    // focused runner unwinds/cleans its own app; no Thread.Abort is used.
    private static T Query<T>(Func<T> query) {
        T value=default(T);Exception error=null;
        var worker=new Thread(delegate(){try{value=query();}catch(System.Reflection.TargetInvocationException e){error=e.InnerException??e;}catch(Exception e){error=e;}});
        worker.IsBackground=true;worker.SetApartmentState(ApartmentState.MTA);worker.Start();
        if(!worker.Join(8000))throw new TimeoutException("App-scoped checkpoint UIA lookup exceeded 8 seconds; inspect native responsiveness and UIA begin/end logs.");
        if(error!=null)throw error;return value;
    }
    // Keep the native probe assembly independent of a particular UIAutomation
    // assembly version. These are the same public .NET FindFirst/FindAll calls
    // used by the runner, dispatched on the bounded MTA worker.
    public static object FindFirst(object root,object scope,object condition) {
        return Query(delegate(){return root.GetType().GetMethod("FindFirst").Invoke(root,new object[]{scope,condition});});
    }
    public static object FindAll(object root,object scope,object condition) {
        return Query(delegate(){return root.GetType().GetMethod("FindAll").Invoke(root,new object[]{scope,condition});});
    }
    [DllImport("kernel32.dll",SetLastError=true)] private static extern IntPtr OpenProcess(uint access,bool inherit,int pid);
    [DllImport("kernel32.dll")] private static extern bool CloseHandle(IntPtr handle);
    [DllImport("kernel32.dll",SetLastError=true)] private static extern bool GetProcessTimes(IntPtr process,out long created,out long exited,out long kernel,out long user);
    private static void CheckIdentity(int pid,long expectedCreation) {
        IntPtr handle=OpenProcess(0x1000,false,pid);
        if(handle==IntPtr.Zero)throw new InvalidOperationException("Checkpoint process identity is unavailable.");
        try {
            long created,exited,kernel,user;
            if(!GetProcessTimes(handle,out created,out exited,out kernel,out user)||created!=expectedCreation||exited!=0)
                throw new InvalidOperationException("Checkpoint process exited or its PID was reused.");
        } finally { CloseHandle(handle); }
    }
    private static bool Owned(IntPtr hwnd,int pid) {
        uint owner;return GetWindowThreadProcessId(hwnd,out owner)!=0&&owner==(uint)pid;
    }
    public static IntPtr[] OwnWindows(int pid,long expectedCreation) {
        CheckIdentity(pid,expectedCreation);
        var windows=new List<IntPtr>();var seen=new HashSet<IntPtr>();
        EnumWindows(delegate(IntPtr top,IntPtr ignored){
            if(!Owned(top,pid))return true;
            if(seen.Add(top))windows.Add(top);
            // XAML CoreWindow/Island roots can be child HWNDs of our frame.
            // Native enumeration only: no desktop UIA provider is contacted.
            EnumChildWindows(top,delegate(IntPtr child,IntPtr unused){
                if(Owned(child,pid)&&seen.Add(child))windows.Add(child);return true;
            },IntPtr.Zero);return true;
        },IntPtr.Zero);
        CheckIdentity(pid,expectedCreation);
        if(windows.Count>48)throw new InvalidOperationException("Unexpected checkpoint app HWND count.");
        return windows.ToArray();
    }
    public static object FromOwnHandle(Type automationElementType,IntPtr hwnd,int pid,long expectedCreation) {
        CheckIdentity(pid,expectedCreation);
        if(!Owned(hwnd,pid))return null;
        return Query(delegate(){
            CheckIdentity(pid,expectedCreation);
            if(!Owned(hwnd,pid))return null;
            var element=automationElementType.GetMethod("FromHandle",new Type[]{typeof(IntPtr)}).Invoke(null,new object[]{hwnd});
            CheckIdentity(pid,expectedCreation);
            if(!Owned(hwnd,pid))return null;
            // Read provider properties within the same bounded worker as FromHandle.
            if(element!=null) {
                var current=element.GetType().GetProperty("Current").GetValue(element,null);
                if((int)current.GetType().GetProperty("ProcessId").GetValue(current,null)!=pid)
                    throw new InvalidOperationException("Checkpoint HWND UIA provider belongs to another process.");
            }
            return element;
        });
    }
    private static volatile bool Stopping;
    private static Thread Worker;
    public static string Probe(IntPtr h,int expectedPid) {
        uint pid;uint tid=GetWindowThreadProcessId(h,out pid);
        if(pid!=(uint)expectedPid||tid==0)return "not-owned-or-gone";
        var cls=new StringBuilder(256);GetClassNameW(h,cls,cls.Capacity);
        UIntPtr result;var response=SendMessageTimeoutW(h,0,UIntPtr.Zero,IntPtr.Zero,0x22,100,out result);
        int error=response==IntPtr.Zero?Marshal.GetLastWin32Error():0;
        return String.Format("HWND=0x{0:X};PID={1};TID={2};Class={3};WM_NULL={4};LastError={5}",h.ToInt64(),pid,tid,cls,response!=IntPtr.Zero?"returned":"timeout-or-error",error);
    }
    public static void Start(int pid,string path) {
        if(Worker!=null)return;Stopping=false;
        Worker=new Thread(delegate(){
            while(!Stopping) {
                try {
                    var windows=new List<IntPtr>();var seen=new HashSet<IntPtr>();
                    EnumWindows(delegate(IntPtr top,IntPtr ignored){
                        uint owner;GetWindowThreadProcessId(top,out owner);if(owner!=(uint)pid)return true;
                        if(windows.Count<48&&seen.Add(top))windows.Add(top);
                        EnumChildWindows(top,delegate(IntPtr child,IntPtr unused){
                            uint childPid;GetWindowThreadProcessId(child,out childPid);
                            if(childPid==(uint)pid&&windows.Count<48&&seen.Add(child))windows.Add(child);return true;
                        },IntPtr.Zero);return true;
                    },IntPtr.Zero);
                    foreach(var window in windows) {
                        if(Stopping)break;
                        File.AppendAllText(path,DateTime.UtcNow.ToString("o")+"\t"+Probe(window,pid)+Environment.NewLine,new UTF8Encoding(false));
                    }
                } catch(Exception e) {
                    try { File.AppendAllText(path,DateTime.UtcNow.ToString("o")+"\tprobe-error="+e.GetType().Name+Environment.NewLine); } catch {}
                }
                for(int i=0;i<10&&!Stopping;i++)Thread.Sleep(50);
            }
        });Worker.IsBackground=true;Worker.Name="Checkpoint message responsiveness probe";Worker.Start();
    }
    public static void Stop() { Stopping=true;if(Worker!=null){Worker.Join(1000);Worker=null;} }
}
'@
}
function Start-CheckpointLookupProbe([int]$TargetProcessId,[string]$Directory) {
    [NanaBoxCheckpointLookupProbe]::Start($TargetProcessId,(Join-Path $Directory 'checkpoint-native-responsiveness.log'))
}
function Write-CheckpointLookupTrace([string]$Stage,[string]$Target,[IntPtr]$Handle=[IntPtr]::Zero,[string]$Detail='') {
    $row=[ordered]@{utc=[DateTime]::UtcNow.ToString('o');stage=$Stage;target=$Target;processId=$process.Id;hwnd=[long]$Handle;detail=$Detail}
    [IO.File]::AppendAllText((Join-Path $OutputDirectory 'checkpoint-uia-lookup.jsonl'),(($row|ConvertTo-Json -Compress)+[Environment]::NewLine),[Text.UTF8Encoding]::new($false))
}
function Get-CheckpointAppUiRoots {
    # Discover only our native HWNDs, then contact each known provider directly.
    # Never ask the desktop UIA provider to enumerate even immediate children.
    $creation=$process.StartTime.ToUniversalTime().ToFileTimeUtc()
    Write-CheckpointLookupTrace 'begin' 'same-pid-native-hwnds'
    $handles=@([NanaBoxCheckpointLookupProbe]::OwnWindows($process.Id,$creation))
    Write-CheckpointLookupTrace 'end' 'same-pid-native-hwnds' -Detail ("handles="+$handles.Count)
    $roots=New-Object 'System.Collections.Generic.List[System.Windows.Automation.AutomationElement]'
    foreach($handle in $handles) {
        Write-CheckpointLookupTrace 'begin' 'own-hwnd-from-handle' -Handle $handle
        try {
            $element=[NanaBoxCheckpointLookupProbe]::FromOwnHandle([System.Windows.Automation.AutomationElement],$handle,$process.Id,$creation)
            Write-CheckpointLookupTrace 'end' 'own-hwnd-from-handle' -Handle $handle -Detail ("found="+($null -ne $element))
            if($null -ne $element){$roots.Add($element)}
        } catch [System.Windows.Automation.ElementNotAvailableException] {
            Write-CheckpointLookupTrace 'stale-root' 'own-hwnd-from-handle' -Handle $handle
        }
    }
    return $roots
}
