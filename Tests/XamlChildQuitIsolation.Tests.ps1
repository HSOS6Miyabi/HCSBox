param(
    [string]$OutputDirectory = (Join-Path $env:TEMP ('NanaBox-XamlChildQuit-' + [guid]::NewGuid().ToString('N'))),
    [string]$Compiler
)
$ErrorActionPreference = 'Stop'
$sourceRoot = Join-Path $PSScriptRoot '..\NanaBox'
$utils = [IO.File]::ReadAllText((Join-Path $sourceRoot 'Utils.cpp'))
$policyPath = Join-Path $sourceRoot 'XamlQuitPolicy.h'
$policy = [IO.File]::ReadAllText($policyPath)
$policy = $policy -replace '(?m)^\s*#include\s*<Windows\.h>\s*\r?\n',''
$start = $utils.IndexOf('        case WM_DESTROY:',[StringComparison]::Ordinal)
$end = $utils.IndexOf('        case WM_CLOSE:', $start,[StringComparison]::Ordinal)
if ($start -lt 0 -or $end -lt 0) { throw 'Could not extract the production XAML WM_DESTROY subclass case.' }
$productionCase = $utils.Substring($start,$end-$start).TrimEnd()
$wrapper = [IO.File]::ReadAllText((Join-Path $sourceRoot 'MileXamlWithQuitPolicy.cpp'))
if (-not $wrapper.Contains('#define PostQuitMessage NanaBoxMileXamlPostQuitMessage') -or
    -not $wrapper.Contains('#include <Mile.Xaml.cpp>')) { throw 'Vendor quit wrapper no longer redirects the pinned Mile.Xaml.cpp source.' }

$harness = @'
#include <algorithm>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <cwchar>
#include <mutex>
#include <string_view>
#include <thread>
#include <vector>
using HWND=void*; using UINT=unsigned; using WPARAM=std::uintptr_t; using LPARAM=std::intptr_t;
using UINT_PTR=std::uintptr_t; using DWORD_PTR=std::uintptr_t; using DWORD=unsigned long; using LRESULT=std::intptr_t; using WCHAR=wchar_t;
#define WINAPI
#define ARRAYSIZE(a) (sizeof(a)/sizeof((a)[0]))
constexpr UINT WM_DESTROY=2, WM_CLOSE=0x10; constexpr UINT_PTR GW_OWNER=4;
static std::mutex quitLock; static std::vector<int> quits;
void PostQuitMessage(int code);
'@
$harness += "`n$policy`n"
$harness += @'
void PostQuitMessage(int code){std::lock_guard<std::mutex> guard(quitLock);quits.push_back(code);}
static HWND const Child=reinterpret_cast<HWND>(1), OwnerWindow=reinterpret_cast<HWND>(2), Other=reinterpret_cast<HWND>(3);
static DWORD threadId=10, ownerThread=10; static bool ownerLive=true, ownerIsMile=true, nestRootDestroy=false;
HWND GetWindow(HWND window,UINT){return window==Child?OwnerWindow:nullptr;}
DWORD GetWindowThreadProcessId(HWND window,DWORD*){return window==OwnerWindow?ownerThread:threadId;}
DWORD GetCurrentThreadId(){return threadId;}
int GetClassNameW(HWND window,WCHAR* text,int count){std::wstring_view value=(window==OwnerWindow&&ownerIsMile)?L"Mile.Xaml.ContentWindow":L"Other";if(count<=static_cast<int>(value.size()))return 0;std::wmemcpy(text,value.data(),value.size());text[value.size()]=0;return static_cast<int>(value.size());}
static LRESULT ProductionSubclass(HWND,UINT,WPARAM,LPARAM,UINT_PTR,DWORD_PTR);
LRESULT DefSubclassProc(HWND window,UINT,WPARAM,LPARAM){
    if(window==Child&&nestRootDestroy){nestRootDestroy=false;ownerLive=false;ProductionSubclass(OwnerWindow,WM_DESTROY,0,0,0,0);}
    // This is the exact wrapper called by the patched vendor source macro.
    NanaBoxMileXamlPostQuitMessage(0);
    return 123;
}
static LRESULT ProductionSubclass(HWND hWnd,UINT uMsg,WPARAM wParam,LPARAM lParam,UINT_PTR uIdSubclass,DWORD_PTR dwRefData){
    (void)uIdSubclass;(void)dwRefData;
    switch(uMsg){
'@
$harness += "`n$productionCase`n"
$harness += @'
    default:break;
    }
    return DefSubclassProc(hWnd,uMsg,wParam,lParam);
}
static std::vector<int> Snapshot(){std::lock_guard<std::mutex> guard(quitLock);return quits;}
static void Reset(){std::lock_guard<std::mutex> guard(quitLock);quits.clear();threadId=10;ownerThread=10;ownerLive=true;ownerIsMile=true;nestRootDestroy=false;}
int main(){
    // 1. Live same-thread Mile owner: vendor's child WM_DESTROY zero is suppressed.
    Reset();ProductionSubclass(Child,WM_DESTROY,0,0,0,0);assert(Snapshot().empty());
    // 2. A previously queued nonzero exit code is left untouched.
    Reset();PostQuitMessage(42);ProductionSubclass(Child,WM_DESTROY,0,0,0,0);assert((Snapshot()==std::vector<int>{42}));
    // 3. Reentrant root destruction enters a false inner scope and emits its real quit.
    Reset();nestRootDestroy=true;ProductionSubclass(Child,WM_DESTROY,0,0,0,0);assert((Snapshot()==std::vector<int>{0}));
    // 4. A direct OS quit call inside the child scope is not routed through the vendor wrapper.
    Reset();{NanaBox::ScopedMileXamlQuitPolicy scope(true);PostQuitMessage(0);}assert((Snapshot()==std::vector<int>{0}));
    // 5. Thread-local policy does not suppress a vendor quit on another thread.
    Reset();{NanaBox::ScopedMileXamlQuitPolicy scope(true);std::thread other([]{NanaBoxMileXamlPostQuitMessage(0);});other.join();}assert((Snapshot()==std::vector<int>{0}));
    // 6. A different-thread owner retains the old, unsuppressed behavior.
    Reset();ownerThread=11;ProductionSubclass(Child,WM_DESTROY,0,0,0,0);assert((Snapshot()==std::vector<int>{0}));
    // 7. Non-Mile owner retains the old behavior.
    Reset();ownerIsMile=false;ProductionSubclass(Child,WM_DESTROY,0,0,0,0);assert((Snapshot()==std::vector<int>{0}));
    // 8. No owner (standalone window) retains the old behavior.
    Reset();ProductionSubclass(Other,WM_DESTROY,0,0,0,0);assert((Snapshot()==std::vector<int>{0}));
}
'@

