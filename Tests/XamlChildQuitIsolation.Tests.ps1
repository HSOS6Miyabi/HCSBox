param(
    [string]$OutputDirectory = (Join-Path $env:TEMP ('NanaBox-XamlChildQuit-' + [guid]::NewGuid().ToString('N'))),
    [string]$Compiler
)
$ErrorActionPreference = 'Stop'
$sourcePath = Join-Path $PSScriptRoot '..\NanaBox\Utils.cpp'
$source = [IO.File]::ReadAllText((Resolve-Path $sourcePath))
$start = $source.IndexOf('        case WM_DESTROY:', [StringComparison]::Ordinal)
$end = $source.IndexOf('        case WM_CLOSE:', $start, [StringComparison]::Ordinal)
if ($start -lt 0 -or $end -lt 0) { throw 'Could not extract the production WM_DESTROY subclass case.' }
$productionCase = $source.Substring($start, $end - $start).TrimEnd()
$harness = @'
#include <algorithm>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <cwchar>
#include <string_view>
#include <vector>
using HWND = void*; using UINT = unsigned; using WPARAM = std::uintptr_t;
using LPARAM = std::intptr_t; using UINT_PTR = std::uintptr_t; using DWORD = unsigned long;
using DWORD_PTR = std::uintptr_t; using LRESULT = std::intptr_t; using BOOL = int; using WCHAR = wchar_t;
struct MSG { HWND hwnd{}; UINT message{}; WPARAM wParam{}; LPARAM lParam{}; };
constexpr UINT WM_DESTROY=2, WM_QUIT=0x12; constexpr UINT PM_REMOVE=1;
constexpr UINT_PTR GW_OWNER=4;
#define ARRAYSIZE(a) (sizeof(a)/sizeof((a)[0]))
static HWND current=reinterpret_cast<HWND>(1), owner=reinterpret_cast<HWND>(2); static DWORD threadId=10, ownerThread=10;
static bool ownerLive=true, ownerIsMile=true, destroyOwnerInDef=false; static int standaloneQuit=37;
static std::vector<int> quits;
HWND GetWindow(HWND, UINT) { return owner; }
DWORD GetWindowThreadProcessId(HWND h, DWORD*) { return h==owner ? ownerThread : threadId; }
DWORD GetCurrentThreadId() { return threadId; }
int GetClassNameW(HWND h, WCHAR* text, int count) {
    std::wstring_view value = (h==owner && ownerIsMile) ? L"Mile.Xaml.ContentWindow" : L"Other";
    if (count <= static_cast<int>(value.size())) return 0;
    std::wmemcpy(text,value.data(),value.size()); text[value.size()]=0; return static_cast<int>(value.size());
}
BOOL PeekMessageW(MSG* msg, HWND, UINT min, UINT max, UINT remove) {
    if (min!=WM_QUIT || max!=WM_QUIT || quits.empty()) return 0;
    msg->message=WM_QUIT; msg->wParam=static_cast<WPARAM>(quits.front());
    if (remove==PM_REMOVE) quits.erase(quits.begin());
    return 1;
}
void PostQuitMessage(int code) { quits.push_back(code); }
BOOL IsWindow(HWND h) { return h==owner && ownerLive; }
LRESULT DefSubclassProc(HWND, UINT, WPARAM, LPARAM) {
    if (destroyOwnerInDef) { ownerLive=false; PostQuitMessage(91); }
    else PostQuitMessage(standaloneQuit);
    return 123;
}
static LRESULT ProductionSubclass(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam,
    UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
    (void)uIdSubclass; (void)dwRefData;
    switch(uMsg) {
'@
$harness += "`n$productionCase`n"
$harness += @'
    default: break;
    }
    return DefSubclassProc(hWnd,uMsg,wParam,lParam);
}
static void Reset() { owner=reinterpret_cast<HWND>(2); ownerLive=true; ownerIsMile=true; ownerThread=10; threadId=10; destroyOwnerInDef=false; standaloneQuit=37; quits.clear(); }
int main() {
    Reset(); ProductionSubclass(current,WM_DESTROY,0,0,0,0); assert(quits.empty());
    Reset(); quits.push_back(42); ProductionSubclass(current,WM_DESTROY,0,0,0,0); assert(quits.size()==1 && quits[0]==42);
    Reset(); destroyOwnerInDef=true; ProductionSubclass(current,WM_DESTROY,0,0,0,0); assert(quits.size()==1 && quits[0]==91);
    Reset(); ownerThread=11; ProductionSubclass(current,WM_DESTROY,0,0,0,0); assert(quits.size()==1 && quits[0]==standaloneQuit);
    Reset(); ownerIsMile=false; ProductionSubclass(current,WM_DESTROY,0,0,0,0); assert(quits.size()==1 && quits[0]==standaloneQuit);
    Reset(); owner=nullptr; ProductionSubclass(current,WM_DESTROY,0,0,0,0); assert(quits.size()==1 && quits[0]==standaloneQuit);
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
    if (-not $selectedCompiler) {
        $gxx = Get-Command g++ -ErrorAction SilentlyContinue
        if ($gxx) { $selectedCompiler = $gxx.Source }
    }
}
if (-not $selectedCompiler) { throw 'No MSVC C++ toolchain or g++ was found.' }

if ($vsvars) {
    $batch = Join-Path $OutputDirectory 'compile-msvc.cmd'
    $batchText = @"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /EHsc /std:c++17 /W4 /WX /Fo:"$OutputDirectory\XamlChildQuitIsolation.obj" /Fe:"$exe" "$cpp"
exit /b %errorlevel%
"@
    [IO.File]::WriteAllText($batch,$batchText,[Text.Encoding]::ASCII)
    $start = New-Object Diagnostics.ProcessStartInfo
    $start.FileName = $env:ComSpec
    $start.Arguments = '/d /c call "' + $batch + '"'
    $start.UseShellExecute = $false
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $process = [Diagnostics.Process]::Start($start)
    $stdout = $process.StandardOutput.ReadToEndAsync()
    $stderr = $process.StandardError.ReadToEndAsync()
    $process.WaitForExit()
    [IO.File]::WriteAllText($compileLog,($stdout.GetAwaiter().GetResult() + $stderr.GetAwaiter().GetResult()),[Text.UTF8Encoding]::new($false))
    $compileExit = $process.ExitCode
    $process.Dispose()
} else {
    & $selectedCompiler -std=c++17 -Wall -Wextra -Werror $cpp -o $exe *> $compileLog
    $compileExit = $LASTEXITCODE
}
if ($compileExit -ne 0 -or -not (Test-Path -LiteralPath $exe)) {
    $details = if (Test-Path -LiteralPath $compileLog) { [IO.File]::ReadAllText($compileLog) } else { 'No compiler log was produced.' }
    throw "C++ fixture compilation failed ($compileExit); retained log: $compileLog`n$details"
}
& $exe
if ($LASTEXITCODE -ne 0) { throw "C++ fixture assertions failed ($LASTEXITCODE); retained executable: $exe" }
Write-Output 'PASS 6 production WM_DESTROY cases: live owner, prior quit, reentrant owner destruction, cross-thread, non-Mile owner and standalone.'
Write-Output "Retained fixture artifacts: $OutputDirectory"
