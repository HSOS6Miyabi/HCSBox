// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsHostedSystemModel.h"
#include "HcsHostedRecoveryPolicy.h"
#include "HcsLayerStore.h"

namespace NanaBox::HostedSystems
{
// All callers hold HcsLayers::Store's exclusive lock. Publish precedes any
// native child or guest mount mutation. Observation alone never releases a
// provider; explicit recovery can continue an exact, recorded cleanup.
class Dependencies
{
    Json Value;
    static void Validate(Json const& value)
    {
        Fields(value,{"Version","Revision","Children"});
        if(value.at("Version")!=1||!value.at("Children").is_array()||value.at("Children").size()>4096)
            throw winrt::hresult_invalid_argument();
        (void)HcsLayers::Unsigned(value.at("Revision"));std::set<std::string> children;
        for(auto const& item:value.at("Children"))
        {
            Fields(item,{"ChildId","ChildEpoch","Parent","IntentId","Action","Phase","Resources","MountReceiptId"});
            if(!children.emplace(Id(item.at("ChildId"))).second)throw winrt::hresult_invalid_argument();
            (void)Id(item.at("ChildEpoch"));(void)Id(item.at("IntentId"));
            (void)ParentIdentity::ReadProtected(item.at("Parent"));
            auto action=item.at("Action").get<std::string>(),phase=item.at("Phase").get<std::string>();
            if(action!="Attach"&&action!="Create"&&action!="Start"&&!IsHostedReleaseAction(action))throw winrt::hresult_invalid_argument();
            if(phase!="Pending"&&phase!="Uncertain"&&phase!="Live"&&phase!="Absent"&&phase!="Cleaning"&&phase!="Released")throw winrt::hresult_invalid_argument();
            if(!item.at("Resources").is_array()||item.at("Resources").empty()||item.at("Resources").size()>256)
                throw winrt::hresult_invalid_argument();
            std::set<std::string> resources;
            for(auto const& id:item.at("Resources"))if(!resources.emplace(Id(id)).second)throw winrt::hresult_invalid_argument();
            if(item.at("MountReceiptId")!="")(void)Id(item.at("MountReceiptId"));
            if (phase == "Released" && (!IsHostedReleaseAction(action) || item.at("MountReceiptId") != ""))
                throw winrt::hresult_invalid_argument(L"Invalid hosted child release receipt.");
            if (phase == "Cleaning" && (!IsHostedReleaseAction(action) || item.at("MountReceiptId") == ""))
                throw winrt::hresult_invalid_argument(L"Invalid hosted child cleanup intent.");
            if (action == "CancelAttach" && phase != "Released" &&
                (!CanResumeHostedRelease(action,phase) || item.at("MountReceiptId") == ""))
                throw winrt::hresult_invalid_argument(L"Invalid pre-create mount cleanup intent.");
        }
    }
    Json& Find(std::string const& child)
    {
        for(auto& item:Value["Children"])if(item.at("ChildId")==child)return item;
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    }
    void Advance()
    {
        auto revision=HcsLayers::Unsigned(Value.at("Revision"));
        if(revision==UINT64_MAX)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));
        Value["Revision"]=revision+1;
    }
