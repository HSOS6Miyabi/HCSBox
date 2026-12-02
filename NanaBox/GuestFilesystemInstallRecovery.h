// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstring>
#include <tuple>
#include <memory>
#include <functional>
#include "../GuestTool/GuestFilesystemSessionSupport.h"
// Fixed-target snapshots only. This is not an arbitrary registry editor.
namespace NanaBox::GuestFilesystemInstallRecovery
{
    namespace Session=GuestFilesystemSession;
    using Json=nlohmann::json;
    struct Target {std::wstring Path;std::vector<std::wstring> Values;bool Shared;};
    inline std::vector<Target> Targets()
    {
        wchar_t id[39]{};winrt::check_bool(::StringFromGUID2(Session::ClassId,id,ARRAYSIZE(id))!=0);
        auto cls=std::wstring(L"SOFTWARE\\Classes\\CLSID\\")+id;
        auto provider=std::wstring(L"SYSTEM\\CurrentControlSet\\Services\\NanaBox.GuestFilesystem.Namespace");
        return {{Session::InstallationRoot,{L"NanaBoxOwner",L"ActiveInstallation",L"NamespaceProviderInstalled"},false},
            {cls,{L"NanaBoxOwner",L"AppID"},false},{cls+L"\\LocalServer32",{L"NanaBoxOwner",L""},false},
            {std::wstring(L"SOFTWARE\\Classes\\AppID\\")+id,{L"NanaBoxOwner",L"RunAs",L"AccessPermission",L"LaunchPermission"},false},
            {L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run",{L"NanaBoxGuestFilesystemSession"},true},
            {provider,{L"NanaBoxOwner"},false},
            {provider+L"\\NetworkProvider",{L"NanaBoxOwner",L"Name",L"ProviderPath",L"Class",L"NanaBoxNetworkType"},false},
            {L"SYSTEM\\CurrentControlSet\\Control\\NetworkProvider\\Order",{L"ProviderOrder"},true}};
    }
#ifdef NANABOX_TEST
    // Test builds inject an in-memory registry; production builds have no override.
    struct RegistryAdapter
    {
        std::function<Json(Target const&)> Read;
        std::function<void(Json const&)> SaveJournal;
        // Primitive I/O only: production Restore comparison/order still runs.
        std::function<void(Target const&,std::wstring const&,Json const&)> WriteValue;
        std::function<void(Target const&)> DeleteKey;
        std::function<void(Target const&)> Flush;
        std::function<void(Target const&,Json const&,Json const&)> RestoreTarget; // obsolete; not invoked
        std::function<void()> ClearJournal;
        std::function<std::function<void()>(Json const&)> PinOld;
    };
    inline thread_local RegistryAdapter* TestRegistry=nullptr;
#endif
    inline Json ReadSnapshot(Target const& target)
    {
        auto key=Session::Open(target.Path,true);if(!key.Value)return nullptr;
        Json result={{"Values",Json::object()},{"Children",Json::array()},{"OtherValues",Json::array()}};
        for(auto const& name:target.Values)
        {
            DWORD type=0,bytes=0;auto code=::RegQueryValueExW(key.Value,name.c_str(),nullptr,&type,nullptr,&bytes);
            if(code==ERROR_FILE_NOT_FOUND){result["Values"][winrt::to_string(name)]=nullptr;continue;}
            winrt::check_win32(code);if(bytes>65536)throw winrt::hresult_invalid_argument();
            std::vector<BYTE> data(bytes);DWORD actual=bytes;
            winrt::check_win32(::RegQueryValueExW(key.Value,name.c_str(),nullptr,&type,data.data(),&actual));
            if(actual!=bytes)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_RETRY));
            result["Values"][winrt::to_string(name)]={{"Type",type},{"Data",data}};
        }
        if(target.Shared)return result;
        for(DWORD index=0;;++index)
        {
            wchar_t name[16384]{};DWORD count=ARRAYSIZE(name);auto code=::RegEnumValueW(key.Value,index,name,&count,nullptr,nullptr,nullptr,nullptr);
            if(code==ERROR_NO_MORE_ITEMS)break;winrt::check_win32(code);if(index>=128)throw winrt::hresult_invalid_argument();
            std::wstring value(name,count);if(std::find(target.Values.begin(),target.Values.end(),value)==target.Values.end())
                result["OtherValues"].push_back(winrt::to_string(value));
        }
        for(DWORD index=0;;++index)
        {
            wchar_t name[256]{};DWORD count=ARRAYSIZE(name);auto code=::RegEnumKeyExW(key.Value,index,name,&count,nullptr,nullptr,nullptr,nullptr);
            if(code==ERROR_NO_MORE_ITEMS)break;winrt::check_win32(code);if(index>=128)throw winrt::hresult_invalid_argument();
            result["Children"].push_back(winrt::to_string(std::wstring(name,count)));
        }
        return result;
    }
    inline Json Snapshot(Target const& target)
    {
#ifdef NANABOX_TEST
        if(TestRegistry)return TestRegistry->Read(target);
#endif
        return ReadSnapshot(target);
    }
    inline Json Snapshots(){Json result=Json::array();for(auto const& target:Targets())result.push_back(Snapshot(target));return result;}
    inline void Save(Session::Key const& parent,Json const& journal)
    {
#ifdef NANABOX_TEST
        if(TestRegistry){TestRegistry->SaveJournal(journal);return;}
#endif
        auto text=std::wstring(winrt::to_hstring(journal.dump()));if(text.size()>32766)throw winrt::hresult_invalid_argument();
        winrt::check_win32(::RegSetValueExW(parent.Value,Session::PendingInstallationValue,0,REG_SZ,
            reinterpret_cast<BYTE const*>(text.c_str()),static_cast<DWORD>((text.size()+1)*sizeof(wchar_t))));
        winrt::check_win32(::RegFlushKey(parent.Value));
    }
    inline void ValidateSnapshots(Json const& snapshots);
    inline std::optional<std::wstring> String(Json const& snapshot,char const* name);
    inline Json Baseline(std::wstring const& previousAgent={})
    {
        auto snapshots=Snapshots();ValidateSnapshots(snapshots);Json old=nullptr;
        auto active=String(snapshots[0],"ActiveInstallation");
        auto agent=previousAgent;
        if(active){old=Json::parse(winrt::to_string(*active));auto installation=Session::ParseInstallation(old);agent=installation.Agent;}
        wchar_t classText[39]{};winrt::check_bool(::StringFromGUID2(Session::ClassId,classText,ARRAYSIZE(classText))!=0);
        for(auto index:{1u,2u,3u})if(!snapshots[index].is_null()&&agent.empty())
            throw winrt::hresult_access_denied(L"Existing COM registration has no protected installation baseline.");
        if(!snapshots[1].is_null()&&String(snapshots[1],"AppID")!=classText)throw winrt::hresult_access_denied();
        if(!snapshots[2].is_null()&&String(snapshots[2],"")!=L"\""+agent+L"\" --serve")
            throw winrt::hresult_access_denied(L"Existing COM server belongs to another installation.");
        if(!snapshots[3].is_null())
        {
            if(String(snapshots[3],"RunAs")!=L"Interactive User")throw winrt::hresult_access_denied();
            GuestFilesystemHosted::Local descriptor;winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"O:BAG:BAD:P(A;;0xb;;;SY)(A;;0xb;;;IU)",SDDL_REVISION_1,reinterpret_cast<PSECURITY_DESCRIPTOR*>(&descriptor.Value),nullptr));
            auto begin=static_cast<BYTE const*>(descriptor.Value);std::vector<BYTE> permissions(begin,begin+::GetSecurityDescriptorLength(descriptor.Value));
            for(auto name:{"AccessPermission","LaunchPermission"})
            {
                auto const& value=snapshots[3].at("Values").at(name);
                if(value.is_null()||value.at("Type")!=REG_BINARY||value.at("Data").get<std::vector<BYTE>>()!=permissions)
                    throw winrt::hresult_access_denied(L"Existing COM permissions have no exact owned baseline.");
            }
        }
        return {{"Version",1},{"OldActiveInstallation",old},{"Before",snapshots},{"After",snapshots},{"Phase","Prepared"}};
    }
    inline std::optional<std::wstring> String(Json const& snapshot,char const* name)
    {
        if(snapshot.is_null())return {};
        auto const& value=snapshot.at("Values").at(name);if(value.is_null())return {};
        auto type=value.at("Type").get<DWORD>();if(type!=REG_SZ&&type!=REG_EXPAND_SZ)throw winrt::hresult_access_denied();
        auto bytes=value.at("Data").get<std::vector<BYTE>>();if(bytes.size()<2||bytes.size()>65536||bytes.size()%sizeof(wchar_t))throw winrt::hresult_access_denied();
        std::wstring text(bytes.size()/sizeof(wchar_t),L'\0');std::memcpy(text.data(),bytes.data(),bytes.size());
        if(text.back()!=0||text.find(L'\0')!=text.size()-1)throw winrt::hresult_access_denied();text.pop_back();return text;
    }
    inline void ValidateSnapshots(Json const& snapshots)
    {
        auto targets=Targets();if(!snapshots.is_array()||snapshots.size()!=targets.size())throw winrt::hresult_access_denied();
        for(std::size_t index=0;index<targets.size();++index)
        {
            auto const& value=snapshots[index];if(value.is_null()){if(targets[index].Shared)throw winrt::hresult_access_denied();continue;}
            if(!value.is_object()||value.size()!=3||!value.at("Values").is_object()||value.at("Values").size()!=targets[index].Values.size()||
                !value.at("Children").is_array()||value.at("Children").size()>128||!value.at("OtherValues").is_array()||value.at("OtherValues").size()>128)throw winrt::hresult_access_denied();
            for(auto const& name:targets[index].Values)
            {
                auto const& entry=value.at("Values").at(winrt::to_string(name));if(entry.is_null())continue;
                if(!entry.is_object()||entry.size()!=2||!entry.at("Type").is_number_unsigned()||!entry.at("Data").is_array()||entry.at("Data").size()>65536)throw winrt::hresult_access_denied();
                (void)entry.at("Type").get<DWORD>();for(auto const& byte:entry.at("Data"))if(!byte.is_number_unsigned()||byte.get<unsigned int>()>255)throw winrt::hresult_access_denied();
            }
            for(auto const& child:value.at("Children"))if(!child.is_string()||(child.get<std::string>().find_first_of("\\/")!=std::string::npos||child.get<std::string>().find('\0')!=std::string::npos))throw winrt::hresult_access_denied();
            for(auto const& other:value.at("OtherValues"))if(!other.is_string())throw winrt::hresult_access_denied();
            if(!targets[index].Shared)
            {
                auto owner=String(value,"NanaBoxOwner");auto expected=index==5||index==6?Session::MappingOwner:Session::InstallationOwner;
                if(!owner||*owner!=expected)throw winrt::hresult_access_denied();
            }
        }
    }
    inline void Checkpoint(Session::Key const& parent,Json& journal,char const* phase)
    {
        if(journal.at("Version")!=2)return;
        auto snapshots=Snapshots();ValidateSnapshots(snapshots);
        auto const& before=journal.at("Recovery").at("Before");
        // A shared Run value is ours only when it is exactly the pinned candidate
        // command. Never checkpoint a foreign replacement as an owned after-image.
        auto candidate=Session::ParseInstallation(journal.at("Candidate"));
        wchar_t classText[39]{};winrt::check_bool(::StringFromGUID2(Session::ClassId,classText,ARRAYSIZE(classText))!=0);
        auto command=L"\""+candidate.Agent+L"\" --serve";
        if(String(snapshots[1],"AppID")!=classText||String(snapshots[2],"")!=command||String(snapshots[3],"RunAs")!=L"Interactive User")
            throw winrt::hresult_access_denied(L"COM identity changed; journal retained.");
        GuestFilesystemHosted::Local descriptor;winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"O:BAG:BAD:P(A;;0xb;;;SY)(A;;0xb;;;IU)",SDDL_REVISION_1,reinterpret_cast<PSECURITY_DESCRIPTOR*>(&descriptor.Value),nullptr));
        auto begin=static_cast<BYTE const*>(descriptor.Value);std::vector<BYTE> permissions(begin,begin+::GetSecurityDescriptorLength(descriptor.Value));
        for(auto name:{"AccessPermission","LaunchPermission"})
        {
            auto const& value=snapshots[3].at("Values").at(name);
            if(value.is_null()||value.at("Type")!=REG_BINARY||value.at("Data").get<std::vector<BYTE>>()!=permissions)throw winrt::hresult_access_denied(L"COM permissions changed; journal retained.");
        }
        auto oldActive=before[0].is_null()?Json(nullptr):before[0].at("Values").at("ActiveInstallation");
        auto const& active=snapshots[0].at("Values").at("ActiveInstallation");
        if(active!=oldActive)
        {
            auto text=String(snapshots[0],"ActiveInstallation");
            if(!text||Json::parse(winrt::to_string(*text))!=journal.at("Candidate"))throw winrt::hresult_access_denied(L"Active installation changed; journal retained.");
        }
        if(!journal.at("ProviderPreviouslyPresent").get<bool>()&&!snapshots[6].is_null())
        {
            auto expected=(std::filesystem::path(candidate.Host).parent_path()/L"NanaBox.GuestFilesystem.NetworkProvider.dll").wstring();
            if(String(snapshots[6],"Name")!=L"NanaBox Guest Files"||!String(snapshots[6],"ProviderPath")||
                !Session::Equal(*String(snapshots[6],"ProviderPath"),expected))throw winrt::hresult_access_denied(L"Provider identity changed; journal retained.");
            auto number=[&](char const* name)
            {
                auto const& value=snapshots[6].at("Values").at(name);
                if(value.is_null()||value.at("Type")!=REG_DWORD)throw winrt::hresult_access_denied();
                auto bytes=value.at("Data").get<std::vector<BYTE>>();if(bytes.size()!=sizeof(DWORD))throw winrt::hresult_access_denied();
                DWORD result=0;std::memcpy(&result,bytes.data(),sizeof(result));return result;
            };
            auto network=number("NanaBoxNetworkType");
            if(number("Class")!=1||!(network&0xffff0000u)||(network&0xffffu))throw winrt::hresult_access_denied();
        }
        if(snapshots[4]!=before[4]&&String(snapshots[4],"NanaBoxGuestFilesystemSession")!=L"\""+candidate.Agent+L"\" --serve")
            throw winrt::hresult_access_denied(L"Foreign sign-in value retained; journal retained.");
        if(journal.at("ProviderPreviouslyPresent").get<bool>()&&(snapshots[5]!=before[5]||snapshots[6]!=before[6]||snapshots[7]!=before[7]))
            throw winrt::hresult_access_denied(L"Existing provider identity changed; journal retained.");
        if(snapshots[7]!=before[7])
        {
            auto previous=String(before[7],"ProviderOrder");if(!previous)throw winrt::hresult_access_denied();
            std::wstring expected=L"NanaBox.GuestFilesystem.Namespace";std::size_t offset=0;
            while(offset<=previous->size())
            {
                auto next=previous->find(L',',offset);auto entry=previous->substr(offset,next==previous->npos?previous->size()-offset:next-offset);
                if(!entry.empty()&&!Session::Equal(entry,L"NanaBox.GuestFilesystem.Namespace"))expected+=L","+entry;
                if(next==previous->npos)break;offset=next+1;
            }
            if(String(snapshots[7],"ProviderOrder")!=expected)throw winrt::hresult_access_denied(L"Foreign provider order retained; journal retained.");
        }
        auto updated=journal;updated["Recovery"]["After"]=snapshots;updated["Recovery"]["Phase"]=phase;Save(parent,updated);journal=std::move(updated);
    }
    // A crash between a write and its checkpoint is intentionally indeterminate.
    // Replay can converge it; abort must retain the journal in that window.
    inline Json Inspect(Json const& journal)
    {
        Json diagnostics=Json::array();bool abortable=false;
        if(journal.at("Version")!=2)diagnostics.push_back("MissingRecoveryBaseline");
        else
        {
            auto const& recovery=journal.at("Recovery");
            if(!recovery.is_object()||recovery.size()!=5||!recovery.at("Phase").is_string()||
                (recovery.at("Phase")!="Prepared"&&recovery.at("Phase")!="COMWritten"&&recovery.at("Phase")!="DiscoveryWritten"&&recovery.at("Phase")!="ProviderWritten"&&recovery.at("Phase")!="Committed"&&recovery.at("Phase")!="Aborting")||recovery.at("Version")!=1||!recovery.at("Before").is_array()||recovery.at("Before").size()!=Targets().size()||
                !recovery.at("After").is_array()||recovery.at("After").size()!=Targets().size())throw winrt::hresult_access_denied();
            ValidateSnapshots(recovery.at("Before"));ValidateSnapshots(recovery.at("After"));
            if(!recovery.at("OldActiveInstallation").is_null())(void)Session::ParseInstallation(recovery.at("OldActiveInstallation"));
            auto oldActive=String(recovery.at("Before")[0],"ActiveInstallation");
            if(oldActive){if(Json::parse(winrt::to_string(*oldActive))!=recovery.at("OldActiveInstallation"))throw winrt::hresult_access_denied();}
            else if(!recovery.at("OldActiveInstallation").is_null())throw winrt::hresult_access_denied();
            abortable=Snapshots()==recovery.at("After");
            if(!abortable)diagnostics.push_back("UncheckpointedOrForeignChangesRetained");
            auto const& before=recovery.at("Before");auto const& after=recovery.at("After");
            for(std::size_t index=0;index<Targets().size();++index)
            {
                if(!after[index].is_null()&&!Targets()[index].Shared)
                {
                    auto const empty=Json::array();auto const& oldChildren=before[index].is_null()?empty:before[index].at("Children");
                    for(auto const& child:oldChildren)
                        if(std::find(after[index].at("Children").begin(),after[index].at("Children").end(),child)==after[index].at("Children").end())abortable=false;
                    for(auto const& child:after[index].at("Children"))
                    {
                        if(std::find(oldChildren.begin(),oldChildren.end(),child)!=oldChildren.end())continue;
                        auto path=Targets()[index].Path+L"\\"+std::wstring(winrt::to_hstring(child.get<std::string>()));
                        auto targets=Targets();if(std::none_of(targets.begin(),targets.end(),[&](auto const& target){return target.Path==path;}))abortable=false;
                    }
                }
                if(!before[index].is_null()&&after[index].is_null())abortable=false;
                if(before[index].is_null()&&!after[index].is_null()&&!after[index].at("OtherValues").empty())abortable=false;
                if(!before[index].is_null()&&!after[index].is_null()&&before[index].at("OtherValues")!=after[index].at("OtherValues"))abortable=false;
            }
        }
        if(!abortable&&diagnostics.empty())diagnostics.push_back("UnexpectedTopologyOrValuesRetained");
        // Return fixed logical targets and presence only; never expose raw values.
        auto snapshots=Snapshots();Json targets=Json::array();char const* labels[]={"Installation","COMClass","COMLocalServer","COMAppID","SignInRun","ProviderService","NetworkProvider","ProviderOrder"};
        auto candidate=Session::ParseInstallation(journal.at("Candidate"));
        auto previous=std::wstring(winrt::to_hstring(journal.at("PreviousAgent").get<std::string>()));
        std::string summary=abortable?"CheckpointMatches":"AbortUnavailable";
        for(std::size_t index=0;index<snapshots.size();++index)
        {
            std::string proof=snapshots[index].is_null()?"Absent":"Present";
            if(!snapshots[index].is_null())try
            {
                if(index==4)
                {
                    auto run=String(snapshots[index],"NanaBoxGuestFilesystemSession");
                    proof=!run?"ValueAbsent":*run==L"\""+candidate.Agent+L"\" --serve"?"ExactCandidate":
                        !previous.empty()&&*run==L"\""+previous+L"\" --serve"?"ExactPrevious":"ForeignValueRetained";
                }
                else if(index!=7)
                {
                    auto owner=String(snapshots[index],"NanaBoxOwner");auto expected=index==5||index==6?Session::MappingOwner:Session::InstallationOwner;
                    proof=owner&&*owner==expected?"OwnedMarkerOnly":"ForeignOrUnmarkedRetained";
                    if((index==5||index==6)&&!snapshots[index].at("Children").empty())
                    {
                        bool foreign=index==6;
                        for(auto const& child:snapshots[index].at("Children"))if(child!="NetworkProvider")foreign=true;
                        if(foreign)proof="UnexpectedChildRetained";
                    }
                }
            }
            catch(...){proof="MalformedValueRetained";}
            targets.push_back({{"Target",labels[index]},{"Present",!snapshots[index].is_null()},{"Proof",proof}});
            summary+="; ";summary+=labels[index];summary+="=";summary+=proof;
        }
        if(journal.at("Version")==1)summary="MissingRecoveryBaseline; "+summary;
        return {{"Version",1},{"Success",true},{"Action","InspectInstall"},{"PendingInstall",true},{"CanAbort",abortable},
            {"Diagnostics",diagnostics},{"Targets",targets},{"Message",summary}};
    }
    inline void WriteValue(Target const& target,std::wstring const& name,Json const& value)
    {
#ifdef NANABOX_TEST
        if(TestRegistry){TestRegistry->WriteValue(target,name,value);return;}
#endif
        auto key=Session::Open(target.Path,false,KEY_READ|KEY_WRITE|READ_CONTROL);
        if(value.is_null())
        {auto code=::RegDeleteValueW(key.Value,name.c_str());if(code!=ERROR_FILE_NOT_FOUND)winrt::check_win32(code);}
        else
        {
            auto bytes=value.at("Data").get<std::vector<BYTE>>();if(bytes.size()>65536)throw winrt::hresult_access_denied();
            winrt::check_win32(::RegSetValueExW(key.Value,name.c_str(),0,value.at("Type").get<DWORD>(),bytes.data(),static_cast<DWORD>(bytes.size())));
        }
    }
    inline void DeleteKey(Target const& target)
    {
#ifdef NANABOX_TEST
        if(TestRegistry){TestRegistry->DeleteKey(target);return;}
#endif
        auto key=Session::Open(target.Path); // retain protected exact chain
        auto split=target.Path.find_last_of(L'\\');auto parent=Session::Open(target.Path.substr(0,split),false,KEY_READ|KEY_WRITE|READ_CONTROL);
        winrt::check_win32(::RegDeleteKeyExW(parent.Value,target.Path.substr(split+1).c_str(),KEY_WOW64_64KEY,0));
    }
    inline void Flush(Target const& target,bool deleted=false)
    {
#ifdef NANABOX_TEST
        if(TestRegistry){TestRegistry->Flush(target);return;}
#endif
        auto path=deleted?target.Path.substr(0,target.Path.find_last_of(L'\\')):target.Path;
        auto key=Session::Open(path,false,KEY_READ|KEY_WRITE|READ_CONTROL);winrt::check_win32(::RegFlushKey(key.Value));
    }
    inline void Restore(Target const& target,Json const& before,Json const& expected)
    {
        // Comparisons and restore order are production logic; tests replace
        // only the lowest registry read/write/delete/flush primitives.
        auto current=Snapshot(target);if(current==before)return;
        if(current!=expected)throw winrt::hresult_access_denied(L"Foreign change retained; abort journal retained.");
        if(before.is_null())
        {
            if(target.Shared||!current.at("Children").empty()||!current.at("OtherValues").empty())throw winrt::hresult_access_denied();
            if(Snapshot(target)!=expected)throw winrt::hresult_access_denied();
            DeleteKey(target);Flush(target,true);return;
        }
        for(auto const& name:target.Values)
        {
            auto field=winrt::to_string(name);auto const& prior=before.at("Values").at(field);
            if(current.at("Values").at(field)==prior)continue;
            // Revalidate after every previous value write. Expected is updated
            // locally; any other concurrent change is preserved and stops abort.
            if(Snapshot(target)!=current)throw winrt::hresult_access_denied();
            WriteValue(target,name,prior);current["Values"][field]=prior;Flush(target);
        }
    }
    inline void Clear(Session::Key const& parent)
    {
#ifdef NANABOX_TEST
        if(TestRegistry){TestRegistry->ClearJournal();return;}
#endif
        winrt::check_win32(::RegDeleteValueW(parent.Value,Session::PendingInstallationValue));winrt::check_win32(::RegFlushKey(parent.Value));
    }
    inline Json Abort(Session::Key const& parent,Json& journal)
    {
        auto inspection=Inspect(journal);inspection["Action"]="AbortInstall";
        if(!inspection.at("CanAbort").get<bool>()){inspection["Success"]=false;return inspection;}
        std::function<void()> keepOldPins;
        auto const& old=journal.at("Recovery").at("OldActiveInstallation");
#ifdef NANABOX_TEST
        if(TestRegistry){if(TestRegistry->PinOld)keepOldPins=TestRegistry->PinOld(old);}
        else
#endif
        if(!old.is_null())
        {
            auto installation=Session::ParseInstallation(old);
            auto host=WinFsp::GuestProfiles(nullptr,installation.Host).PinExecutable();
            auto frontend=WinFsp::GuestProfiles(nullptr,installation.Frontend).PinExecutable();
            auto agent=WinFsp::GuestProfiles(nullptr,installation.Agent).PinExecutable();
            if(!installation.Manifest.empty())
            {
                Session::Package package(std::filesystem::path(host.Path()).parent_path());
                if(package.ManifestDigest!=winrt::to_string(installation.Manifest))throw winrt::hresult_access_denied();
            }
            auto pins=std::make_shared<std::tuple<decltype(host),decltype(frontend),decltype(agent)>>(
                std::move(host),std::move(frontend),std::move(agent));
            keepOldPins=[pins](){};
        }
        auto const targets=Targets();auto const before=journal.at("Recovery").at("Before");
        // Preflight child topology before the first mutation. A newly created
        // owned key may contain only explicitly snapshotted transaction children.
        auto const after=journal.at("Recovery").at("After");
        for(std::size_t index=0;index<targets.size();++index)
        {
            if(targets[index].Shared||after[index].is_null())continue;
            auto expected=index==5||index==6?Session::MappingOwner:Session::InstallationOwner;
            if(String(after[index],"NanaBoxOwner")!=expected)throw winrt::hresult_access_denied();
            if(before[index].is_null())for(auto const& child:after[index].at("Children"))
            {
                auto path=targets[index].Path+L"\\"+std::wstring(winrt::to_hstring(child.get<std::string>()));
                if(std::none_of(targets.begin(),targets.end(),[&](auto const& target){return target.Path==path;}))
                    throw winrt::hresult_access_denied(L"Unexpected child retained; abort journal retained.");
            }
            else if(before[index].at("Children")!=after[index].at("Children"))
            {
                for(auto const& child:after[index].at("Children"))
                {
                    if(std::find(before[index].at("Children").begin(),before[index].at("Children").end(),child)!=before[index].at("Children").end())continue;
                    auto path=targets[index].Path+L"\\"+std::wstring(winrt::to_hstring(child.get<std::string>()));
                    if(std::none_of(targets.begin(),targets.end(),[&](auto const& target){return target.Path==path;}))throw winrt::hresult_access_denied();
                }
            }
        }
        // Reverse topological order, keeping installation root until last.
        for(auto index:{7u,6u,5u,4u,3u,2u,1u,0u})
        {
            auto current=Snapshot(targets[index]);if(current==before[index])continue;
            if(current.is_null()||current!=journal.at("Recovery").at("After")[index])throw winrt::hresult_access_denied(L"Target changed after abort preflight; journal retained.");
            Restore(targets[index],before[index],journal.at("Recovery").at("After")[index]);
            auto expectedAfter=journal.at("Recovery").at("After");
            if(before[index].is_null())
            {
                expectedAfter[index]=nullptr;
                auto split=targets[index].Path.find_last_of(L'\\');auto parentPath=targets[index].Path.substr(0,split);auto leaf=targets[index].Path.substr(split+1);
                for(std::size_t parentIndex=0;parentIndex<targets.size();++parentIndex)
                {
                    if(!Session::Equal(targets[parentIndex].Path,parentPath)||expectedAfter[parentIndex].is_null())continue;
                    auto& children=expectedAfter[parentIndex]["Children"];
                    for(auto child=children.begin();child!=children.end();)
                    {if(Session::Equal(std::wstring(winrt::to_hstring(child->get<std::string>())),leaf))child=children.erase(child);else ++child;}
                }
            }
            else expectedAfter[index]["Values"]=before[index].at("Values");
            // Never promote an unrelated concurrent write into an owned image.
            if(Snapshots()!=expectedAfter)throw winrt::hresult_access_denied(L"Concurrent change retained after rollback step; journal retained.");
            auto updated=journal;updated["Recovery"]["After"]=expectedAfter;updated["Recovery"]["Phase"]="Aborting";
            Save(parent,updated);journal=std::move(updated);
        }
        if(Snapshots()!=before)throw winrt::hresult_access_denied(L"Baseline verification failed; abort journal retained.");
        Clear(parent);
        return {{"Version",1},{"Success",true},{"Action","AbortInstall"},{"InstalledFilesRetained",true},{"GuestApprovalsChanged",false}};
    }
}
