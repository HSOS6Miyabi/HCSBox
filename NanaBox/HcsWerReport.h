// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Windows.h>
#include <computecore.h>
#include <objbase.h>
#include <bcrypt.h>
#include <winrt/base.h>
#include <Mile.Json.h>
#include "NativeCheckpointRequest.h"
#include <mutex>
#include <set>
#include <map>
#include <array>
#include <chrono>
#include <functional>
#pragma comment(lib,"bcrypt.lib")

namespace NanaBox::HcsWerReports
{
using Json=nlohmann::json;
inline std::uint64_t Number(Json const& item)
{
    if(!item.is_number_integer()||(!item.is_number_unsigned()&&item.get<std::int64_t>()<0))throw winrt::hresult_invalid_argument();
    return item.get<std::uint64_t>();
}
inline void ValidateRequest(Json const& request)
{
    if(!request.is_object()||request.dump().size()>4096||Number(request.at("Version"))!=1)throw winrt::hresult_invalid_argument();
    auto action=request.at("Action").get<std::string>();bool submit=action=="HcsSubmitWerReport"||action=="HcsDismissWerReport";
    if(!submit&&action!="HcsWerReportPlan")throw winrt::hresult_invalid_argument();
    std::set<std::string> fields{"Version","Action","RuntimeId"};
    if(submit)fields.insert({"ExpectedRevision","ReportId","RequestId","Confirm"});
    for(auto const& item:request.items())if(!fields.count(item.key()))throw winrt::hresult_invalid_argument();
    (void)CanonicalNativeCheckpointId(request.at("RuntimeId").get<std::string>());
    if(submit)
    {
        (void)Number(request.at("ExpectedRevision"));
        (void)CanonicalNativeCheckpointId(request.at("ReportId").get<std::string>());
        (void)CanonicalNativeCheckpointId(request.at("RequestId").get<std::string>());
        if(!request.at("Confirm").is_boolean()||!request.at("Confirm").get<bool>())throw winrt::hresult_invalid_argument(L"Confirm this specific WER report first.");
    }
}
inline constexpr char PrivacyNotice[] =
    "Submit the selected VM crash report to Windows Error Reporting (WER). Windows policy may queue or transmit it to Microsoft. "
    "It can contain VM and guest identifiers, OS details, bugcheck parameters, guest crash logs and, when present, a memory dump "
    "that may contain credentials and personal data. NanaBox cannot guarantee local-only processing or recall a submitted report. "
    "No report is submitted until you explicitly confirm this specific report.";

class Api
{
    // SDK computecore.h: synchronous HRESULT WINAPI HcsSubmitWerReport(PCWSTR).
    using Submit=decltype(&::HcsSubmitWerReport);
    HMODULE Module=nullptr;Submit Function=nullptr;
public:
    Api()noexcept
    {
        Module=::LoadLibraryExW(L"computecore.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(Module)Function=reinterpret_cast<Submit>(::GetProcAddress(Module,"HcsSubmitWerReport"));
    }
    ~Api(){if(Module)::FreeLibrary(Module);}
    Api(Api const&)=delete;Api& operator=(Api const&)=delete;
    bool Available()const noexcept{return Function!=nullptr;}
    HRESULT Invoke(std::wstring const& document)const noexcept
    {return Function?Function(document.c_str()):HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);}
};
// In-process construction seam for isolated lifecycle/native-call tests. IPC
// never selects these functions; production defaults call the verified API.
struct Dependencies
{
    std::function<std::chrono::steady_clock::time_point()> Now=[](){return std::chrono::steady_clock::now();};
    std::function<bool()> Available=[](){Api api;return api.Available();};
    std::function<HRESULT(std::wstring const&)> Submit=[](std::wstring const& document){Api api;return api.Invoke(document);};
};

// One runtime epoch owns this object. Only Observe is callable from the HCS
// callback; Execute runs on the authenticated serialized runtime owner queue.
// Documents are never accepted from IPC, persisted, logged or returned to UI.
class OwnerReport
{
    std::string KernelId,Epoch,ReportId,Document;
    Dependencies Backend;
    std::uint64_t Revision=0;
    bool HasDump=false,HasGuestLog=false,Attempted=false;
    bool CrashInitiated=false;
    std::chrono::steady_clock::time_point PendingDeadline{};
    mutable std::mutex Mutex;
    struct Receipt{Json Payload,Result;};
    std::map<std::string,Receipt> Receipts;
    std::set<std::array<unsigned char,32>> ConsumedReports;
    static std::array<unsigned char,32> Fingerprint(std::string const& document)
    {
        std::array<unsigned char,32> value{};
        auto status=::BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,
            reinterpret_cast<PUCHAR>(const_cast<char*>(document.data())),static_cast<ULONG>(document.size()),value.data(),static_cast<ULONG>(value.size()));
        if(status<0)throw winrt::hresult_error(E_FAIL,L"Unable to bind the crash report fingerprint.");
        return value;
    }
    static std::string NewId()
    {GUID id{};winrt::check_hresult(::CoCreateGuid(&id));return CanonicalNativeCheckpointId(winrt::to_string(winrt::to_hstring(winrt::guid(id))));}
public:
    explicit OwnerReport(std::string kernelId):KernelId(std::move(kernelId)){}
    OwnerReport(std::string kernelId,std::string epoch,Dependencies dependencies={}):
        KernelId(std::move(kernelId)),Epoch(CanonicalNativeCheckpointId(std::move(epoch))),Backend(std::move(dependencies))
    {if(!Backend.Now||!Backend.Available||!Backend.Submit)throw winrt::hresult_invalid_argument();}
    void BindRuntime(std::string const& epoch)
    {
        auto canonical=CanonicalNativeCheckpointId(epoch);std::lock_guard<std::mutex> lock(Mutex);
        if(!Epoch.empty()&&Epoch!=canonical)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        Epoch=std::move(canonical);
    }
    OwnerReport(OwnerReport const&)=delete;OwnerReport& operator=(OwnerReport const&)=delete;
    bool HasRetainedReport()const noexcept
    {std::lock_guard<std::mutex> lock(Mutex);return (!Document.empty()&&!Attempted)||Backend.Now()<PendingDeadline;}
    void ObserveInitiated()noexcept
    {
        std::lock_guard<std::mutex> lock(Mutex);
        // A repeated initiation notification cannot extend the grace period.
        // The callback closure and its report owner bind this to one epoch.
        if(!CrashInitiated)
        {CrashInitiated=true;PendingDeadline=Backend.Now()+std::chrono::seconds(30);}
    }
    void Observe(winrt::hstring const& eventData)noexcept
    {
        try
        {
            // A genuine HcsEventSystemCrashReport is the sole input source.
            // Bound memory and reject another system's event. Do not open its
            // dump path or parse guest log contents; WER owns submission.
            if(eventData.empty()||eventData.size()>1024*1024)return;
            auto document=winrt::to_string(eventData);auto value=Json::parse(document);
            if(!value.is_object()||value.value("SystemId",std::string())!=KernelId)return;
            bool dump=false;
            if(value.contains("WindowsCrashInfo"))
            {
                auto const& info=value.at("WindowsCrashInfo");
                if(!info.is_object())return;
                if(info.contains("DumpFile"))
                {
                    if(!info.at("DumpFile").is_string())return;
                    dump=!info.at("DumpFile").get_ref<std::string const&>().empty();
                    if(dump&&info.value("FinalPhase",std::string())!="Complete")return;
                }
            }
            document=value.dump();auto fingerprint=Fingerprint(document);auto id=NewId();std::lock_guard<std::mutex> lock(Mutex);
            PendingDeadline={};
            if(ConsumedReports.count(fingerprint))return;
            if(Document==document)return; // Repeated notifications cannot re-arm a consumed report.
            if(Revision==UINT64_MAX)return;
            Document=std::move(document);ReportId=std::move(id);HasDump=dump;HasGuestLog=value.contains("CrashLog");Attempted=false;++Revision;
        }
        catch(...){} // Never propagate malformed event data through HCS.
    }
    Json Execute(Json const& request)
    {
        ValidateRequest(request);
        auto action=request.at("Action").get<std::string>();bool submit=action!="HcsWerReportPlan",dismiss=action=="HcsDismissWerReport";
        if(CanonicalNativeCheckpointId(request.at("RuntimeId").get<std::string>())!=Epoch)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        bool available=Backend.Available();std::unique_lock<std::mutex> lock(Mutex);
        if(!submit)return {{"Version",1},{"Success",true},{"RuntimeId",Epoch},{"Revision",Revision},{"ReportId",ReportId},
            {"Available",available},{"ReportAvailable",!Document.empty()},{"CanSubmit",available&&!Document.empty()&&!Attempted&&Receipts.size()<64&&Revision<UINT64_MAX},
            {"Attempted",Attempted},{"ContainsMemoryDump",HasDump},{"ContainsGuestLog",HasGuestLog},{"RequiresConfirmation",true},
            {"WaitingForCrashReport",Backend.Now()<PendingDeadline},{"CrashReportGraceSeconds",30},
            {"AutomaticSubmission",false},{"Destination","Windows Error Reporting; Microsoft according to Windows policy"},{"PrivacyNotice",PrivacyNotice}};
        auto report=CanonicalNativeCheckpointId(request.at("ReportId").get<std::string>());
        auto id=CanonicalNativeCheckpointId(request.at("RequestId").get<std::string>());
        auto revision=Number(request.at("ExpectedRevision"));
        if(!request.at("Confirm").is_boolean()||!request.at("Confirm").get<bool>())throw winrt::hresult_invalid_argument(L"Confirm this specific WER report first.");
        if(auto found=Receipts.find(id);found!=Receipts.end())
        {
            if(found->second.Payload!=request)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            auto result=found->second.Result;result["Duplicate"]=true;return result;
        }
        if(!dismiss&&!available)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"This Windows build does not export HcsSubmitWerReport.");
        if(revision!=Revision||report!=ReportId)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if(Document.empty()||Attempted)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
        if(Receipts.size()>=64||Revision==UINT64_MAX)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_LOG_FULL));
        if(dismiss)
        {
            Json result={{"Version",1},{"Success",true},{"RuntimeId",Epoch},{"ReportId",report},{"RequestId",id},
                {"Attempted",false},{"Dismissed",true},{"Revision",Revision+1}};
            ConsumedReports.insert(Fingerprint(Document));Receipts.emplace(id,Receipt{request,result});Document.clear();ReportId.clear();HasDump=false;HasGuestLog=false;++Revision;
            return result;
        }
        // Consume confirmation before native entry, including failures and lost
        // replies. Never retry a report automatically, even after an error.
        auto encoded=std::wstring(winrt::to_hstring(Document));
        auto fingerprint=Fingerprint(Document);
        Json result={{"Version",1},{"Success",false},{"RuntimeId",Epoch},{"ReportId",report},{"RequestId",id},
            {"Attempted",true},{"Completed",false},{"SubmissionOutcome","Pending"},{"DeliveryConfirmed",false}};
        ConsumedReports.insert(fingerprint);Receipts.emplace(id,Receipt{request,result});Attempted=true;++Revision;lock.unlock();
        HRESULT status=Backend.Submit(encoded);
        lock.lock();auto& receipt=Receipts.at(id).Result;
        receipt["Success"]=SUCCEEDED(status);receipt["Completed"]=true;receipt["Code"]=static_cast<std::int32_t>(status);
        receipt["SubmissionOutcome"]=SUCCEEDED(status)?"AcceptedByWer":"NativeErrorNoAutomaticRetry";receipt["Revision"]=Revision;
        return receipt;
    }
};
}
