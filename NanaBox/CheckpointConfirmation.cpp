#include "pch.h"
#include "CheckpointConfirmation.h"
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Input.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.System.h>
#include <memory>

winrt::Windows::Foundation::IAsyncOperation<bool> NanaBox::ConfirmCheckpointAction(
    winrt::Windows::UI::Xaml::FrameworkElement Anchor,
    winrt::hstring Description, winrt::hstring ActionText, bool Destructive,
    winrt::Windows::UI::Xaml::Controls::Flyout Confirmation)
{
    namespace Xaml = winrt::Windows::UI::Xaml;
    namespace Controls = Xaml::Controls;
    if (!Anchor || !Anchor.IsLoaded() || !Anchor.XamlRoot()) co_return false;
    auto Root = Anchor.XamlRoot();
    if (!Confirmation) Confirmation = Controls::Flyout();
    struct State
    {
        winrt::handle Finished{::CreateEventW(nullptr, TRUE, FALSE, nullptr)};
        bool Approved = false;
        bool OwnerUnloaded = false;
    };
    auto Current = std::make_shared<State>();
    winrt::check_pointer(Current->Finished.get());
    Controls::StackPanel Content;
    Content.Spacing(12);
    Content.MaxWidth(400);
    Controls::TextBlock Title;
    Title.Text(ActionText);
    Title.FontSize(18);
    Title.TextWrapping(Xaml::TextWrapping::Wrap);
    Controls::TextBlock Message;
    Message.Text(Description);
    Message.TextWrapping(Xaml::TextWrapping::Wrap);
    Message.IsTextSelectionEnabled(true);
    Controls::ScrollViewer Scroll;
    Scroll.MaxHeight(260);
    Scroll.HorizontalScrollBarVisibility(Controls::ScrollBarVisibility::Disabled);
    Scroll.VerticalScrollBarVisibility(Controls::ScrollBarVisibility::Auto);
    Scroll.Content(Message);
    Controls::StackPanel Buttons;
    Buttons.Orientation(Controls::Orientation::Horizontal);
    Buttons.HorizontalAlignment(Xaml::HorizontalAlignment::Right);
    Buttons.Spacing(8);
    Controls::Button Cancel, Approve;
    auto Chinese = PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE;
    Cancel.Content(winrt::box_value(Chinese ? L"取消" : L"Cancel"));
    Approve.Content(winrt::box_value(ActionText));
    auto Style = Xaml::Application::Current().Resources().TryLookup(winrt::box_value(
        Destructive ? L"NanaBoxDangerButtonStyle" : L"AccentButtonStyle")).try_as<Xaml::Style>();
    if (Style) Approve.Style(Style);
    Buttons.Children().Append(Cancel);
    Buttons.Children().Append(Approve);
    Content.Children().Append(Title);
    Content.Children().Append(Scroll);
    Content.Children().Append(Buttons);
    Confirmation.Content(Content);
    Confirmation.Placement(Controls::Primitives::FlyoutPlacementMode::Top);
    Xaml::Automation::AutomationProperties::SetAutomationId(Content, L"CheckpointConfirmationFlyout");
    Xaml::Automation::AutomationProperties::SetName(Content, ActionText);
    Xaml::Automation::AutomationProperties::SetHelpText(Content, Description);
    // Handle Enter during tunneling, before a focused button can activate.
    auto Key = Content.PreviewKeyDown(winrt::auto_revoke,
        [](auto const&, Xaml::Input::KeyRoutedEventArgs const& Args)
        { if (Args.Key() == winrt::Windows::System::VirtualKey::Enter) Args.Handled(true); });
    auto WeakFlyout = winrt::make_weak(Confirmation);
    auto CancelClick = Cancel.Click(winrt::auto_revoke,
        [WeakFlyout](auto const&, auto const&) { if (auto Flyout = WeakFlyout.get()) Flyout.Hide(); });
    auto ApproveClick = Approve.Click(winrt::auto_revoke,
        [Current, WeakFlyout](auto const&, auto const&)
        {
            if (!Current->OwnerUnloaded) Current->Approved = true;
            if (auto Flyout = WeakFlyout.get()) Flyout.Hide();
        });
    auto Closed = Confirmation.Closed(winrt::auto_revoke,
        [Current](auto const&, auto const&) { ::SetEvent(Current->Finished.get()); });
    auto Opened = Confirmation.Opened(winrt::auto_revoke,
        [Cancel](auto const&, auto const&) { Cancel.Focus(Xaml::FocusState::Programmatic); });
    auto Unloaded = Anchor.Unloaded(winrt::auto_revoke,
        [Current, WeakFlyout](auto const&, auto const&)
        {
            Current->OwnerUnloaded = true;
            Current->Approved = false;
            if (auto Flyout = WeakFlyout.get()) Flyout.Hide();
            ::SetEvent(Current->Finished.get());
        });
    auto Ui = winrt::apartment_context();
    Confirmation.ShowAt(Anchor);
    co_await winrt::resume_on_signal(Current->Finished.get());
    co_await Ui;
    co_return Current->Approved && !Current->OwnerUnloaded &&
        Anchor.IsLoaded() && Anchor.XamlRoot() == Root;
}
