// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "HcsGuestCrashRequest.h"
#include <iostream>

namespace
{
    using Json=nlohmann::json;
    constexpr char Runtime[]="7efbde62-2e81-4e34-90ac-25d9f7a96f81";
    unsigned Checks=0,Failures=0;
    void Check(bool value,char const* name){++Checks;if(!value){++Failures;std::cerr<<"FAIL: "<<name<<'\n';}}
    template<class F> bool Throws(F&& action){try{action();return false;}catch(...){return true;}}
    Json Inspect(){return {{"Version",1},{"Action","Inspect"},{"ExpectedRuntimeId",Runtime}};}
    Json Crash(){return {{"Version",1},{"Action","Crash"},{"ExpectedRuntimeId",Runtime},
        {"ExpectedRevision",8},{"ConfirmGuestCrash",true}};}
}

int main()
{
    using NanaBox::HcsGuestCrash::Action;
    using NanaBox::HcsGuestCrash::Parse;
    auto inspect=Parse(Inspect());
    Check(inspect.Operation==Action::Inspect&&inspect.RuntimeId==Runtime&&!inspect.Confirmed,
        "production parser accepts typed Inspect bound to expected runtime");
    auto crash=Parse(Crash());
    Check(crash.Operation==Action::Crash&&crash.RuntimeId==Runtime&&crash.ExpectedRevision==8&&crash.Confirmed,
        "production parser accepts explicitly confirmed revision-bound Crash request");

    auto alternate=Crash();alternate["ExpectedRuntimeId"]="{7EFBDE62-2E81-4E34-90AC-25D9F7A96F81}";
    Check(Parse(alternate).RuntimeId==Runtime,"production parser canonicalizes braced uppercase runtime GUID");
    auto negative=Crash();negative["ExpectedRevision"]=-1;
    Check(Throws([&]{(void)Parse(negative);}),"negative revision rejected");
    auto fractional=Crash();fractional["ExpectedRevision"]=8.5;
    Check(Throws([&]{(void)Parse(fractional);}),"fractional revision rejected");
    auto stringRevision=Crash();stringRevision["ExpectedRevision"]="8";
    Check(Throws([&]{(void)Parse(stringRevision);}),"string revision rejected");
    auto unconfirmed=Crash();unconfirmed["ConfirmGuestCrash"]=false;
    Check(Throws([&]{(void)Parse(unconfirmed);}),"false dangerous-action confirmation rejected");
    auto badConfirmation=Crash();badConfirmation["ConfirmGuestCrash"]=1;
    Check(Throws([&]{(void)Parse(badConfirmation);}),"non-boolean dangerous-action confirmation rejected");
    auto zeroRuntime=Inspect();zeroRuntime["ExpectedRuntimeId"]="00000000-0000-0000-0000-000000000000";
    Check(Throws([&]{(void)Parse(zeroRuntime);}),"zero runtime identity rejected");
    auto malformedRuntime=Inspect();malformedRuntime["ExpectedRuntimeId"]="not-a-guid";
    Check(Throws([&]{(void)Parse(malformedRuntime);}),"malformed runtime identity rejected");
    auto extra=Crash();extra["NativeHandle"]=123;
    Check(Throws([&]{(void)Parse(extra);}),"unexpected native capability field rejected");
    auto wrongVersion=Inspect();wrongVersion["Version"]=2;
    Check(Throws([&]{(void)Parse(wrongVersion);}),"unsupported parser version rejected");
    auto huge=Inspect();huge["Padding"]=std::string(4096,'x');
    Check(Throws([&]{(void)Parse(huge);}),"oversized request rejected");

    std::cout<<"HcsGuestCrash production parser: "<<Checks<<" checks, "<<Failures<<" failures; OwnedManager not instantiated.\n";
    return Failures?1:0;
}
