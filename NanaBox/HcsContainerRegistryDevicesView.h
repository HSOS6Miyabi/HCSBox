// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerRegistryDevices.h"
#include "HcsContainerDeviceSelection.h"
#include "HcsContainerDeviceNamespaceView.h"
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <memory>

namespace NanaBox::ContainerExtras
{
// Guided add/remove editor: loaded entries retain their exact typed identity.
// Type menus expose only fields defined by the selected official contract.
struct Editor:std::enable_shared_from_this<Editor>
{
    winrt::Windows::UI::Xaml::Controls::ContentControl Root;
    winrt::Windows::UI::Xaml::Controls::StackPanel Body,Rows,RegistryForm,DeviceForm,ExtensionForm;
    winrt::Windows::UI::Xaml::Controls::TextBox KeyName,ValueName,ValueData,CustomType,DeviceId,TriggerName,TriggerGuid,TargetName,TargetGuid;
    winrt::Windows::UI::Xaml::Controls::ComboBox HiveBox,ValueType,DeviceType,TargetType,DeviceChoices;
    winrt::Windows::UI::Xaml::Controls::CheckBox Volatile,DeleteKey,Recurse,DriverStore;
    winrt::Windows::UI::Xaml::Controls::TextBlock Status,InventoryStatus;
    Settings Model;
    std::shared_ptr<ContainerNamespaceForm::Node> Advanced;
    winrt::Windows::UI::Xaml::Controls::StackPanel AdvancedPanel;
    std::vector<ContainerDevices::Choice> Available,Filtered;
    void FilterChoices(){Filtered.clear();DeviceChoices.Items().Clear();for(auto const& row:Available)if(static_cast<int>(row.Selection.Kind)==DeviceType.SelectedIndex()){Filtered.push_back(row);DeviceChoices.Items().Append(winrt::box_value(winrt::to_hstring(row.Label)));}DeviceChoices.SelectedIndex(Filtered.empty()?-1:0);}
    void ChoicesFrom(std::vector<ContainerDevices::Choice> const& rows,std::string const& status){Available=rows;FilterChoices();InventoryStatus.Text(winrt::to_hstring(status));}
    static void Label(winrt::Windows::UI::Xaml::Controls::TextBox const& box,wchar_t const* label){box.Header(winrt::box_value(label));}
    static void Choices(winrt::Windows::UI::Xaml::Controls::ComboBox const& box,std::initializer_list<wchar_t const*> choices)
    {for(auto text:choices)box.Items().Append(winrt::box_value(text));box.SelectedIndex(0);}
    static bool Checked(winrt::Windows::UI::Xaml::Controls::CheckBox const& c){auto v=c.IsChecked();return v&&v.Value();}
    static std::uint64_t Decimal(winrt::hstring const& text,std::uint64_t maximum)
    {auto s=winrt::to_string(text);Need(!s.empty(),"Enter decimal digits");std::uint64_t n=0;for(auto c:s){Need(c>='0'&&c<='9',"Enter decimal digits");auto digit=static_cast<unsigned>(c-'0');Need(n<=maximum/10&&(n<maximum/10||digit<=maximum%10),"Integer out of range");n=n*10+digit;}return n;}
    static void Help(winrt::Windows::UI::Xaml::Controls::StackPanel const& panel,wchar_t const* text)
    {winrt::Windows::UI::Xaml::Controls::TextBlock block;block.Text(text);block.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);panel.Children().Append(block);}
    void Render()
    {
        namespace C=winrt::Windows::UI::Xaml::Controls;Rows.Children().Clear();auto weak=weak_from_this();
        auto row=[&](std::string label,int kind,std::size_t index){C::StackPanel line;line.Orientation(C::Orientation::Horizontal);C::TextBlock text;text.Text(winrt::to_hstring(label));text.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);text.MaxWidth(340);line.Children().Append(text);C::Button remove;remove.Content(winrt::box_value(L"Remove"));line.Children().Append(remove);Rows.Children().Append(line);
        remove.Click([weak,kind,index](auto&&,auto&&){if(auto s=weak.lock()){if(kind==0)s->Model.Changes->AddValues.erase(s->Model.Changes->AddValues.begin()+index);else if(kind==1)s->Model.Changes->DeleteKeys.erase(s->Model.Changes->DeleteKeys.begin()+index);else if(kind==2)s->Model.Devices.erase(s->Model.Devices.begin()+index);else s->Model.Extensions.erase(s->Model.Extensions.begin()+index);if(s->Model.Changes&&s->Model.Changes->AddValues.empty()&&s->Model.Changes->DeleteKeys.empty())s->Model.Changes.reset();s->Render();}});};
        if(Model.Changes){for(std::size_t i=0;i<Model.Changes->AddValues.size();++i){auto const& v=Model.Changes->AddValues[i];row("Registry value: "+std::string(HiveName(v.Target.Root))+"\\"+v.Target.Name+" | "+(v.Name.empty()?"(default)":v.Name),0,i);}for(std::size_t i=0;i<Model.Changes->DeleteKeys.size();++i){auto const& k=Model.Changes->DeleteKeys[i];row("Delete container key: "+std::string(HiveName(k.Root))+"\\"+k.Name,1,i);}}
        for(std::size_t i=0;i<Model.Devices.size();++i){auto const& d=Model.Devices[i];row(std::string(d.Kind==DeviceKind::ClassGuid?"Interface class: ":d.Kind==DeviceKind::DeviceInstance?"Location path: ":"All host GPUs visible")+d.Identifier,2,i);}
        for(std::size_t i=0;i<Model.Extensions.size();++i)row("Additional device namespace: "+Model.Extensions[i].Trigger.Name,3,i);
    }
    Settings Read()const{(void)Describe(Model);return Model;}
    void Load(Settings const& value){(void)Describe(value);Model=value;Render();}
    void Enable(bool enabled){Root.IsEnabled(enabled);}
    void RegistryAdd()
    {
        auto candidate=Model;if(!candidate.Changes)candidate.Changes=Registry{};Need(HiveBox.SelectedIndex()>=0&&HiveBox.SelectedIndex()<=3,"Select registry hive");Key k{static_cast<Hive>(HiveBox.SelectedIndex()),RelativeKey(winrt::to_string(KeyName.Text())),Checked(Volatile)};
        if(Checked(DeleteKey))candidate.Changes->DeleteKeys.push_back(k);
        else{Value v;v.Target=k;v.Name=winrt::to_string(ValueName.Text());auto text=winrt::to_string(ValueData.Text());switch(ValueType.SelectedIndex()){
        case 0:v.Payload=StringData{text,false};break;case 1:v.Payload=StringData{text,true};break;case 2:v.Payload=BinaryData{Base64(text),{},false};break;
        case 3:v.Payload=static_cast<std::uint32_t>(Decimal(ValueData.Text(),UINT32_MAX));break;case 4:v.Payload=Decimal(ValueData.Text(),UINT64_MAX);break;
        case 7:{MultiStringData multi;auto content=winrt::to_string(ValueData.Text());std::size_t start=0;while(start<content.size()){auto end=content.find('\n',start);if(end==content.npos)end=content.size();auto entry=content.substr(start,end-start);if(!entry.empty()&&entry.back()=='\r')entry.pop_back();Need(!entry.empty(),"Multi-string entries cannot be empty");multi.Values.push_back(entry);start=end+1;}v.Payload=std::move(multi);break;}
        case 5:v.Payload=BinaryData{Base64(text),{},true};break;case 6:v.Payload=BinaryData{Base64(text),static_cast<std::uint32_t>(Decimal(CustomType.Text(),UINT32_MAX)),false};break;default:throw std::invalid_argument("Select a registry value type");}candidate.Changes->AddValues.push_back(std::move(v));}
        (void)Describe(candidate);Model=std::move(candidate);Render();
    }
    static std::shared_ptr<Editor> Create()
    {
        namespace C=winrt::Windows::UI::Xaml::Controls;auto s=std::make_shared<Editor>();s->Root.Content(s->Body);s->Root.HorizontalContentAlignment(winrt::Windows::UI::Xaml::HorizontalAlignment::Stretch);s->Body.Spacing(8);s->RegistryForm.Spacing(8);s->DeviceForm.Spacing(8);s->ExtensionForm.Spacing(8);
        Help(s->Body,L"Container registry and devices. Changes apply only when creating the container. Registry keys refer to container hives. Assigning an interface class exposes all matching host interfaces; GPU mirror exposes all host GPUs. Device drivers and higher HCS schema support must be verified before creation.");
        C::Button add;add.Content(winrt::box_value(L"Add registry or device option"));C::MenuFlyout menu;C::MenuFlyoutItem registry;registry.Text(L"Registry change");menu.Items().Append(registry);C::MenuFlyoutSubItem devices;devices.Text(L"Assign device");
        auto weak=std::weak_ptr<Editor>(s);
        for(int kind=0;kind<3;++kind){C::MenuFlyoutItem item;item.Text(kind==0?L"Interface class GUID":kind==1?L"Device location path":L"Mirror all GPUs");devices.Items().Append(item);item.Click([weak,kind](auto&&,auto&&){if(auto p=weak.lock()){p->DeviceType.SelectedIndex(kind);p->DeviceId.IsEnabled(kind!=2);p->DeviceForm.Visibility(winrt::Windows::UI::Xaml::Visibility::Visible);}});}menu.Items().Append(devices);
        C::MenuFlyoutItem extension;extension.Text(L"Simple device namespace (HCS 2.3)");menu.Items().Append(extension);C::MenuFlyoutItem advanced;advanced.Text(L"Complete typed device extension");menu.Items().Append(advanced);add.Flyout(menu);s->Body.Children().Append(add);s->InventoryStatus.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);s->Body.Children().Append(s->InventoryStatus);s->Body.Children().Append(s->Rows);
        s->RegistryForm.Visibility(winrt::Windows::UI::Xaml::Visibility::Collapsed);s->DeviceForm.Visibility(winrt::Windows::UI::Xaml::Visibility::Collapsed);s->ExtensionForm.Visibility(winrt::Windows::UI::Xaml::Visibility::Collapsed);
        registry.Click([weak](auto&&,auto&&){if(auto p=weak.lock())p->RegistryForm.Visibility(winrt::Windows::UI::Xaml::Visibility::Visible);});extension.Click([weak](auto&&,auto&&){if(auto p=weak.lock())p->ExtensionForm.Visibility(winrt::Windows::UI::Xaml::Visibility::Visible);});
        Choices(s->HiveBox,{L"System",L"Software",L"Security",L"Sam"});s->HiveBox.SelectedIndex(1);s->HiveBox.Header(winrt::box_value(L"Container hive"));s->RegistryForm.Children().Append(s->HiveBox);
        Label(s->KeyName,L"Hive-relative key, for example NanaBox\\Application");s->RegistryForm.Children().Append(s->KeyName);s->Volatile.Content(winrt::box_value(L"Volatile key"));s->RegistryForm.Children().Append(s->Volatile);s->DeleteKey.Content(winrt::box_value(L"Delete the entire container key instead of adding a value"));s->RegistryForm.Children().Append(s->DeleteKey);
        Label(s->ValueName,L"Value name (empty selects default value)");s->RegistryForm.Children().Append(s->ValueName);Choices(s->ValueType,{L"String",L"Expanded string",L"Binary (base64)",L"DWORD (decimal)",L"QWORD (decimal)",L"None (base64)",L"Custom registry type (base64)",L"Multi-string (one string per line)"});s->ValueType.Header(winrt::box_value(L"Value type"));s->RegistryForm.Children().Append(s->ValueType);Label(s->ValueData,L"Value data (multi-string: one entry per line)");s->ValueData.AcceptsReturn(true);s->RegistryForm.Children().Append(s->ValueData);Label(s->CustomType,L"Custom type number (uint32)");s->CustomType.Text(L"0");s->CustomType.IsEnabled(false);s->RegistryForm.Children().Append(s->CustomType);
        C::Button saveRegistry;saveRegistry.Content(winrt::box_value(L"Add registry change"));s->RegistryForm.Children().Append(saveRegistry);s->Body.Children().Append(s->RegistryForm);
        Choices(s->DeviceType,{L"Interface class GUID",L"Device location path",L"Mirror all host GPUs"});s->DeviceType.Header(winrt::box_value(L"Device assignment type"));s->DeviceForm.Children().Append(s->DeviceType);s->DeviceChoices.Header(winrt::box_value(L"Present host device selection"));s->DeviceForm.Children().Append(s->DeviceChoices);Label(s->DeviceId,L"Class GUID or exact device location path");s->DeviceId.Visibility(winrt::Windows::UI::Xaml::Visibility::Collapsed);Help(s->DeviceForm,L"Class sharing uses verified HCS 2.1; location paths and GPU mirror require 2.2. Driver identities are rechecked before HCS creation. A location path is not a filesystem path. No device is enabled, disabled or detached by this form.");C::Button saveDevice;saveDevice.Content(winrt::box_value(L"Add assignment"));s->DeviceForm.Children().Append(saveDevice);s->Body.Children().Append(s->DeviceForm);
        Help(s->ExtensionForm,L"Device-only extension: select a trigger category and the category of interfaces made visible in its device namespace. Other namespace branches are not accepted. Existing complex device extensions are preserved until removed.");
        Label(s->TriggerName,L"Trigger category name");Label(s->TriggerGuid,L"Trigger interface class GUID");Label(s->TargetName,L"Namespace category name");Label(s->TargetGuid,L"Namespace interface GUID");
        for(auto const& box:{s->TriggerName,s->TriggerGuid,s->TargetName,s->TargetGuid})s->ExtensionForm.Children().Append(box);
        Choices(s->TargetType,{L"Inherit trigger type",L"Device instance",L"Interface class"});s->ExtensionForm.Children().Append(s->TargetType);s->Recurse.Content(winrt::box_value(L"Recurse through child interfaces"));s->DriverStore.Content(winrt::box_value(L"Require driver store"));s->ExtensionForm.Children().Append(s->Recurse);s->ExtensionForm.Children().Append(s->DriverStore);C::Button saveExtension;saveExtension.Content(winrt::box_value(L"Add device namespace extension"));s->ExtensionForm.Children().Append(saveExtension);s->Body.Children().Append(s->ExtensionForm);
        s->AdvancedPanel.Spacing(8);s->AdvancedPanel.Visibility(winrt::Windows::UI::Xaml::Visibility::Collapsed);Help(s->AdvancedPanel,L"Build an extension using typed namespace components. Fields are optional unless shown initially; each collection has Add entry and Remove controls. Device and selected device-object branches are available. Other namespace types are unavailable for device extensions. Global object targets must belong to a selected device; broad object shadowing and arbitrary host IPC are refused. HCS validates driver compatibility at creation.");s->Advanced=ContainerNamespaceForm::Node::Create("object:Extension","Device extension");s->AdvancedPanel.Children().Append(s->Advanced->Root);C::Button saveAdvanced;saveAdvanced.Content(winrt::box_value(L"Add typed extension"));s->AdvancedPanel.Children().Append(saveAdvanced);s->Body.Children().Append(s->AdvancedPanel);
        advanced.Click([weak](auto&&,auto&&){if(auto p=weak.lock())p->AdvancedPanel.Visibility(winrt::Windows::UI::Xaml::Visibility::Visible);});saveAdvanced.Click([weak](auto&&,auto&&){if(auto p=weak.lock())try{auto candidate=p->Model;candidate.Extensions.push_back(ParseExtension(p->Advanced->Read()));(void)Describe(candidate);p->Model=std::move(candidate);p->Render();p->Status.Text(L"Typed extension added to this container's desired configuration.");}catch(std::exception const& e){p->Status.Text(winrt::to_hstring(e.what()));}catch(...){p->Status.Text(L"Review the namespace fields.");}});s->Body.Children().Append(s->Status);s->Status.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
        auto run=[weak](int kind){if(auto p=weak.lock())try{if(kind==0)p->RegistryAdd();else{auto candidate=p->Model;if(kind==1){Need(p->DeviceType.SelectedIndex()>=0&&p->DeviceType.SelectedIndex()<=2,"Select assignment type");Need(p->DeviceChoices.SelectedIndex()>=0&&static_cast<std::size_t>(p->DeviceChoices.SelectedIndex())<p->Filtered.size(),"Select a present host interface or location from the refreshed inventory");candidate.Devices.push_back(p->Filtered.at(p->DeviceChoices.SelectedIndex()).Selection);}else{Need(p->TargetType.SelectedIndex()>=0&&p->TargetType.SelectedIndex()<=2,"Select namespace interface type");Extension e;e.Trigger={winrt::to_string(p->TriggerName.Text()),{{InterfaceKind::ClassGuid,Guid(winrt::to_string(p->TriggerGuid.Text())),false}}};e.RequiresDriverStore=Checked(p->DriverStore);e.Categories.push_back({winrt::to_string(p->TargetName.Text()),{{static_cast<InterfaceKind>(p->TargetType.SelectedIndex()),Guid(winrt::to_string(p->TargetGuid.Text())),Checked(p->Recurse)}}});candidate.Extensions.push_back(std::move(e));}(void)Describe(candidate);p->Model=std::move(candidate);p->Render();}p->Status.Text(L"Added to desired configuration. No native operation has run.");}catch(std::exception const& e){p->Status.Text(winrt::to_hstring(e.what()));}catch(...){p->Status.Text(L"Review the typed fields.");}};
        saveRegistry.Click([run](auto&&,auto&&){run(0);});saveDevice.Click([run](auto&&,auto&&){run(1);});saveExtension.Click([run](auto&&,auto&&){run(2);});
        s->ValueType.SelectionChanged([weak](auto&&,auto&&){if(auto p=weak.lock())p->CustomType.IsEnabled(p->ValueType.SelectedIndex()==6&&!Checked(p->DeleteKey));});s->DeviceType.SelectionChanged([weak](auto&&,auto&&){if(auto p=weak.lock()){p->DeviceId.IsEnabled(p->DeviceType.SelectedIndex()!=2);p->FilterChoices();}});
        s->DeleteKey.Checked([weak](auto&&,auto&&){if(auto p=weak.lock()){p->ValueName.IsEnabled(false);p->ValueType.IsEnabled(false);p->ValueData.IsEnabled(false);p->CustomType.IsEnabled(false);}});s->DeleteKey.Unchecked([weak](auto&&,auto&&){if(auto p=weak.lock()){p->ValueName.IsEnabled(true);p->ValueType.IsEnabled(true);p->ValueData.IsEnabled(true);p->CustomType.IsEnabled(p->ValueType.SelectedIndex()==6);}});return s;
    }
};
}
