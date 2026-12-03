// Fixed, app-owned mock UI sequence support. No input injection or native operations.
#pragma once
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Automation.Peers.h>
#include <winrt/Windows.UI.Xaml.Automation.Provider.h>
#include <Mile.Json.h>
#include <functional>
#include <chrono>

namespace NanaBox
{
    struct CheckpointVisualSequence
    {
        std::function<void(std::wstring const&,winrt::hstring const&)> Report;
        std::wstring Run=std::to_wstring(::GetCurrentProcessId())+L"-"+std::to_wstring(::GetTickCount64());
        void Emit(wchar_t const* Phase,nlohmann::json State)
        {
            State["Phase"]=winrt::to_string(Phase);State["Run"]=winrt::to_string(Run);
            State["ProcessId"]=::GetCurrentProcessId();State["Synthetic"]=true;State["NativeCallMade"]=false;
            Report(L"CheckpointVisual-"+Run+L"-"+Phase,winrt::to_hstring(State.dump(2)));
        }
        winrt::Windows::Foundation::IAsyncAction Pause(wchar_t const* Phase,std::function<nlohmann::json()> Snapshot)
        {
            auto Ui=winrt::apartment_context();
            // Let real XAML layout/rendering finish before asking for capture.
            co_await winrt::resume_after(std::chrono::milliseconds(350));co_await Ui;
            auto Name=L"Local\\NanaBox.CheckpointVisual."+Run+L"."+Phase;
            winrt::handle Continue{::CreateEventW(nullptr,TRUE,FALSE,Name.c_str())};
            winrt::check_pointer(Continue.get());
            auto State=Snapshot();
            State["ContinueEvent"]=winrt::to_string(Name);State["CaptureRequired"]=true;
            Emit(Phase,std::move(State));
            bool Signaled=co_await winrt::resume_on_signal(Continue.get(),std::chrono::seconds(60));
            co_await Ui;
            if(!Signaled)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT),L"Checkpoint visual capture acknowledgement timed out.");
        }
        static void InvokeCancel(winrt::Windows::UI::Xaml::Controls::Button const& Cancel)
        {
            namespace Peers=winrt::Windows::UI::Xaml::Automation::Peers;
            Peers::ButtonAutomationPeer Peer(Cancel);
            Peer.GetPattern(Peers::PatternInterface::Invoke).as<winrt::Windows::UI::Xaml::Automation::Provider::IInvokeProvider>().Invoke();
        }
    };
}
