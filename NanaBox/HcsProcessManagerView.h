// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsProcessReconnectCursor.h"
#include "HcsProcessManagement.h"
#include "HcsProcessStreams.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Core.h>
#include <atomic>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <array>

namespace NanaBox
{
    inline winrt::Windows::Foundation::IAsyncAction ShowGuestProcessManager(
        winrt::Windows::UI::Xaml::FrameworkElement anchor,GuestProcessViewOperations operations)
    {
        namespace Xaml=winrt::Windows::UI::Xaml;namespace Controls=Xaml::Controls;using Json=nlohmann::json;
        if(!anchor||!anchor.IsLoaded()||!anchor.XamlRoot()||!operations.Bind||!operations.Execute)co_return;
        struct State
        {
            Controls::ContentDialog Dialog;Controls::ComboBox Action,Sessions,Processes,Signal;
            Controls::TextBox Application,Arguments,Directory,User,Environment,Input,Height,Width,Output;
            Controls::CheckBox Console, ConfirmAttach;
            Controls::TextBlock Note, SessionNotice;
            std::set<std::string> ControlOnlySessions,ReleasedSessions;
            GuestProcessViewOperations Operations;std::string Runtime,LaunchNonce;Json PriorLaunch=nullptr;
            std::map<std::string,std::array<std::uint64_t,2>> Offsets;
            std::map<std::string,HcsWorkflows::ReconnectInputCursor> InputCursors;
            std::uint32_t NextPage=0;
            bool Closed=false,Busy=false,Chinese=false,Linux=false;
            winrt::hstring Text(wchar_t const* en,wchar_t const* zh)const{return Chinese?zh:en;}
            static std::string Selected(Controls::ComboBox const& box)
            {if(box.SelectedIndex()<0)throw winrt::hresult_invalid_argument(L"Select an item first.");return winrt::to_string(winrt::unbox_value<winrt::hstring>(box.SelectedItem().as<Controls::ComboBoxItem>().Tag()));}
            static std::string Id()
            {GUID id{};winrt::check_hresult(::CoCreateGuid(&id));wchar_t value[40]{};::StringFromGUID2(id,value,40);return CanonicalNativeCheckpointId(winrt::to_string(value));}
            static std::vector<std::string> Lines(winrt::hstring const& text)
            {
                std::vector<std::string> result;auto source=winrt::to_string(text);std::size_t start=0;
                while(start<source.size())
                {auto end=source.find('\n',start);auto line=source.substr(start,end==source.npos?source.npos:end-start);if(!line.empty()&&line.back()=='\r')line.pop_back();result.push_back(std::move(line));if(end==source.npos)break;start=end+1;}
                return result;
            }
            bool ConfirmableSelection() const
            {
                if (Processes.SelectedIndex() < 0) return false;
                auto process = Json::parse(Selected(Processes));
                return HcsWorkflows::HasProcessCreationTimestamp(process.value("CreateTimestamp", std::string()));
            }

            std::optional<std::uint64_t> InputOffset(std::string const& id) const
            {
                auto cursor = InputCursors.find(id);
                return cursor == InputCursors.end() ? std::nullopt : cursor->second.Expected();
            }
            void ObserveCursor(Json const& result, Json const& session)
            {
                if (result.value("RuntimeId", std::string()) != Runtime) return;
                auto const id = CanonicalNativeCheckpointId(session.at("SessionId").get<std::string>());
                if(session.value("Released",false))
                {
                    ReleasedSessions.insert(id);
                    InputCursors.erase(id);
                    return;
                }
                if(!session.contains("InputCursor"))return;
                auto& cursor = InputCursors[id];
                auto const& value = session.at("InputCursor");
                if (value.is_null()) { cursor.Invalidate(); return; }
                cursor.Observe(true, value.at("Open").get<bool>(), HcsWorkflows::Number(value.at("AcceptedOffset"), UINT64_MAX));
            }
            void Form()
            {
                auto action=Selected(Action);bool launch=action=="Launch",write=action=="Write",resize=action=="Resize";
                auto visible=[](bool value){return value?Xaml::Visibility::Visible:Xaml::Visibility::Collapsed;};
                for(auto const& field:{Application,Arguments,Directory,User,Environment})field.Visibility(visible(launch));Console.Visibility(visible(launch));
                Height.Visibility(visible(launch||resize));Width.Visibility(visible(launch||resize));Input.Visibility(visible(write));Signal.Visibility(visible(action=="Signal"));
                bool attach = action == "AttachExisting", inventory = attach || action == "InspectExisting";
                bool useSession = action != "List" && action != "NextPage" && !launch && !inventory;
                bool controlOnly = useSession && Sessions.SelectedIndex() >= 0 && ControlOnlySessions.contains(Selected(Sessions));
                bool released=useSession&&Sessions.SelectedIndex()>=0&&ReleasedSessions.contains(Selected(Sessions));
                bool needsStreams = action == "Read" || write || action == "CloseInput" || resize;
                Processes.Visibility(visible(inventory));
                Sessions.Visibility(visible(useSession));
                bool confirmable = attach && ConfirmableSelection();
                bool unknownIdentity = attach && Processes.SelectedIndex() >= 0 && !confirmable;
                bool inputUnknown = write && !controlOnly && Sessions.SelectedIndex() >= 0 && !InputOffset(Selected(Sessions));
                SessionNotice.Visibility(visible(controlOnly || unknownIdentity || inputUnknown || released));
                if(released)
                    SessionNotice.Text(Text(L"This session was released. You can read retained output, but cannot control the process.",
                        L"此会话已释放。只能读取保留的输出，不能再控制进程。"));
                else if (unknownIdentity)
                    SessionNotice.Text(Text(L"This process has no usable creation timestamp. Refresh the process list or select another process.",
                        L"此进程没有可用的创建时间。请刷新进程列表或选择其他进程。"));
                else if (controlOnly)
                    SessionNotice.Text(Text(L"The original console and I/O are unavailable in this control-only session.",
                        L"此会话仅可控制进程，无法恢复原控制台或输入输出。"));
                else if (inputUnknown)
                    SessionNotice.Text(Text(L"Refresh the session or read its output to check the current input position before sending bytes.",
                        L"发送输入前，请刷新会话或读取输出，以确认当前输入位置。"));
                ConfirmAttach.Visibility(visible(confirmable));
                if (confirmable)
                {
                    auto selected = Json::parse(Selected(Processes));
                    auto label = Text(L"Attach for process control (original console and I/O unavailable):",
                        L"重新连接以控制进程（原控制台和输入输出不可用）：");
                    Controls::TextBlock confirmation;
                    confirmation.TextWrapping(Xaml::TextWrapping::Wrap);
                    confirmation.Text(label + L"\n" + winrt::to_hstring(
                        Runtime + " · " + selected.at("ProcessId").dump() + " · " +
                        selected.value("ImageName", std::string()) + " · " + selected.at("CreateTimestamp").get<std::string>()));
                    ConfirmAttach.Content(confirmation);
                }
                Dialog.IsPrimaryButtonEnabled(!Busy && !Runtime.empty() &&
                    (!inventory || Processes.SelectedIndex() >= 0) && (!useSession || Sessions.SelectedIndex() >= 0) &&
                    (!attach || (confirmable && ConfirmAttach.IsChecked().Value())) && !(controlOnly && needsStreams) && !inputUnknown&&
                    HcsWorkflows::ReleasedSessionActionAvailable(released,action));
            }
            Json Request()
            {
                auto action=Selected(Action);Json request={{"Version",1},{"Action",action},{"ExpectedRuntimeId",Runtime}};
                if(action=="List"||action=="NextPage"){request["Action"]="List";request["Offset"]=action=="List"?0:NextPage;}
                else if(action=="Launch")
                {
                    HcsWorkflows::ProcessLaunch launch;launch.Application=winrt::to_string(Application.Text());launch.Arguments=Lines(Arguments.Text());
                    launch.WorkingDirectory=winrt::to_string(Directory.Text());launch.User=winrt::to_string(User.Text());launch.Console=Console.IsChecked().Value();
                    launch.Height=Dimension(Height);launch.Width=Dimension(Width);
                    for(auto const& line:Lines(Environment.Text()))
                    {
                        auto equals=line.find('=');if(equals==line.npos||!equals||launch.Environment.contains(line.substr(0,equals)))throw winrt::hresult_invalid_argument(L"Use one unique NAME=value environment entry per line.");
                        launch.Environment[line.substr(0,equals)]=line.substr(equals+1);
                    }
                    auto value=launch.Describe();if(LaunchNonce.empty()||PriorLaunch!=value){LaunchNonce=Id();PriorLaunch=value;}
                    request["RequestId"]=LaunchNonce;request["Launch"]=value;
                }
                else if(action=="InspectExisting"||action=="AttachExisting")
                {
                    auto item=Json::parse(Selected(Processes));
                    request["ProcessId"]=item.at("ProcessId");
                    request["CreateTimestamp"]=item.at("CreateTimestamp");
                    if(action=="AttachExisting")request["Confirmed"]=ConfirmAttach.IsChecked().Value();
                }
                else
                {
                    auto session=Selected(Sessions);
                    if(!HcsWorkflows::ReleasedSessionActionAvailable(ReleasedSessions.contains(session),action))
                        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE),L"This session has already been released.");
                    request["SessionId"]=session;auto& offsets=Offsets[session];
                    if(action=="Read"){request["StdoutOffset"]=offsets[0];request["StderrOffset"]=offsets[1];}
                    else if (action=="Write")
                    {
                        auto expected = InputOffset(session);
                        if (!expected) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                        request["DataBase64"] = HcsWorkflows::EncodeProcessBytes(winrt::to_string(Input.Text()));
                        request["ExpectedInputOffset"] = *expected;
                    }
                    else if(action=="Signal")request["Signal"]=Selected(Signal);
                    else if(action=="Resize"){request["Height"]=Dimension(Height);request["Width"]=Dimension(Width);}
                }
                (void)HcsWorkflows::ParseProcessRequest(request);return request;
            }
            static std::uint16_t Dimension(Controls::TextBox const& box)
            {auto text=winrt::to_string(box.Text());if(text.empty()||text.size()>4||text.find_first_not_of("0123456789")!=text.npos)throw winrt::hresult_invalid_argument();auto value=std::stoul(text);if(!value||value>1000)throw winrt::hresult_invalid_argument();return static_cast<std::uint16_t>(value);}
            static void Item(Controls::ComboBox const& box,winrt::hstring const& label,std::string const& tag)
            {Controls::ComboBoxItem item;item.Content(winrt::box_value(label));item.Tag(winrt::box_value(winrt::to_hstring(tag)));box.Items().Append(item);}
            void AddSession(Json const& session)
            {
                auto id = session.at("SessionId").get<std::string>();
                auto pid = session.at("ProcessId").is_null() ? "pending" : session.at("ProcessId").dump();
                auto label = winrt::to_hstring(pid + " · " + id);
                if (session.value("ControlOnly", false))
                {
                    ControlOnlySessions.insert(id);
                    label = label + Text(L" · control only", L" · 仅控制");
                }
                Item(Sessions, label, id);
            }

