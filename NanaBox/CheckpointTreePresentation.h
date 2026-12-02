// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Markup.h>

namespace NanaBox
{
inline void ConfigureCheckpointTreePresentation(winrt::Windows::UI::Xaml::Controls::TreeView const& tree)
{
    namespace Xaml = winrt::Windows::UI::Xaml;
    // RootNodes supply TreeViewNode objects, not their Content. An explicit
    // presenter binds the node's label rather than formatting its runtime type.
    tree.ItemTemplate(Xaml::Markup::XamlReader::Load(
        LR"(<DataTemplate xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation"><ContentPresenter Content="{Binding Content}" HorizontalAlignment="Stretch"/></DataTemplate>)")
        .as<Xaml::DataTemplate>());
    tree.CanDragItems(false);
    tree.CanReorderItems(false);
    tree.AllowDrop(false);
}
}