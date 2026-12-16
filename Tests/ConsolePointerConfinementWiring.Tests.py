"""Check the Win32 console hooks without clipping the workstation cursor."""
from pathlib import Path

root = Path(__file__).resolve().parents[1] / "NanaBox"
src = (root / "MainWindow.cpp").read_text(encoding="utf-8-sig")
hdr = (root / "MainWindow.h").read_text(encoding="utf-8-sig")

def section(start, end):
    return src.split(start, 1)[1].split(end, 1)[0]

layout = section("void NanaBox::MainWindow::LayoutDisplayViewport()", "LRESULT CALLBACK NanaBox::MainWindow::DisplayViewportSubclass")
assert layout.index("m_RdpClientWindow.SetWindowPos(") < layout.index("RefreshConsolePointerClip()")
assert "MESSAGE_HANDLER(WM_MOVE, OnConsolePointerMessage)" in hdr
assert "MESSAGE_HANDLER(WM_CANCELMODE, OnConsolePointerMessage)" in hdr
move = section("LRESULT NanaBox::MainWindow::OnConsolePointerMessage(", "void NanaBox::MainWindow::RdpClientOnFocusReleased(")
assert "WM_MOVE) this->RefreshConsolePointerClip()" in move and "Handled = FALSE" in move
acquire = section("void NanaBox::MainWindow::RefreshConsolePointerClip(", "void NanaBox::MainWindow::ReleaseConsolePointerClip()")
assert acquire.index("::GetForegroundWindow()") < acquire.index("ConsolePointer::VisibleClip(") < acquire.index("::ClipCursor(&Area)")
assert "ClientScreenArea(this->m_RdpClientWindow)" in acquire
assert "ClientScreenArea(this->m_DisplayViewport)" in acquire
assert "auto Actual = CurrentPointerClip()" in acquire and "!Lease.Matches(Actual)" in acquire
assert "if (::ClipCursor(&Area)) Lease.Record(*Clip);" in acquire
assert "::MapWindowPoints(Window, nullptr" in src
release = section("void NanaBox::MainWindow::ReleaseConsolePointerClip()", "LRESULT NanaBox::MainWindow::OnConsolePointerMessage")
assert release.index("ReleaseIfOwned(CurrentPointerClip()") < release.index("::ClipCursor(nullptr)")
assert src.count("::ClipCursor(nullptr)") == 1 and src.count("::ClipCursor(&") == 1
activate = section("void NanaBox::MainWindow::OnActivate(", "void NanaBox::MainWindow::OnClose()")
assert activate.index("WA_INACTIVE") < activate.index("ReleaseConsolePointerClip()")
for start, end in (
    ("void NanaBox::MainWindow::OnSize(", "void NanaBox::MainWindow::OnSetFocus("),
    ("void NanaBox::MainWindow::OnDestroy()", "void NanaBox::MainWindow::RefreshConnectedRuntime()"),
    ("void NanaBox::MainWindow::RdpClientOnDisconnected(", "void NanaBox::MainWindow::RdpClientOnRequestGoFullScreen()"),
    ("void NanaBox::MainWindow::RdpClientUninitialize()", "void NanaBox::MainWindow::RdpClientConnect()"),
):
    assert "ReleaseConsolePointerClip()" in section(start, end)
assert "m_MouseCaptureMode" not in src
print("Console pointer confinement wiring checks passed")