            void Fill(Json const& result,Json const& request)
            {
                if(!HcsWorkflows::ExactRuntimeReply(Runtime,result.value("RuntimeId",std::string())))return;
                if(result.contains("Sessions"))
                {
                    auto prior=Sessions.SelectedIndex()>=0?Selected(Sessions):std::string();Sessions.Items().Clear();
                    ControlOnlySessions.clear();ReleasedSessions.clear();int selected=-1,index=0;
                    std::set<std::string> surviving;
                    for(auto const& session:result.at("Sessions"))
                    {
                        auto id=session.at("SessionId").get<std::string>();
                        surviving.insert(id);
                        ObserveCursor(result, session);
                        AddSession(session);if(id==prior)selected=index;++index;
                    }
                    for(auto it=InputCursors.begin();it!=InputCursors.end();)
                        if(!surviving.contains(it->first))it=InputCursors.erase(it);else ++it;
                    for(auto it=Offsets.begin();it!=Offsets.end();)
                        if(!surviving.contains(it->first))it=Offsets.erase(it);else ++it;
                    Sessions.SelectedIndex(HcsWorkflows::PreserveSessionIndex(selected));
                }
                if(result.contains("Processes"))
                {
                    Processes.Items().Clear();for(auto const& process:result.at("Processes"))
                        if(process.contains("CreateTimestamp"))Item(Processes,winrt::to_hstring(process.at("ProcessId").dump()+" · "+process.value("ImageName",std::string())),process.dump());
                    NextPage=result.at("NextOffset").get<std::uint32_t>();
                }
                if (result.contains("Session")) ObserveCursor(result, result.at("Session"));
                if((request.at("Action")=="AttachExisting"||request.at("Action")=="Launch") && result.contains("Session"))
                {
                    auto const& session = result.at("Session");
                    auto id = winrt::to_hstring(session.at("SessionId").get<std::string>());
                    auto items = Sessions.Items();
                    std::uint32_t index = 0;
                    for (; index < items.Size(); ++index)
                        if (winrt::unbox_value<winrt::hstring>(items.GetAt(index).as<Controls::ComboBoxItem>().Tag()) == id) break;
                    if (index == items.Size()) AddSession(session);
                    Sessions.SelectedIndex(static_cast<int>(index));
                }
                if(result.contains("Streams"))
                {
                    auto& offsets=Offsets[request.at("SessionId").get<std::string>()];auto const& streams=result.at("Streams");
                    offsets[0]=streams.at("Stdout").at("NextOffset").get<std::uint64_t>();offsets[1]=streams.at("Stderr").at("NextOffset").get<std::uint64_t>();
                    if (result.value("RuntimeId", std::string()) == Runtime && streams.contains("Input") &&
                        result.contains("Session") && result.at("Session").at("SessionId") == request.at("SessionId") &&
                        !ReleasedSessions.contains(request.at("SessionId").get<std::string>()))
                    {
                        auto const& input = streams.at("Input");
                        InputCursors[request.at("SessionId").get<std::string>()].Observe(true,
                            !input.value("Eof", true) && !input.value("Closing", true),
                            HcsWorkflows::Number(input.at("AcceptedOffset"), UINT64_MAX));
                    }
                }
                if (request.at("Action") == "Write" && result.contains("Input") &&
                    result.value("RuntimeId", std::string()) == Runtime)
                    InputCursors[request.at("SessionId").get<std::string>()].Observe(true, true,
                        HcsWorkflows::Number(result.at("Input").at("AcceptedOffset"), UINT64_MAX));
                Output.Text(winrt::to_hstring(result.dump(2)));if(request.at("Action")=="Launch")LaunchNonce.clear();
            }
        };
        auto state=std::make_shared<State>();state->Operations=std::move(operations);state->Chinese=PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE;
        state->Dialog.Title(winrt::box_value(state->Text(L"Guest processes",L"客体进程")));state->Dialog.XamlRoot(anchor.XamlRoot());
        state->Dialog.PrimaryButtonText(state->Text(L"Run selected action",L"执行所选操作"));state->Dialog.CloseButtonText(state->Text(L"Close",L"关闭"));state->Dialog.IsPrimaryButtonEnabled(false);
        state->Action.Header(winrt::box_value(state->Text(L"Action",L"操作")));
        for(auto const& action:std::vector<std::pair<std::string,std::pair<wchar_t const*,wchar_t const*>>>{{"List",{L"Refresh processes and sessions",L"刷新进程与会话"}},{"NextPage",{L"Next process page",L"下一页进程"}},{"Launch",{L"Launch a guest process",L"启动客体进程"}},{"Read",{L"Read session output",L"读取会话输出"}},{"Write",{L"Send UTF-8 input",L"发送 UTF-8 输入"}},{"Signal",{L"Send signal",L"发送信号"}},{"Resize",{L"Resize console",L"调整控制台大小"}},{"CloseInput",{L"Close input after queued bytes",L"在已排队数据之后关闭输入"}},{"Terminate",{L"Terminate this process",L"终止此进程"}},{"Release",{L"Release host session handles",L"释放宿主会话句柄"}},{"InspectExisting",{L"Inspect selected guest process (read-only)",L"检查所选客体进程（只读）"}},{"AttachExisting",{L"Attach to an existing guest process",L"连接到现有客体进程"}},{"QuerySession",{L"Query process session",L"查询进程会话"}}})
            State::Item(state->Action,state->Text(action.second.first,action.second.second),action.first);
        state->Action.SelectedIndex(0);state->Sessions.Header(winrt::box_value(state->Text(L"Guest process session",L"客体进程会话")));state->Processes.Header(winrt::box_value(state->Text(L"Guest process",L"客体进程")));
        auto field=[](Controls::TextBox const& box,wchar_t const* label,int limit,bool multiline=false){box.Header(winrt::box_value(label));box.MaxLength(limit);box.AcceptsReturn(multiline);box.TextWrapping(Xaml::TextWrapping::Wrap);};
        field(state->Application,L"Guest executable",4096);field(state->Arguments,L"Arguments: one per line; no implicit shell",32768,true);field(state->Directory,L"Guest working directory (optional)",4096);field(state->User,L"Guest user (optional; no password)",1024);field(state->Environment,L"Environment: one NAME=value per line",32768,true);field(state->Input,L"UTF-8 input (newline must be entered explicitly)",8192,true);
        field(state->Height,L"Console height",4);field(state->Width,L"Console width",4);state->Height.Text(L"30");state->Width.Text(L"120");state->Console.Content(winrt::box_value(state->Text(L"Emulate console",L"模拟控制台")));state->Console.IsChecked(true);
        state->Output.IsReadOnly(true);state->Output.AcceptsReturn(true);state->Output.TextWrapping(Xaml::TextWrapping::Wrap);state->Output.MinHeight(180);state->Output.MaxHeight(340);
        state->Note.Text(state->Text(L"Requires the Microsoft guest compute protocol supported by HCS. Executables and arguments run inside the selected guest. Closing this dialog leaves the runtime and guest processes running. Terminate ends the process in the selected session. Releasing a launched session can deliver EOF.",L"需要 HCS 支持的 Microsoft 客体计算协议。程序与参数在所选客体中运行。关闭面板后运行时和客体进程继续运行。终止操作结束所选会话的进程。释放启动会话可能向进程发送 EOF。"));state->Note.TextWrapping(Xaml::TextWrapping::Wrap);
        state->SessionNotice.TextWrapping(Xaml::TextWrapping::Wrap);
        Controls::StackPanel content;content.Spacing(8);content.MinWidth(520);
        for(auto const& element:std::vector<Xaml::UIElement>{state->Note,state->Action,state->Sessions,state->SessionNotice,state->Processes,state->ConfirmAttach,state->Application,state->Arguments,state->Directory,state->User,state->Environment,state->Console,state->Height,state->Width,state->Input,state->Signal,state->Output})content.Children().Append(element);
        Controls::ScrollViewer scroll;scroll.MaxHeight(680);scroll.Content(content);state->Dialog.Content(scroll);std::weak_ptr<State> weak=state;
        auto resetConfirmation = [weak](auto const&, auto const&)
        {
            if (auto value = weak.lock()) { value->ConfirmAttach.IsChecked(false); value->Form(); }
        };
        state->Action.SelectionChanged(resetConfirmation);
        state->Processes.SelectionChanged(resetConfirmation);
        state->Sessions.SelectionChanged([weak](auto const&,auto const&){if(auto value=weak.lock())value->Form();});
        state->ConfirmAttach.Checked([weak](auto const&,auto const&){if(auto value=weak.lock())value->Form();});
        state->ConfirmAttach.Unchecked([weak](auto const&,auto const&){if(auto value=weak.lock())value->Form();});
        struct ButtonCompletion
        {
            Controls::ContentDialogButtonClickDeferral Deferral{nullptr};
            std::atomic<bool> Completed{false};

            void Complete() noexcept
            {
                if (Completed.exchange(true) || !Deferral) return;
                try { Deferral.Complete(); }
                catch (...) { ::OutputDebugStringW(L"NanaBox: guest process button deferral closed.\n"); }
            }

            ~ButtonCompletion() { Complete(); }
        };

        auto finish = [weak](Json const& request, Json const& result, Json const& catalog,
            winrt::hstring const& error, bool succeeded) noexcept
        {
            auto state = weak.lock();
            if (!state || state->Closed) return;
            state->Busy = false;
            try
            {
                state->Action.IsEnabled(true);
                if (succeeded)
                {
                    if (!catalog.is_null()) state->Fill(catalog, {{"Action", "List"}});
                    state->Fill(result, request);
                }
                else
                {
                    // A lost reply may have accepted the input. Discard our
                    // cursor, never resend bytes, and require an owner refresh.
                    if (request.is_object() && request.value("Action", std::string()) == "Write" && request.contains("SessionId"))
                        state->InputCursors[request.at("SessionId").get<std::string>()].Invalidate();
                    state->Output.Text(error.empty() ? state->Text(L"Process action failed.", L"进程操作失败。") : error);
                }
            }
            catch (...) { ::OutputDebugStringW(L"NanaBox: could not display the guest process result.\n"); }
            try { state->Form(); }
            catch (...) { ::OutputDebugStringW(L"NanaBox: could not update the guest process dialog.\n"); }
        };

        auto dispatcher = anchor.Dispatcher();
        state->Dialog.PrimaryButtonClick([weak, dispatcher, finish](
            auto const&, Controls::ContentDialogButtonClickEventArgs args) -> winrt::fire_and_forget
        {
            // Copy handler captures before suspension. The dialog can release
            // its event delegate while the native request is still running.
            auto delivery = dispatcher;
            auto publish = finish;
            std::shared_ptr<ButtonCompletion> completion;
            Json request, result, catalog;
            winrt::hstring error;
            bool started = false, succeeded = false;
            try
            {
                args.Cancel(true);
                decltype(GuestProcessViewOperations::Execute) execute;
                {
                    auto state = weak.lock();
                    if (!state || state->Closed || state->Busy) co_return;
                    completion = std::make_shared<ButtonCompletion>();
                    completion->Deferral = args.GetDeferral();
                    state->Busy = true;
                    started = true;
                    state->Dialog.IsPrimaryButtonEnabled(false);
                    state->Action.IsEnabled(false);
                    request = state->Request();
                    if (request.at("Action") == "AttachExisting") state->ConfirmAttach.IsChecked(false);
                    execute = state->Operations.Execute;
                }

                co_await winrt::resume_background();
                result = execute(request);
                if (!result.value("Success", false))
                    throw winrt::hresult_error(E_FAIL, winrt::to_hstring(result.value("Message", std::string("Process action failed"))));
                if(!HcsWorkflows::ExactRuntimeReply(request.at("ExpectedRuntimeId").get<std::string>(),
                    result.value("RuntimeId",std::string())))
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
                        L"The guest process result belongs to a different or unreported runtime. Reopen process management.");
                if(request.contains("SessionId")&&result.contains("Session")&&
                    result.at("Session").at("SessionId")!=request.at("SessionId"))
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The process result belongs to a different session.");
                succeeded = true;
                if(request.at("Action")=="Launch")
                {
                    // A list failure after an accepted launch does not undo
                    // the launch or make replaying it appropriate.
                    try
                    {
                        auto refresh=execute({{"Version",1},{"Action","List"},{"ExpectedRuntimeId",request.at("ExpectedRuntimeId")}});
                        if(refresh.value("Success",false)&&HcsWorkflows::ExactRuntimeReply(
                            request.at("ExpectedRuntimeId").get<std::string>(),refresh.value("RuntimeId",std::string())))
                            catalog=std::move(refresh);
                    }
                    catch(...){}
                }
            }
            catch (winrt::hresult_error const& failure)
            {
                try { error = failure.message(); } catch (...) {}
            }
            catch (std::exception const& failure)
            {
                try { error = winrt::to_hstring(failure.what()); } catch (...) {}
            }
            catch (...) {}

            if (!started) co_return;
            try
            {
                // TryRunAsync also reports a dispatcher that shut down without
                // running the callback. Only the UI delegate touches XAML.
                if (co_await delivery.TryRunAsync(winrt::Windows::UI::Core::CoreDispatcherPriority::Normal,
                    [publish, completion, request = std::move(request), result = std::move(result),
                        catalog = std::move(catalog), error = std::move(error), succeeded]() noexcept
                    {
                        publish(request, result, catalog, error, succeeded);
                        completion->Complete();
                    }))
                    co_return;
            }
            catch (...) { ::OutputDebugStringW(L"NanaBox: could not queue the guest process result.\n"); }
            completion->Complete();
        });
        auto unloaded=anchor.Unloaded(winrt::auto_revoke,[weak](auto const&,auto const&){if(auto value=weak.lock()){value->Closed=true;value->Dialog.Hide();}});
        co_await winrt::resume_background();
        auto binding = state->Operations.Bind();
        auto runtime = CanonicalNativeCheckpointId(binding.at("RuntimeId").get<std::string>());
        auto inventory = state->Operations.Execute({{"Version", 1}, {"Action", "List"}, {"ExpectedRuntimeId", runtime}});
        co_await winrt::resume_foreground(dispatcher);
        if (state->Closed || !anchor.IsLoaded()) co_return;
        if(!inventory.value("Success",false)||!HcsWorkflows::ExactRuntimeReply(runtime,inventory.value("RuntimeId",std::string())))
            co_return;
        state->Runtime = std::move(runtime);
        state->Linux=inventory.value("RuntimeOsType",std::string())=="Linux";
        for(auto const& signal:state->Linux?std::vector<std::string>{"SIGHUP","SIGINT","SIGTERM","SIGUSR1","SIGUSR2"}:std::vector<std::string>{"CtrlC","CtrlBreak","CtrlClose","CtrlLogOff","CtrlShutdown"})State::Item(state->Signal,winrt::to_hstring(signal),signal);
        state->Signal.SelectedIndex(0);state->Fill(inventory,{{"Action","List"}});state->Form();co_await state->Dialog.ShowAsync();state->Closed=true;
    }
}
