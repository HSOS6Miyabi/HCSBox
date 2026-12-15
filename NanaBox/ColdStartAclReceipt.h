// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "ColdStartInputPolicy.h"
#include <Mile.Json.h>
#include <functional>
#include <limits>

namespace NanaBox::DelegatedColdStart::AclEvidence
{
using Json=nlohmann::json;
struct Ace
{
    // Bytes preserve order, mask, flags, SID and any opaque existing ACE.
    // VmAllow is asserted only by the trusted Win32 readback adapter.
    std::string Raw,Sid;
    std::uint32_t Mask=0;
    bool VmAllow=false;
    bool operator==(Ace const&)const=default;
    Json Describe()const{return {{"Raw",Raw},{"Sid",Sid},{"Mask",Mask},{"VmAllow",VmAllow}};}
};
struct Descriptor
{
    std::string Owner,RawDacl;
    std::uint32_t Control=0,Revision=0;
    std::vector<Ace> Aces;
    bool operator==(Descriptor const&)const=default;
    Json Describe()const
    {
        RequireReference(!Owner.empty()&&Owner.size()<=256&&!RawDacl.empty()&&RawDacl.size()<=32768&&
            (Revision==2||Revision==4)&&Aces.size()<=256);
        auto a=Json::array();
        for(auto const& e:Aces)
        {
            RequireReference(!e.Raw.empty()&&e.Raw.size()<=32768&&e.Sid.size()<=256&&(!e.VmAllow||!e.Sid.empty()));
            a.push_back(e.Describe());
        }
        return {{"Owner",Owner},{"RawDacl",RawDacl},{"Control",Control},{"Revision",Revision},{"Aces",std::move(a)}};
    }
};
// Successful native return alone is insufficient. Require a single explicit
// VM allow ACE insertion/rights increase while every unrelated ACE's raw
// bytes, order, ownership and DACL protection remain exact.
inline std::string VerifiedDelta(Descriptor const& before,Descriptor const& after)
{
    (void)before.Describe();(void)after.Describe();
    RequireReference(before.Owner==after.Owner&&before.Control==after.Control&&before.Revision==after.Revision);
    if(before==after)return {}; // harmless native no-op; no SID authority created
    auto const& a=before.Aces;auto const& b=after.Aces;
    std::optional<std::string> subject;
    for(std::size_t i=0;i<b.size();++i)
    {
        if(!b[i].VmAllow||!b[i].Mask)continue;
        bool same=false;
        if(b.size()==a.size()+1)
            same=std::equal(a.begin(),a.begin()+i,b.begin())&&std::equal(a.begin()+i,a.end(),b.begin()+i+1);
        else if(b.size()==a.size()&&a[i].VmAllow&&a[i].Sid==b[i].Sid&&a[i].Mask!=b[i].Mask&&
            (a[i].Mask&b[i].Mask)==a[i].Mask)
            same=std::equal(a.begin(),a.begin()+i,b.begin())&&std::equal(a.begin()+i+1,a.end(),b.begin()+i+1);
        if(same){RequireReference(!subject.has_value());subject=b[i].Sid;}
    }
    RequireReference(subject.has_value());return *subject;
}

struct Binding
{
    std::string Path,FileId,Controller;
    std::uint64_t Creation=0;
    ReferenceRole Role=ReferenceRole::Disk;
    std::uint32_t Lun=0;
    Json Describe()const
    {
        bool scsi=Role==ReferenceRole::Disk||Role==ReferenceRole::Optical;
        RequireReference(!Path.empty()&&Path.size()<=32768&&!FileId.empty()&&FileId.size()<=256&&Creation&&
            (scsi?(!Controller.empty()&&Controller.size()<=256&&Lun<64):
                ((Role==ReferenceRole::Vmgs||Role==ReferenceRole::Vmrs)&&Controller.empty()&&!Lun)));
        return {{"Path",Path},{"FileId",FileId},{"Creation",Creation},{"Role",static_cast<unsigned>(Role)},
            {"ControllerId",Controller},{"Lun",Lun}};
    }
};

class Journal
{
public:
    using Reader=std::function<Json()>;
    using Writer=std::function<void(Json const&,Json const&)>;
private:
    Json Scope,Current;
    Reader Read;
    Writer Write;
    bool Sealed=false;
    static std::uint64_t Revision(Json const& j)
    {
        RequireReference(j.is_number_unsigned()||(j.is_number_integer()&&j.get<std::int64_t>()>=0));
        return j.get<std::uint64_t>();
    }
    static Descriptor ReadDescriptor(Json const& item)
    {
        RequireReference(item.is_object()&&item.size()==5&&item.at("Aces").is_array()&&item.at("Aces").size()<=256);
        auto control=Revision(item.at("Control")),revision=Revision(item.at("Revision"));
        RequireReference(control<=UINT32_MAX&&revision<=UINT32_MAX);
        Descriptor output{item.at("Owner").get<std::string>(),item.at("RawDacl").get<std::string>(),
            static_cast<std::uint32_t>(control),static_cast<std::uint32_t>(revision),{}};
        for(auto const& ace:item.at("Aces"))
        {
            RequireReference(ace.is_object()&&ace.size()==4);auto mask=Revision(ace.at("Mask"));RequireReference(mask<=UINT32_MAX);
            output.Aces.push_back({ace.at("Raw").get<std::string>(),ace.at("Sid").get<std::string>(),
                static_cast<std::uint32_t>(mask),ace.at("VmAllow").get<bool>()});
        }
        RequireReference(output.Describe()==item);return output;
    }
    void Validate(Json const& value)const
    {
        if(value.is_null())return;
        RequireReference(value.is_object()&&value.size()==4&&value.at("Version")==1&&value.at("Scope")==Scope&&
            value.at("Records").is_array()&&value.at("Records").size()<=MaxInputs);
        auto revision=Revision(value.at("Revision"));std::uint64_t sum=0;std::set<std::string> paths;
        for(auto const& e:value.at("Records"))
        {
            RequireReference(e.is_object()&&e.size()==5&&e.at("Binding").is_object()&&e.at("Binding").size()==6&&
                paths.emplace(e.at("Binding").at("Path").get<std::string>()).second);
            auto before=ReadDescriptor(e.at("Before"));
            if(e.at("Phase")=="Intent")
            {RequireReference(e.at("After").is_null()&&e.at("Subject")==std::string());++sum;}
            else
            {
                RequireReference(e.at("Phase")=="Confirmed"&&e.at("Subject").is_string());
                RequireReference(VerifiedDelta(before,ReadDescriptor(e.at("After")))==e.at("Subject").get<std::string>());sum+=2;
            }
        }
        RequireReference(sum&&sum==revision);
    }
    void Save(Json next)
    {
        RequireReference(!Sealed);Validate(next);
        try
        {
            Write(Current,next);
            RequireReference(Read()==next);
        }
        catch(...){Sealed=true;throw;}
        Current=std::move(next);
    }
    Json const* Find(std::string const& path)const
    {
        RequireReference(!Sealed);
        if(Current.is_null())return nullptr;
        for(auto const& item:Current.at("Records"))if(item.at("Binding").at("Path")==path)return &item;
        return nullptr;
    }
public:
    Journal(Json scope,Reader read,Writer write):Scope(std::move(scope)),Read(std::move(read)),Write(std::move(write))
    {
        RequireReference(Scope.is_object()&&Scope.size()==3&&Scope.at("ManagedId").is_string()&&
            Scope.at("NamespaceId").is_string()&&Scope.at("KernelId").is_string()&&Read&&Write);
        Current=Read();Validate(Current);
    }
    Journal(Journal const&)=delete;Journal& operator=(Journal const&)=delete;
    bool HasRecord(std::string const& path)const{return Find(path)!=nullptr;}
    bool Reuse(Binding const& key,Descriptor const& current,std::string const& nativeWriter)const
    {
        auto item=Find(key.Path);
        // Reuse is an authority decision, not merely a cached report. An
        // administrator removing or revising the protected receipt before the
        // native operation must not silently leave cached authority in use.
        RequireReference(Read()==Current);
        if(!item)return false;
        RequireReference(item->at("Phase")=="Confirmed"&&item->at("Binding")==key.Describe()&&
            item->at("After")==current.Describe());
        auto subject=item->at("Subject").get<std::string>();
        // The Win32 adapter independently rejects all non-VM writers and
        // supplies any actual VM writer from the currently pinned file.
        RequireReference(nativeWriter.empty()||nativeWriter==subject);
        return true;
    }
    void Begin(Binding const& key,Descriptor const& before)
    {
        RequireReference(!Find(key.Path));
        auto next=Current.is_null()?Json{{"Version",1},{"Scope",Scope},{"Revision",0},{"Records",Json::array()}}:Current;
        RequireReference(next.at("Records").size()<MaxInputs);
        next["Records"].push_back({{"Binding",key.Describe()},{"Before",before.Describe()},
            {"After",nullptr},{"Phase","Intent"},{"Subject",""}});
        next["Revision"]=Revision(next.at("Revision"))+1;Save(std::move(next));
    }
    void Confirm(Binding const& key,Descriptor const& before,Descriptor const& after,std::string const& observedWriter)
    {
        auto const* old=Find(key.Path);auto proposed=key.Describe();
        RequireReference(old&&old->at("Binding")==proposed&&old->at("Phase")=="Intent"&&old->at("Before")==before.Describe());
        auto sid=VerifiedDelta(before,after);RequireReference(observedWriter.empty()||observedWriter==sid);
        auto next=Current;
        for(auto& e:next["Records"])if(e.at("Binding")==proposed)
        {
            e["Phase"]="Confirmed";e["After"]=after.Describe();e["Subject"]=std::move(sid);
            next["Revision"]=Revision(next.at("Revision"))+1;Save(std::move(next));return;
        }
        RequireReference(false);
    }
};
}
