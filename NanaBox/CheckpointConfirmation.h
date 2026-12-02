#pragma once

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Controls.h>

namespace NanaBox
{
    winrt::Windows::Foundation::IAsyncOperation<bool> ConfirmCheckpointAction(
        winrt::Windows::UI::Xaml::FrameworkElement Anchor,
        winrt::hstring Description, winrt::hstring ActionText, bool Destructive = false,
        winrt::Windows::UI::Xaml::Controls::Flyout Confirmation = nullptr);
}
