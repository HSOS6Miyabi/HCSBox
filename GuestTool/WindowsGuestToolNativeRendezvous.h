// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifdef _WIN32
#include "WindowsGuestToolNativeFrame.h"
#include "WindowsGuestToolNativeAcceptedReceipt.h"
#include "WindowsGuestToolNativeGuardedUpdate.h"
#include "WindowsGuestToolNativeStageWindows.h"
#include <cstring>
#include <utility>

namespace NanaBox::GuestToolOwnedUpdate::Detached
{
    inline constexpr wchar_t WorkerSwitch[]=L"--native-owned-update-worker";
    inline constexpr wchar_t WorkerFile[]=L"installed-worker-copy.exe";
    inline constexpr DWORD ReadyBudget=15000,PermitBudget=15000,OwnerExitBudget=90000;
    struct Handle
    {
        HANDLE Value=nullptr;
        ~Handle(){if(Value)::CloseHandle(Value);}
        Handle()=default;
        explicit Handle(HANDLE value):Value(value){}
        Handle(Handle const&)=delete;
        Handle& operator=(Handle const&)=delete;
        Handle(Handle&& other) noexcept:Value(std::exchange(other.Value,nullptr)){}
    };
    struct View
    {
        void* Address=nullptr;
        ~View(){if(Address)::UnmapViewOfFile(Address);}
    };

    inline void RequireSystem(HANDLE process)
    {
        Handle token;
        if(!::OpenProcessToken(process,TOKEN_QUERY,&token.Value))Detail::Fail(L"Cannot authenticate Guest Tool worker account");
        alignas(TOKEN_USER) unsigned char storage[sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE]{};
        DWORD size=0;
        if(!::GetTokenInformation(token.Value,TokenUser,storage,sizeof(storage),&size)||
           !::IsWellKnownSid(reinterpret_cast<TOKEN_USER*>(storage)->User.Sid,WinLocalSystemSid))
            Detail::Fail(L"Guest Tool detached maintenance requires LocalSystem",ERROR_ACCESS_DENIED);
    }

    inline void MatchOwner(HANDLE process,StageOperation const& operation)
    {
        RequireSystem(process);
        FILETIME born{},exit{},kernel{},user{};
        if(::GetProcessId(process)!=operation.OwnerPid||
           !::GetProcessTimes(process,&born,&exit,&kernel,&user)||
           ((static_cast<std::uint64_t>(born.dwHighDateTime)<<32)|born.dwLowDateTime)!=operation.OwnerCreationTime)
            Detail::Fail(L"Detached Guest Tool owner identity changed",ERROR_ACCESS_DENIED);
        wchar_t image[32768];DWORD chars=32768;
        auto const expected=Detail::InstallDirectory()+L"\\nanabox-guest-tool.exe";
        if(!::QueryFullProcessImageNameW(process,0,image,&chars)||
           _wcsicmp(std::wstring(image,chars).c_str(),expected.c_str()))
            Detail::Fail(L"Detached Guest Tool owner is not the installed image",ERROR_ACCESS_DENIED);
    }

    inline SERVICE_STATUS_PROCESS CoreStatus(Detail::ScHandle const& core)
    {
        SERVICE_STATUS_PROCESS result{};DWORD bytes=0;
        if(!::QueryServiceStatusEx(core.value,SC_STATUS_PROCESS_INFO,
            reinterpret_cast<BYTE*>(&result),sizeof(result),&bytes))
            Detail::Fail(L"Cannot verify the native Guest Tool service state");
        return result;
    }

