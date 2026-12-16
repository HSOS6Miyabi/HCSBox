"""Source wiring for classic presentation, configuration fences and reconnects."""
from pathlib import Path
from xml.etree import ElementTree as ET

base = Path(__file__).resolve().parents[1]
window = (base / "NanaBox/MainWindow.cpp").read_text(encoding="utf-8-sig")
toolbar = (base / "NanaBox/MainWindowControl.cpp").read_text(encoding="utf-8-sig")

def section(start, end):
    return window.split(start, 1)[1].split(end, 1)[0]

classic = section("void NanaBox::MainWindow::SyncClassicResolution()", "LRESULT NanaBox::MainWindow::OnDisplayModeChanged")
assert classic.index("!ResolutionAllowed") < classic.index("Probe.Begin(") < classic.index("Client->UpdateSessionDisplaySettings(")
assert classic.index("Connected() != 1") < classic.index("Probe.Begin(")
assert classic.index("!this->m_Configuration.VideoMonitor.EnableContentResizing") < classic.index("Client->UpdateSessionDisplaySettings(")
assert "this->m_DisplayResolution = " not in classic
mode = section("LRESULT NanaBox::MainWindow::OnDisplayModeChanged", "LRESULT NanaBox::MainWindow::OnDisplayZoomChanged")
assert mode.index("PresentedEpoch !=") < mode.index("m_ClassicResolutionProbe.Select(")
assert "WM_APP + 0x44, Mode, this->m_DisplayConnectionEpoch" in toolbar
assert "WM_APP + 0x44, 2, this->m_DisplayConnectionEpoch" in toolbar
assert "Classic && ResolutionAllowed && Mode == 2" in toolbar

connect = section("void NanaBox::MainWindow::RdpClientConnect()", "NanaBox::RdpNamedPipeCallbacks::RdpNamedPipeCallbacks")
assert connect.index("ResetConnection()") < connect.index("FirstClassicFramebuffer(") < connect.index("SendMessageW(WM_SIZE)") < connect.index("StartConnect(")
assert "m_DisplayScrollX = this->m_DisplayScrollY = 0" in connect
readback = section("void NanaBox::MainWindow::RdpClientOnRemoteDesktopSizeChange(", "void NanaBox::MainWindow::SetConsoleState(")
assert readback.index("ValidConsoleFramebuffer(") < readback.index("Probe.Observe(") < readback.index("LayoutDisplayViewport()")
login = section("void NanaBox::MainWindow::RdpClientOnLoginComplete()", "void NanaBox::MainWindow::RdpClientOnDisconnected(")
assert "Login(::GetTickCount64())" in login and "Select(" not in login
layout = section("void NanaBox::MainWindow::LayoutDisplayViewport()", "LRESULT CALLBACK NanaBox::MainWindow::DisplayViewportSubclass")
assert "FitClassicFramebuffer(" in layout and "EffectiveConsoleZoom(" in layout
assert "UpdateSessionDisplaySettings" not in layout
initialize = section("void NanaBox::MainWindow::RdpClientInitialize()", "void NanaBox::MainWindow::RdpClientUninitialize()")
assert "m_DisplayZoom =" not in initialize
enhanced = section("if (nIDEvent == NanaBox::MainWindowTimerEvents::SyncDisplaySettings)", "void NanaBox::MainWindow::InitializeDisplayZoom")
assert "!this->m_Configuration.VideoMonitor.EnableContentResizing" in enhanced
assert "RdpClientMode::EnhancedVideoSyncedSession" in enhanced

for language in ("en", "zh-Hans"):
    root = base / "NanaBox/Strings" / language
    display = ET.parse(root / "MainWindow.resw")
    for key in ("AutoResolutionUnsupported", "AutoResolutionNeedsOptIn"):
        assert len(display.findall(f"./data[@name='{key}']/value")) == 1
    settings = ET.parse(root / "VirtualMachineSettingsPage.resw")
    assert len(settings.findall("./data[@name='ContentResizing.Content']/value")) == 1
print("Classic display and enhanced-session separation source checks passed")