if (-not [IO.Path]::IsPathRooted($OutputDirectory)) { throw 'OutputDirectory must be an absolute external path.' }
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$cpp = Join-Path $OutputDirectory 'XamlChildQuitIsolation.cpp'
$exe = Join-Path $OutputDirectory 'XamlChildQuitIsolation.exe'
$compileLog = Join-Path $OutputDirectory 'compile.log'
[IO.File]::WriteAllText($cpp,$harness,[Text.UTF8Encoding]::new($false))

$selectedCompiler = $Compiler
$vsvars = $null
if (-not $selectedCompiler) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        $vsInstall = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($LASTEXITCODE -eq 0 -and $vsInstall) {
            $candidate = Join-Path $vsInstall 'VC\Auxiliary\Build\vcvars64.bat'
            if (Test-Path -LiteralPath $candidate) { $vsvars = $candidate; $selectedCompiler = 'cl' }
        }
    }
    if (-not $selectedCompiler) { $gxx=Get-Command g++ -ErrorAction SilentlyContinue; if($gxx){$selectedCompiler=$gxx.Source} }
}
if (-not $selectedCompiler) { throw 'No MSVC C++ toolchain or g++ was found.' }
if ($vsvars) {
    $batch=Join-Path $OutputDirectory 'compile-msvc.cmd';$obj=Join-Path $OutputDirectory 'XamlChildQuitIsolation.obj'
    $text=@"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b 1
cl /nologo /EHsc /std:c++17 /W4 /WX /Fo:"$obj" /Fe:"$exe" "$cpp"
exit /b %errorlevel%
"@
    [IO.File]::WriteAllText($batch,$text,[Text.Encoding]::ASCII)
    $si=[Diagnostics.ProcessStartInfo]::new();$si.FileName=$env:ComSpec;$si.Arguments='/d /c call "'+$batch+'"';$si.UseShellExecute=$false;$si.RedirectStandardOutput=$true;$si.RedirectStandardError=$true
    $p=[Diagnostics.Process]::Start($si);$stdout=$p.StandardOutput.ReadToEndAsync();$stderr=$p.StandardError.ReadToEndAsync();$p.WaitForExit()
    [IO.File]::WriteAllText($compileLog,$stdout.GetAwaiter().GetResult()+$stderr.GetAwaiter().GetResult(),[Text.UTF8Encoding]::new($false));$compileExit=$p.ExitCode;$p.Dispose()
} else { & $selectedCompiler -std=c++17 -Wall -Wextra -Werror $cpp -o $exe *> $compileLog;$compileExit=$LASTEXITCODE }
if($compileExit -ne 0 -or -not(Test-Path -LiteralPath $exe)){throw "C++ fixture compilation failed ($compileExit); retained log: $compileLog`n$([IO.File]::ReadAllText($compileLog))"}
& $exe
if($LASTEXITCODE -ne 0){throw "Fixture assertions failed ($LASTEXITCODE); retained executable: $exe"}
Write-Output 'PASS 8 production policy cases: child zero suppressed, prior code preserved, reentrant root quit, direct zero retained, thread isolation, cross-thread owner, non-Mile owner and standalone.'
Write-Output "Retained fixture artifacts: $OutputDirectory"
