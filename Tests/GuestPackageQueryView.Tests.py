"""Verify the Query presentation statements without launching WinUI."""
import pathlib
import re
import subprocess
import tempfile

source = (pathlib.Path(__file__).resolve().parents[1] / "NanaBox" / "GuestPackageView.h").read_text(
    encoding="utf-8-sig")
label = re.search(r'std::wstring current\((installed\s*\? view->Text\([^\n]+\)\s*:\s*view->Text\([^\n]+\))\);', source)
assert label, "The version label must depend on the guest's installation report"
assert 'installed = result.at("Installed").get<bool>();' in source
assert 'managed = installed && result.at("CanManage").get<bool>();' in source
assert 'view->CanManage = managed && !pending;' in source
assert 'view->MaintenanceHint(installed, reason)' in source
hint = re.search(r'winrt::hstring MaintenanceHint\(([^)]+)\) const\n    \{(.*?)\n    \}', source, re.S)
assert hint, "Cannot locate the production maintenance hint"
codes = r'''
#include <cassert>
#include <string>
struct TextStub {
    bool Chinese = false;
    std::wstring Text(wchar_t const* english, wchar_t const* chinese) const {
        return Chinese ? chinese : english;
    }
    std::wstring MaintenanceHint(''' + hint.group(1) + r''') const {''' + hint.group(2) + r'''
    }
};
std::wstring status(bool installed, bool chinese) {
    TextStub stub{chinese};
    auto view = &stub;
    return ''' + label.group(1) + r''';
}
int main() {
    TextStub en, zh{true};
    assert(en.MaintenanceHint(false, "").find(L"did not report") != std::wstring::npos);
    assert(zh.MaintenanceHint(false, "").find(L"未报告已安装") != std::wstring::npos);
    assert(en.MaintenanceHint(true, "").find(L"manual update") != std::wstring::npos);
    assert(en.MaintenanceHint(true, "PowerShellMissing").find(L"PowerShell 7 x64") != std::wstring::npos);
    assert(status(true, false) == L"Installed version: ");
    assert(status(false, false) == L"Responding version (not reported installed): ");
    assert(status(true, true) == L"已安装版本：");
    assert(status(false, true) == L"响应版本（未报告已安装）：");
}
'''
with tempfile.TemporaryDirectory(prefix="hcsbox-guest-query-") as work:
    work = pathlib.Path(work)
    (work / "fixture.cpp").write_text(codes, encoding="utf-8")
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    "fixture.cpp", "-o", "fixture"], cwd=work, check=True)
    subprocess.run([work / "fixture"], cwd=work, check=True)
print("PASS: Guest Tool Query version label and independent maintenance control")
