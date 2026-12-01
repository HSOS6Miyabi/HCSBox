// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include <objbase.h>
#include "HcsGuestCrashManager.h"
#include <iostream>

namespace
{
    using Json=nlohmann::json;
    constexpr char Runtime[]="7efbde62-2e81-4e34-90ac-25d9f7a96f81";
    unsigned Checks=0,Failures=0;
    void Check(bool value,char const* name){++Checks;if(!value){++Failures;std::cerr<<"FAIL: "<<name<<'\n';}}
    template<class F> bool Throws(F&& action){try{action();return false;}catch(...){return true;}}
    struct Counters {int query=0,prepare=0,submit=0,wait=0,result=0,destroyOperation=0;};
    struct FakeOperation final:NanaBox::HcsGuestCrash::CrashOperation
    {
        Counters& c;HRESULT submitResult=S_OK,waitResult=S_OK,resultResult=S_OK;
        explicit FakeOperation(Counters& value):c(value){}
        ~FakeOperation()override{++c.destroyOperation;}
        HRESULT Submit()override{++c.submit;return submitResult;}
        HRESULT Wait(DWORD)override{++c.wait;return waitResult;}
        HRESULT Result()override{++c.result;return resultResult;}
    };
    struct FakeDependencies final:NanaBox::HcsGuestCrash::Dependencies
    {
        Counters& c;bool supported=true;std::string runtime=Runtime,name="vm";std::string state="Running";
        HRESULT submitResult=S_OK,waitResult=S_OK,resultResult=S_OK;
        explicit FakeDependencies(Counters& value):c(value){}
        bool CrashExportPresent()const override{return supported;}
        Json Query()override{++c.query;return {{"SystemType","VirtualMachine"},{"RuntimeId",runtime},{"Id",name},{"State",state}};}
        std::unique_ptr<NanaBox::HcsGuestCrash::CrashOperation> Prepare()override
        {++c.prepare;auto result=std::make_unique<FakeOperation>(c);result->submitResult=submitResult;result->waitResult=waitResult;result->resultResult=resultResult;return result;}
    };
    NanaBox::HcsGuestCrash::Request Request(NanaBox::HcsGuestCrash::Action action,
        std::uint64_t revision=0,bool confirmed=true,std::string runtime=Runtime)
    {return {action,std::move(runtime),revision,confirmed};}
    std::unique_ptr<FakeDependencies> Deps(Counters& c){return std::make_unique<FakeDependencies>(c);}
}

int main()
{
    using NanaBox::HcsGuestCrash::Action;using NanaBox::HcsGuestCrash::OwnedManager;
    {
        Counters c;OwnedManager manager("vm",Runtime,Deps(c));
        auto inspect=manager.Execute(Request(Action::Inspect));
        Check(inspect["CrashExportPresent"]==true&&inspect["State"]=="Running"&&inspect["Submitted"]==false,
            "injected manager reports runtime/export and inspection is non-submitting");
        Check(c.prepare==0&&c.submit==0&&c.wait==0,"inspection never prepares or submits an operation");
        auto result=manager.Execute(Request(Action::Crash,0,true));
        Check(result["Success"]==true&&result["Submitted"]==true&&result["Revision"]==1,
            "confirmed current revision performs one injected operation");
        Check(c.prepare==1&&c.submit==1&&c.wait==1,"single accepted request reaches injected backend once");
        Check(Throws([&]{(void)manager.Execute(Request(Action::Crash,0,true));}),"replay with stale revision is rejected");
        Check(Throws([&]{(void)manager.Execute(Request(Action::Crash,1,true));}),"second submit at fresh revision is rejected after consumption");
        Check(c.prepare==1&&c.submit==1,"rejected replays do not prepare or submit again");
        (void)manager.Execute(Request(Action::Inspect,1));
        Check(c.result==1,"inspection can read completion result without resubmitting");
    }
    {
        Counters c;OwnedManager manager("vm",Runtime,Deps(c));
        Check(Throws([&]{(void)manager.Execute(Request(Action::Crash,0,true,"aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa"));}),
            "wrong runtime identity is rejected");
        Check(Throws([&]{(void)manager.Execute(Request(Action::Crash,1,true));}),"stale revision is rejected");
        Check(Throws([&]{(void)manager.Execute(Request(Action::Crash,0,false));}),"unconfirmed typed request is rejected");
        Check(c.prepare==0&&c.submit==0,"identity/revision/confirmation rejects before operation preparation");
    }
    {
        Counters c;auto dependencies=Deps(c);dependencies->state="Stopped";OwnedManager manager("vm",Runtime,std::move(dependencies));
        Check(Throws([&]{(void)manager.Execute(Request(Action::Crash));}),"non-running guest is rejected");
        Check(c.prepare==0&&c.submit==0,"non-running rejection does not prepare operation");
    }
    {
        Counters c;auto dependencies=Deps(c);dependencies->supported=false;OwnedManager manager("vm",Runtime,std::move(dependencies));
        Check(Throws([&]{(void)manager.Execute(Request(Action::Crash));}),"missing crash capability rejects request");
        Check(c.prepare==0&&c.submit==0,"unsupported path never prepares/submits native operation");
    }
    {
        Counters c;auto dependencies=Deps(c);dependencies->submitResult=E_FAIL;OwnedManager manager("vm",Runtime,std::move(dependencies));
        auto result=manager.Execute(Request(Action::Crash));
        Check(result["Success"]==false&&result["Submitted"]==true&&result["Revision"]==1,
            "submit failure remains consumed and outcome uncertain");
        Check(c.wait==0,"failed submit does not wait");
        Check(Throws([&]{(void)manager.Execute(Request(Action::Crash,1,true));}),"submit failure cannot authorize retry");
        Check(c.prepare==1&&c.submit==1,"submit failure is not replayed");
    }
    {
        Counters c;auto dependencies=Deps(c);dependencies->waitResult=HRESULT_FROM_WIN32(ERROR_TIMEOUT);OwnedManager manager("vm",Runtime,std::move(dependencies));
        auto result=manager.Execute(Request(Action::Crash));
        Check(result["Success"]==false&&result["Submitted"]==true,"timeout after submit is reported as uncertain");
        Check(Throws([&]{(void)manager.Execute(Request(Action::Crash,1,true));}),"timeout cannot authorize retry");
        Check(c.prepare==1&&c.submit==1&&c.wait==1,"timed-out operation is not resubmitted");
    }
    {
        Counters c;auto dependencies=Deps(c);dependencies->runtime="aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";
        Check(Throws([&]{OwnedManager manager("vm",Runtime,std::move(dependencies));}),"constructor rejects a mismatched queried runtime before use");
        Check(c.prepare==0&&c.submit==0,"constructor identity rejection performs no crash operation");
    }
    {
        Counters c;
        {OwnedManager manager("vm",Runtime,Deps(c));(void)manager.Execute(Request(Action::Crash));}
        Check(c.destroyOperation==1,"manager destruction releases the injected pending operation exactly once");
    }
    std::cout<<"HcsGuestCrash production mock manager: "<<Checks<<" checks, "<<Failures<<" failures; injected backend only.\n";
    return Failures?1:0;
}