    inline void RequireRunningOwner(StageOperation const& authorization)
    {
        MatchOwner(::GetCurrentProcess(),authorization);
        Detail::ScHandle manager,core;
        manager.value=::OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT);
        if(!manager.value||!Detail::OpenOwnedCandidate(core,manager.value,Detail::toolName))
            Detail::Fail(L"Cannot verify the installed Guest Tool owner service");
        auto const command=L"\""+Detail::InstallDirectory()+L"\\nanabox-guest-tool.exe\" --service";
        Detail::RequireExactService(core,command);
        const auto actual=CoreStatus(core);
        if(actual.dwCurrentState!=SERVICE_RUNNING||actual.dwProcessId!=authorization.OwnerPid)
            Detail::Fail(L"Only the actual running core owner can offer detached maintenance",ERROR_INVALID_STATE);
    }

    inline bool IsStoppedCore(Detail::ScHandle const& core)
    {
        const auto actual=CoreStatus(core);
        return actual.dwCurrentState==SERVICE_STOPPED&&!actual.dwProcessId;
    }

    inline bool ConfirmStoppedOwner(HANDLE owner)
    {
        if(::WaitForSingleObject(owner,OwnerExitBudget)!=WAIT_OBJECT_0)return false;
        Detail::ScHandle manager,core;
        manager.value=::OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT);
        if(!manager.value||!Detail::OpenOwnedCandidate(core,manager.value,Detail::toolName))return false;
        auto const command=L"\""+Detail::InstallDirectory()+L"\\nanabox-guest-tool.exe\" --service";
        Detail::RequireExactService(core,command);
        return IsStoppedCore(core);
    }

    inline Handle RestrictedCopy(HANDLE source,DWORD access)
    {
        Handle result;
        auto const process=::GetCurrentProcess();
        if(!::DuplicateHandle(process,source,process,&result.Value,access,TRUE,0))
            Detail::Fail(L"Could not create reduced-rights detached worker handle");
        return result;
    }

    struct Envelope
    {
        StageOperation Authorization{};
        std::uint64_t FrameSize=0;
    };
    static_assert(sizeof(StageOperation)==80&&sizeof(Envelope)==88);

    inline std::wstring NewProtectedDirectory()
    {
        wchar_t system[32768];const auto count=::GetSystemDirectoryW(system,32768);
        if(!count||count>=32768)Detail::Fail(L"Could not locate the protected worker staging root");
        GUID id{};wchar_t suffix[40]{};
        if(FAILED(::CoCreateGuid(&id))||!::StringFromGUID2(id,suffix,40))
            Detail::Fail(L"Could not name detached worker staging",ERROR_GEN_FAILURE);
        auto const path=std::wstring(system,count)+L"\\NanaBoxGuestNative-"+suffix;
        PSECURITY_DESCRIPTOR raw=nullptr;
        if(!::ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"O:SYG:SYD:P(A;OICI;FA;;;SY)",SDDL_REVISION_1,&raw,nullptr))
            Detail::Fail(L"Could not protect detached worker staging");
        struct Free{PSECURITY_DESCRIPTOR Value;~Free(){if(Value)::LocalFree(Value);}} free{raw};
        SECURITY_ATTRIBUTES security{sizeof(security),raw,FALSE};
        if(!::CreateDirectoryW(path.c_str(),&security))Detail::Fail(L"Could not create protected worker staging");
        return path;
    }

    inline void CopyInstalledOwnerImage(std::wstring const& work)
    {
        auto const installed=Detail::InstallDirectory();
        Detail::FileHandle directory,source;
        Detail::OpenCheckedPath(directory,installed,true,true);
        auto const original=installed+L"\\nanabox-guest-tool.exe";
        // Pin the exact expected executable against rename/replacement while
        // copying. An uploaded member never supplies the worker's image.
        source.value=::CreateFileW(original.c_str(),GENERIC_READ|READ_CONTROL,FILE_SHARE_READ,
            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if(source.value==INVALID_HANDLE_VALUE)Detail::Fail(L"Could not pin the installed worker image");
        Detail::CheckProtectedFile(source.value,false);
        const auto target=work+L"\\"+WorkerFile;
        Detail::FileHandle copy;
        copy.value=::CreateFileW(target.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if(copy.value==INVALID_HANDLE_VALUE)Detail::Fail(L"Could not stage the installed worker image");
        std::array<unsigned char,65536> buffer{};std::size_t total=0;
        for(;;)
        {
            DWORD count=0,written=0;
            if(!::ReadFile(source.value,buffer.data(),static_cast<DWORD>(buffer.size()),&count,nullptr))
                Detail::Fail(L"Could not read the installed worker image");
            if(!count)break;
            total+=count;
            if(total>NativeStageMaxCore||!::WriteFile(copy.value,buffer.data(),count,&written,nullptr)||written!=count)
                Detail::Fail(L"Could not copy the installed worker image");
        }
        if(!total||!::FlushFileBuffers(copy.value))Detail::Fail(L"Could not flush the installed worker image");
    }

    class Offer
    {
        Handle Worker,Ready,Permit;
        Lifecycle::Handoff Handoff;
    public:
        Offer(StageOperation const& authorization,Handle worker,Handle ready,Handle permit)
            :Worker(std::move(worker)),Ready(std::move(ready)),Permit(std::move(permit)),Handoff(authorization){}
        Lifecycle::State State()const noexcept{return Handoff.GetState();}
        bool ReadyForAcceptance()const
        {
            HANDLE handles[]{Worker.Value,Ready.Value};
            return ::WaitForMultipleObjects(2,handles,FALSE,ReadyBudget)==WAIT_OBJECT_0+1&&
                ::WaitForSingleObject(Worker.Value,0)==WAIT_TIMEOUT;
        }

        // The caller emits its acceptance challenge only after ReadyForAcceptance.
        // The caller obtains this acknowledgement from the authenticated
        // peer on the original operation channel. A completed Send is not
        // an acknowledgement. The callback only schedules normal service
        // exit; this component never terminates the owner's process.
        template<class ScheduleGracefulExit>
        bool ExitAfterAccepted(Lifecycle::AcceptedReceiptGate& gate,Lifecycle::AcceptedReceipt const* receipt,
            Lifecycle::AcceptedPeer origin,ScheduleGracefulExit scheduleGracefulExit)
        {
            const auto acknowledgement=gate.ConsumeExplicitFrame(receipt,origin);
            return Handoff.RequestExit(receipt?receipt->Operation:StageOperation{},acknowledgement,
                [&]{return ReadyForAcceptance();},[&](auto const& authorization)
            {
                RequireRunningOwner(authorization);
                return true;
            },scheduleGracefulExit,[&]
            {
                return ::WaitForSingleObject(Worker.Value,0)==WAIT_TIMEOUT&&::SetEvent(Permit.Value);
            });
        }
    };

    // This trusted service-side function is intentionally not connected to a
    // command, protocol action, or capability. The installed image must first
    // contain the matching worker entry and an independently provisioned pin.
    inline Offer Launch(StageOperation const& authorization,std::vector<unsigned char> const& signedFrame)
    {
        RequireRunningOwner(authorization);
        const auto parsed=DecodeNativeStagePackage(signedFrame.data(),signedFrame.size());
        if(HashNativeStage(parsed.Manifest.data(),parsed.Manifest.size())!=authorization.ManifestHash)
            Detail::Fail(L"Detached update offer does not match its manifest",ERROR_ACCESS_DENIED);
        auto const whole=static_cast<DWORD>(sizeof(Envelope)+signedFrame.size());
        Handle section(::CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,whole,nullptr));
        Handle ready(::CreateEventW(nullptr,TRUE,FALSE,nullptr));
        Handle permit(::CreateEventW(nullptr,FALSE,FALSE,nullptr));
        if(!section.Value||!ready.Value||!permit.Value)Detail::Fail(L"Could not create private detached rendezvous");
        {
            View view{::MapViewOfFile(section.Value,FILE_MAP_WRITE,0,0,whole)};
            if(!view.Address)Detail::Fail(L"Could not populate detached rendezvous");
            auto* target=static_cast<unsigned char*>(view.Address);
            const Envelope envelope{authorization,signedFrame.size()};
            std::memcpy(target,&envelope,sizeof(envelope));
            std::memcpy(target+sizeof(envelope),signedFrame.data(),signedFrame.size());
        }
        auto ownerArgument=RestrictedCopy(::GetCurrentProcess(),PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE);
        auto dataArgument=RestrictedCopy(section.Value,SECTION_MAP_READ);
        auto readyArgument=RestrictedCopy(ready.Value,EVENT_MODIFY_STATE);
        auto permitArgument=RestrictedCopy(permit.Value,SYNCHRONIZE);
        HANDLE inherited[]{ownerArgument.Value,dataArgument.Value,readyArgument.Value,permitArgument.Value};
        SIZE_T bytes=0;
        ::InitializeProcThreadAttributeList(nullptr,1,0,&bytes);
        if(!bytes)Detail::Fail(L"Could not size detached worker handle isolation");
        std::vector<unsigned char> storage(bytes);
        auto* list=reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if(!::InitializeProcThreadAttributeList(list,1,0,&bytes))
            Detail::Fail(L"Could not create detached worker handle isolation");
        struct DeleteList{PPROC_THREAD_ATTRIBUTE_LIST Value;~DeleteList(){::DeleteProcThreadAttributeList(Value);}} cleanup{list};
        if(!::UpdateProcThreadAttribute(list,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,inherited,sizeof(inherited),nullptr,nullptr))
            Detail::Fail(L"Could not restrict detached worker inherited handles");
        const auto work=NewProtectedDirectory();
        auto const image=work+L"\\"+WorkerFile;
        try
        {
            CopyInstalledOwnerImage(work);
            auto command=L"\""+image+L"\" "+WorkerSwitch;
            for(auto value:inherited)command+=L" "+std::to_wstring(reinterpret_cast<std::uintptr_t>(value));
            STARTUPINFOEXW startup{};
            startup.StartupInfo.cb=sizeof(startup);
            startup.lpAttributeList=list;
            PROCESS_INFORMATION child{};
            if(!::CreateProcessW(image.c_str(),command.data(),nullptr,nullptr,TRUE,
                EXTENDED_STARTUPINFO_PRESENT|CREATE_NO_WINDOW|CREATE_NEW_PROCESS_GROUP,nullptr,
                work.c_str(),&startup.StartupInfo,&child))
                Detail::Fail(L"Could not launch the protected installed Guest Tool worker");
            Handle thread(child.hThread),process(child.hProcess);
            return Offer(authorization,std::move(process),std::move(ready),std::move(permit));
        }
        catch(...)
        {
            ::DeleteFileW(image.c_str());::RemoveDirectoryW(work.c_str());
            throw;
        }
    }

    // Worker-side receiver for the still-gated fixed update operation.
    // The separately provisioned pin must not come from this mapping.
    inline Lifecycle::State Run(wchar_t const* ownerText,wchar_t const* viewText,
        wchar_t const* readyText,wchar_t const* permitText,NativePublisherPin const& pin)
    {
        RequireSystem(::GetCurrentProcess());
        if(!::SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32))
            Detail::Fail(L"Could not restrict the detached worker DLL search");
        const std::array<HANDLE,4> inherited{
            reinterpret_cast<HANDLE>(ParseDetachedHandle(ownerText)),
            reinterpret_cast<HANDLE>(ParseDetachedHandle(viewText)),
            reinterpret_cast<HANDLE>(ParseDetachedHandle(readyText)),
            reinterpret_cast<HANDLE>(ParseDetachedHandle(permitText))};
        for(unsigned i=0;i<inherited.size();++i)
        {
            for(unsigned j=0;j<i;++j)
                if(inherited[i]==inherited[j])Detail::Fail(L"Duplicate detached worker capabilities",ERROR_INVALID_HANDLE);
            if(!::SetHandleInformation(inherited[i],HANDLE_FLAG_INHERIT,0))
                Detail::Fail(L"Cannot lock detached worker capabilities against inheritance");
        }
        Handle owner(inherited[0]),section(inherited[1]),ready(inherited[2]),permit(inherited[3]);
        Envelope envelope;
        {
            View header{::MapViewOfFile(section.Value,FILE_MAP_READ,0,0,sizeof(envelope))};
            if(!header.Address)Detail::Fail(L"Cannot inspect the protected detached offer");
            std::memcpy(&envelope,header.Address,sizeof(envelope));
        }
        MatchOwner(owner.Value,envelope.Authorization);
        if(::WaitForSingleObject(owner.Value,0)!=WAIT_TIMEOUT||
           envelope.FrameSize>NativeStageOverhead+NativeStageMaxCore+NativeStageMaxUninstaller)
            Detail::Fail(L"Invalid or abandoned detached offer",ERROR_INVALID_DATA);
        auto frameSize=static_cast<std::size_t>(envelope.FrameSize);
        View view{::MapViewOfFile(section.Value,FILE_MAP_READ,0,0,sizeof(envelope)+frameSize)};
        if(!view.Address)Detail::Fail(L"Cannot map the protected detached payload");
        auto parsed=DecodeNativeStagePackage(static_cast<unsigned char const*>(view.Address)+sizeof(envelope),frameSize);
        if(HashNativeStage(parsed.Manifest.data(),parsed.Manifest.size())!=envelope.Authorization.ManifestHash)
            Detail::Fail(L"Detached payload does not match the offer",ERROR_ACCESS_DENIED);
        Lifecycle::WorkerRestart lifecycle(envelope.Authorization);
        try
        {
            ConsumeNativeUpdateStage(envelope.Authorization,envelope.Authorization,
                std::move(parsed.Core),std::move(parsed.Uninstaller),parsed.Signature,HashNativeStage,
                [&](auto const& hash,auto const& signature){return VerifyNativePublisher(pin,hash,signature);},
                [&](auto const& receipt)
                {
                    return lifecycle.Admit(receipt,[&]
                    {
                        if(!::SetEvent(ready.Value))return false;
                        HANDLE waits[]{permit.Value,owner.Value};
                        return ::WaitForMultipleObjects(2,waits,FALSE,PermitBudget)==WAIT_OBJECT_0;
                    },[&](auto const&){return ConfirmStoppedOwner(owner.Value);});
                },[&](auto,auto){return lifecycle.GetState()==Lifecycle::State::OwnerStopped;},
                [&](auto const& binary,auto const& script)
                {
                    auto checkStopped=[&](auto const& service)
                    {
                        if(::WaitForSingleObject(owner.Value,0)!=WAIT_OBJECT_0||!IsStoppedCore(service))
                            Detail::Fail(L"The exact previous owner is no longer confirmed stopped",ERROR_INVALID_STATE);
                    };
                    auto stage=[&](PayloadSlot slot,std::wstring const& target)
                    {
                        auto const& bytes=slot==PayloadSlot::Core?binary:script;
                        Detail::FileHandle destination;
                        destination.value=::CreateFileW(target.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,
                            FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
                        if(destination.value==INVALID_HANDLE_VALUE)Detail::Fail(L"Could not stage the signed Guest Tool member");
                        DWORD written=0;
                        if(!::WriteFile(destination.value,bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr)||
                            written!=bytes.size()||!::FlushFileBuffers(destination.value))
                            Detail::Fail(L"Could not durably stage the signed Guest Tool member");
                    };
                    if(!TryUpgradeExistingGuarded(stage,checkStopped,[&](auto completion,auto const& service)
                    {
                        const auto outcome=completion==OwnedUpdateCompletion::Applied?
                            Lifecycle::Outcome::Applied:Lifecycle::Outcome::PriorRestored;
                        if(!lifecycle.Finish(outcome,[&](auto const&)
                        {
                            checkStopped(service);
                            return true;
                        },[&]{Detail::Start(service);return true;}))
                            Detail::Fail(L"Native maintenance restart was not confirmed",ERROR_INVALID_STATE);
                    }))
                        (void)lifecycle.Finish(Lifecycle::Outcome::Unused,
                            [](auto const&){return false;},[]{return false;});
                });
        }
        catch(...)
        {
            // The apply path throws after a verified rollback. Keep its
            // distinct final status and never spend another restart.
            if(lifecycle.GetState()==Lifecycle::State::OwnerStopped)
                (void)lifecycle.Finish(Lifecycle::Outcome::RecoveryUnconfirmed,
                    [](auto const&){return false;},[]{return false;});
        }
        return lifecycle.GetState();
    }
}
#endif
