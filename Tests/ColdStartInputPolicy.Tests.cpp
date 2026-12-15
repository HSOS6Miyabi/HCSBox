// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/ColdStartInputPolicy.h"
#ifdef _WIN32
#include "../NanaBox/ColdStartInputs.h"
#endif
#include <iostream>

using namespace NanaBox::DelegatedColdStart;
namespace
{
int checks=0;
void Expect(bool value,char const* label)
{++checks;if(!value)throw std::runtime_error(label);}
template<class F>bool Reject(F&& f)
{try{f();return false;}catch(...){return true;}}
struct Fake
{
    std::map<std::wstring,std::optional<FileIdentity>> files{{
        {L"child",FileIdentity{"child",1}},{L"parent",FileIdentity{"parent",2}},
        {L"root",FileIdentity{"root",3}},{L"no-file",std::nullopt}}};
    std::map<std::wstring,Metadata> meta{{
        {L"child",{DiskSubtype::Differencing,"child-guid","parent-guid",{L"no-file",L"parent"}}},
        {L"parent",{DiskSubtype::Differencing,"parent-guid","root-guid",{L"root"}}},
        {L"root",{DiskSubtype::Fixed,"root-guid","",{}}}}};
    std::map<std::wstring,FileIdentity> selected{{L"child",{"parent",2}},{L"parent",{"root",3}}};
    std::vector<std::wstring> events;
    std::set<std::wstring> untrusted,unstableAbsent;
    std::optional<FileIdentity> Pin(std::wstring const& path,ReferenceRole,bool optional)
    {
        events.push_back(L"pin:"+path);
        if(untrusted.count(path)||unstableAbsent.count(path)||(!optional&&!files.at(path)))
            throw std::runtime_error("object or absence cannot be trusted");
        return files.at(path);
    }
    Metadata Disk(std::wstring const& path)
    {events.push_back(L"disk:"+path);return meta.at(path);}
    std::wstring Locator(std::wstring const&,std::wstring const& raw)
    {if(raw==L"unsupported")throw std::runtime_error("unsafe locator");return raw;}
    FileIdentity ProviderParent(std::wstring const& path)
    {events.push_back(L"provider:"+path);return selected.at(path);}
};
}
int main()
{
    using namespace std::literals;
    Fake f;
    auto chain=WalkChain(f,L"child");
    Expect(chain.size()==3&&chain[2].Identity==FileIdentity{"root",3},"3-level backing chain is followed");
    Expect(f.events==std::vector<std::wstring>{L"pin:child",L"disk:child",L"pin:no-file",L"pin:parent",
        L"pin:parent",L"disk:parent",L"pin:root",L"pin:root",L"disk:root",L"provider:child",L"provider:parent"},
        "never let provider follow before all chain candidates are pinned");
    f=Fake{};auto base=WalkChain(f,L"root");
    Expect(base.size()==1&&f.events.size()==2,"standalone disks require actual native metadata");
    f=Fake{};f.untrusted.insert(L"parent");
    Expect(Reject([&]{(void)WalkChain(f,L"child");})&&f.events.back()==L"pin:parent","untrusted parent stops before provider resolution");
    f=Fake{};f.unstableAbsent.insert(L"no-file");
    Expect(Reject([&]{(void)WalkChain(f,L"child");})&&f.events.back()==L"pin:no-file","absence without protected ancestors rejected");
    f=Fake{};f.meta[L"child"].Candidates.push_back(L"root");
    Expect(Reject([&]{(void)WalkChain(f,L"child");}),"competing existing candidates rejected");
    f=Fake{};f.files[L"same-parent"]=f.files[L"parent"];f.meta[L"child"].Candidates.push_back(L"same-parent");
    Expect(WalkChain(f,L"child").size()==3,"a second locator must resolve to the exact same object");
    f=Fake{};f.meta[L"child"].Candidates={L"no-file"};
    Expect(Reject([&]{(void)WalkChain(f,L"child");}),"no existing parent cannot establish chain");
    f=Fake{};f.meta[L"child"].Candidates={L"unsupported"};
    Expect(Reject([&]{(void)WalkChain(f,L"child");}),"unhandled locator form denied before native follow");
    f=Fake{};f.selected[L"child"]={"parent",72};
    Expect(Reject([&]{(void)WalkChain(f,L"child");}),"provider did not resolve the retained exact file stamp");
    f=Fake{};f.meta[L"parent"].Identifier="wrong";
    Expect(Reject([&]{(void)WalkChain(f,L"child");}),"child native parent GUID must match admitted disk");
    f=Fake{};f.meta[L"parent"].Candidates={L"child"};f.meta[L"parent"].ParentIdentifier="child-guid";
    Expect(Reject([&]{(void)WalkChain(f,L"child");}),"identity cycle rejected");
    Expect(DecodeLocators(L"a\0bb\0\0"sv,false)==std::vector<std::wstring>{L"a",L"bb"},"bounded MULTI_SZ locator decode");
    Expect(DecodeLocators(L"a\0"sv,true)==std::vector<std::wstring>{L"a"},"bounded resolved locator decode");
    Expect(Reject([&]{(void)DecodeLocators(L"a\0bb\0"sv,false);}),"unclosed locator list rejected");
    Expect(Reject([&]{(void)DecodeLocators(L"a"sv,true);}),"short locator buffer rejected");
    Expect(Reject([&]{(void)DecodeLocators(L"\0"sv,true);}),"empty locator rejected");
    Identities used;used.Add({"state",3},ReferenceRole::Vmgs);
    Expect(Reject([&]{used.Add({"state",3},ReferenceRole::Vmrs);}),"state dependencies may not alias");
    used.Add({"parent",2},ReferenceRole::Parent);used.Add({"parent",2},ReferenceRole::Parent);
    Expect(Reject([&]{used.Add({"parent",2},ReferenceRole::Disk);}),"ancestor may not be a writable guest attachment");
    used.Add({"disk",5},ReferenceRole::Disk);
    Expect(Reject([&]{used.Add({"disk",5},ReferenceRole::Optical);}),"no optical/disk role alias");
    std::cout<<checks<<" delegated cold-start model checks passed\n";
}
