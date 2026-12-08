// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include <windows.h>
#include <winrt/base.h>
#include "HcsProcessRequest.h"
#include <cstdint>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    using NanaBox::HcsWorkflows::ParseProcessRequest;
    using NanaBox::HcsWorkflows::ProcessAction;
    using NanaBox::HcsWorkflows::ProcessRequest;
    using NanaBox::HcsWorkflows::HasProcessCreationTimestamp;
    using Json=nlohmann::json;
    int Checks=0,Failures=0;
    void Check(bool condition,char const* name)
    {++Checks;if(condition)return;++Failures;std::cerr<<"FAIL: "<<name<<'\n';}
    template<class F>bool Rejects(F&& f){try{f();return false;}catch(...){return true;}}

    struct FakeApi
    {
        int OpenCalls=0,CloseCalls=0;
        DWORD LastAccess=0,LastPid=0;
        void* OpenedHandle=reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x1234));
        void* SetCallback=nullptr;
        std::function<void()> OnOpen;
        HRESULT Open(void*,DWORD pid,DWORD access,void** output)
        {
            ++OpenCalls;LastPid=pid;LastAccess=access;*output=OpenedHandle;
            if(OnOpen)OnOpen();return S_OK;
        }
        void Close(void*){++CloseCalls;}
    };
    struct FakeCallback{void Attach(void*,void*){}};
    struct FakeSession
    {
        FakeApi* Functions=nullptr;void* Handle=nullptr;DWORD Pid=0;
        std::string Id,RequestId,CreateTimestamp;bool ControlOnly=false,Exited=false;
        HRESULT CreationStatus=E_PENDING,StreamStatus=E_PENDING;bool Created=false,Ready=false,Released=false;
        FakeCallback Callback;
    };

    struct FakeManager
    {
        using Session=FakeSession;
        FakeApi Functions;void* System=reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x4321));
        std::map<std::string,std::unique_ptr<Session>> Sessions;
        Json Inventory;int InventoryCalls=0,PropertyCalls=0;unsigned NextId=0;
        explicit FakeManager(Json inventory):Inventory(std::move(inventory)){}
        static void StaleProcess(){throw std::runtime_error("stale process");}
        Json ProcessInventory(){++InventoryCalls;return Inventory;}
        static void Poll(Session&){}
        std::string NewId(){return "session-"+std::to_string(++NextId);}
        Json Summary(Session& session)
        {Poll(session);return {{"SessionId",session.Id},{"ProcessId",session.Pid},{"ControlOnly",session.ControlOnly},
            {"StreamsAvailable",false},{"CreateTimestamp",session.CreateTimestamp}};}
        Json QueryProcessHandle(void* handle,DWORD pid)
        {
            ++PropertyCalls;if(handle!=Functions.OpenedHandle)StaleProcess();
            return {{"ProcessId",pid},{"Exited",false}};
        }
        void RequireCurrentAttachedSession(Session const& session)
        {
            RequireCurrentProcess(session.Pid,session.CreateTimestamp);
            if(QueryProcessHandle(session.Handle,session.Pid).value("Exited",false))StaleProcess();
        }
        void RequireControlOnlyIo(Session const& session,ProcessAction action)
        {
            if(session.ControlOnly&&(action==ProcessAction::Read||action==ProcessAction::Write||
                action==ProcessAction::CloseInput||action==ProcessAction::Resize))
                throw std::runtime_error("attached process has no original I/O streams");
        }

        // EXTRACTED_PRODUCTION_METHODS
    };

    std::string const Timestamp="2026-12-09T12:34:56.1234567Z";
    Json Request(std::string action="AttachExisting")
    {
        return {{"Version",1},{"Action",std::move(action)},
            {"ExpectedRuntimeId","00000000-0000-4000-8000-000000000001"},
            {"ProcessId",42},{"CreateTimestamp",Timestamp},{"Confirmed",true}};
    }
    Json Inventory(std::string timestamp=Timestamp)
    {return Json::array({Json{{"ProcessId",42},{"CreateTimestamp",std::move(timestamp)}}});}

    void TestParserPositiveAndFailClosed()
    {
        auto parsed=ParseProcessRequest(Request());
        Check(parsed.Action==ProcessAction::AttachExisting&&parsed.ProcessId==42&&
            parsed.CreateTimestamp==Timestamp&&parsed.Confirmed,"current timestamp and explicit confirmation parse for attach");
        auto missing=Request();missing.erase("Confirmed");
        Check(Rejects([&]{(void)ParseProcessRequest(missing);}),"omitted confirmation rejects attach");
        auto unconfirmed=Request();unconfirmed["Confirmed"]=false;
        Check(Rejects([&]{(void)ParseProcessRequest(unconfirmed);}),"false confirmation rejects attach");
        for(auto const& timestamp:std::vector<std::string>{"","0000-00-00T00:00:00Z","0001-01-01T00:00:00Z",
            "1601-01-01T00:00:00Z","1970-01-01T00:00:00Z","2026-13-09T12:34:56Z"})
        {
            auto request=Request();request["CreateTimestamp"]=timestamp;
            Check(Rejects([&]{(void)ParseProcessRequest(request);}),"default or malformed process timestamp rejects attach");
        }
        auto withStdio=Request();withStdio["StdoutOffset"]=0;
        Check(Rejects([&]{(void)ParseProcessRequest(withStdio);}),"attach request rejects stream fields");
    }

    void TestStableIdentityAndRetainedHandle()
    {
        FakeManager manager(Inventory());auto request=ParseProcessRequest(Request());
        auto attached=manager.AttachExisting(request);
        Check(manager.InventoryCalls==2,"attach verifies PID and timestamp before and after opening");
        Check(manager.Functions.OpenCalls==1&&manager.Functions.LastAccess==GENERIC_ALL&&manager.Functions.LastPid==42,
            "attach opens the selected PID once with control rights");
        Check(manager.PropertyCalls==1&&manager.Sessions.size()==1,"opened handle properties are checked before retaining the session");
        auto& session=*manager.Sessions.at(attached.at("SessionId").get<std::string>());
        Check(session.Handle==manager.Functions.OpenedHandle&&session.ControlOnly&&attached.at("ControlOnly")==true&&
            attached.at("StreamsAvailable")==false,"the verified same handle is retained as a control-only session");

        auto attachedAgain=manager.AttachExisting(request);
        Check(manager.Functions.OpenCalls==1&&manager.Sessions.size()==1&&
            attachedAgain.at("SessionId")==attached.at("SessionId"),
            "repeated attachment reuses the existing verified handle instead of reopening the PID");
        Check(manager.Functions.CloseCalls==0,"successful attach keeps its handle owned by the session");
    }

    void TestControlOnlyStreamsRejected()
    {
        FakeSession session;session.ControlOnly=true;
        for(auto action:{ProcessAction::Read,ProcessAction::Write,ProcessAction::CloseInput,ProcessAction::Resize})
            Check(Rejects([&]{FakeManager manager(Inventory());manager.RequireControlOnlyIo(session,action);}),
                "control-only attached session rejects every stdio/console action");
        for(auto action:{ProcessAction::QuerySession,ProcessAction::Signal,ProcessAction::Terminate,ProcessAction::Release})
            Check(!Rejects([&]{FakeManager manager(Inventory());manager.RequireControlOnlyIo(session,action);}),
                "control-only attached session retains non-I/O control actions");
    }
}

int main()
{
    try
    {
        TestParserPositiveAndFailClosed();
        TestStableIdentityAndRetainedHandle();
        TestControlOnlyStreamsRejected();
    }
    catch(std::exception const& error){++Failures;std::cerr<<"UNEXPECTED: "<<error.what()<<'\n';}
    std::cout<<"HCS process reattach headless checks: "<<Checks<<" checks, "<<Failures<<" failures\n";
    return Failures?1:0;
}