public:
    explicit Dependencies(Json value={{"Version",1},{"Revision",0},{"Children",Json::array()}}):Value(std::move(value))
    {Validate(Value);}
    static Dependencies Read(HcsLayers::Store& store)
    {
        auto path=store.RootPath()/L"hosted-system-dependencies.json";
        if(::GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES)
        {auto error=::GetLastError();if(error==ERROR_FILE_NOT_FOUND)return Dependencies();winrt::throw_hresult(HRESULT_FROM_WIN32(error));}
        return Dependencies(Json::parse(RuntimeStorage::ReadProtectedText(path,4*1024*1024)));
    }
    void Publish(HcsLayers::Store& store)const
    {Validate(Value);store.WriteMetadata(store.RootPath()/L"hosted-system-dependencies.json",Value);}
    Json const& Snapshot()const noexcept{return Value;}
    // Native parent mutation (stop/save/restore/delete/replacement) must call
    // this under the same lock held through its durable lifecycle intent.
    void RequireParentQuiescent(std::string const& managedId)const
    {
        for(auto const& child:Value.at("Children"))if(child.at("Parent").at("ManagedId")==managedId&&child.at("Phase")!="Released")
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),
                L"Stop and delete dependent hosted containers, then release their guest mounts before changing the parent VM.");
    }
    std::string Attach(ParentIdentity const& parent,std::string const& child,std::string const& epoch,
        std::vector<std::string> const& resources)
    {
        parent.Validate();(void)Id(child);(void)Id(epoch);
        // Replacement is allowed only after exact absence + mount release was
        // committed, and only with a fresh child epoch. The container catalog
        // retains the prior operation journal; old epoch/intent cannot replay.
        auto& children=Value["Children"];
        for(auto entry=children.begin();entry!=children.end();++entry)if(entry->at("ChildId")==child)
        {
            if(entry->at("Phase")!="Released"||entry->at("ChildEpoch")==epoch)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
            children.erase(entry);break;
        }
        auto nonce=HcsNamespaceIdentity::NewKernelId();Advance();
        Value["Children"].push_back({{"ChildId",child},{"ChildEpoch",epoch},{"Parent",parent.Describe()},
            {"IntentId",nonce},{"Action","Attach"},{"Phase","Pending"},{"Resources",resources},{"MountReceiptId",""}});
        Validate(Value);return nonce;
    }
    std::string Begin(std::string const& child,std::string const& epoch,ParentIdentity const& parent,std::string const& action)
    {
        if(action!="Create"&&action!="Start"&&action!="Stop"&&action!="Delete")throw winrt::hresult_invalid_argument();
        auto& item=Find(child);
        if(item.at("ChildEpoch")!=epoch||!ParentIdentity::ReadProtected(item.at("Parent")).Same(parent))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if(item.at("Phase")=="Pending"||item.at("Phase")=="Uncertain"||item.at("Phase")=="Cleaning"||item.at("Phase")=="Released")
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        auto nonce=HcsNamespaceIdentity::NewKernelId();Advance();
        item["IntentId"]=nonce;item["Action"]=action;item["Phase"]="Pending";return nonce;
    }
    std::string BeginCancelAttach(std::string const& child,std::string const& epoch,
        ParentIdentity const& parent,std::string const& attachIntent)
    {
        auto& item=Find(child);
        if(item.at("ChildEpoch")!=epoch||item.at("IntentId")!=attachIntent||
            !ParentIdentity::ReadProtected(item.at("Parent")).Same(parent))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if(!IsStagedMountIntent(item.at("Action").get<std::string>(),item.at("Phase").get<std::string>()))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
        (void)Id(item.at("MountReceiptId"));
        auto nonce=HcsNamespaceIdentity::NewKernelId();Advance();
        item["IntentId"]=nonce;item["Action"]="CancelAttach";item["Phase"]="Pending";return nonce;
    }
    bool ResumeRelease(std::string const& child, std::string const& epoch,
        ParentIdentity const& parent, std::string const& nonce)
    {
        auto& item=Find(child);
        if (item.at("ChildEpoch") != epoch || item.at("IntentId") != nonce ||
            !ParentIdentity::ReadProtected(item.at("Parent")).Same(parent))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if (!CanResumeHostedRelease(item.at("Action").get<std::string>(), item.at("Phase").get<std::string>()))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
        (void)Id(item.at("MountReceiptId"));
        if(item.at("Phase")=="Cleaning")return false;
        Advance();item["Phase"]="Pending";return true;
    }
    bool BeginCleanup(std::string const& child,std::string const& nonce)
    {
        auto& item=Find(child);
        if(item.at("IntentId")!=nonce||!IsHostedReleaseAction(item.at("Action").get<std::string>()))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        (void)Id(item.at("MountReceiptId"));
        if(item.at("Phase")=="Cleaning")return false;
        if(item.at("Phase")!="Pending")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
        Advance();item["Phase"]="Cleaning";return true;
    }
    void BindMountReceipt(std::string const& child,std::string const& nonce,std::string const& receipt)
    {
        (void)Id(receipt);auto& item=Find(child);
        if(item.at("IntentId")!=nonce||item.at("Phase")!="Pending"||item.at("MountReceiptId")!="")
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        Advance();item["MountReceiptId"]=receipt;
    }
    Json const& Child(std::string const& child)const
    {
        for(auto const& item:Value.at("Children"))if(item.at("ChildId")==child)return item;
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    }
    void MarkUncertain(std::string const& child,std::string const& nonce)
    {
        auto& item=Find(child);if(item.at("IntentId")!=nonce)throw winrt::hresult_access_denied();
        // A possible provider mutation never falls back to the pre-cleanup
        // phase, even if a checked native result has not arrived.
        if(item.at("Phase")=="Cleaning")return;
        Advance();item["Phase"]="Uncertain";
    }
    void Complete(std::string const& child,std::string const& nonce,bool exactChildAbsent,
        bool guestMountsReleased,std::string const& mountReceipt)
    {
        auto& item=Find(child);
        if(item.at("IntentId")!=nonce||
            (item.at("Phase")!="Pending"&&!(guestMountsReleased&&item.at("Phase")=="Cleaning")))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if(guestMountsReleased&&(!exactChildAbsent||!IsHostedReleaseAction(item.at("Action").get<std::string>())))throw winrt::hresult_access_denied();
        if(!guestMountsReleased)(void)Id(mountReceipt);
        Advance();item["MountReceiptId"]=guestMountsReleased?"":mountReceipt;
        item["Phase"]=guestMountsReleased?"Released":exactChildAbsent?"Absent":"Live";
    }
    // Observation preserves the original nonce and mount receipt. A settled
    // dependency can outlive a failed write of the outer container catalog.
    bool RecoverObserved(std::string const& child,std::string const& expectedIntent,bool exactChildAbsent)
    {
        auto& item=Find(child);
        if(item.at("IntentId")!=expectedIntent)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        auto const phase=item.at("Phase").get<std::string>();
        auto result=ClassifyHostedRecovery(item.at("Action").get<std::string>(),phase,exactChildAbsent);
        if(result==RecoveryObservation::Conflict)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
                L"The exact child observation contradicts its protected dependency receipt.");
        if(result==RecoveryObservation::AlreadyReleased||result==RecoveryObservation::CleanupPending)return false;
        auto const next=result==RecoveryObservation::Uncertain?"Uncertain":
            result==RecoveryObservation::Absent?"Absent":"Live";
        if(phase==next)return false;
        Advance();item["Phase"]=next;return true;
    }
};
}
