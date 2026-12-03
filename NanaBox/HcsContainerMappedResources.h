// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <atomic>
#include <cctype>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace NanaBox::ContainerOptions
{
// Included after the common typed option parsing helpers. Paths here are saved
// intent, never native authority. Only the admission adapter emits host paths.
struct MappedDirectory {std::string HostPath,ContainerPath,Identity;bool ReadOnly=true;};
struct MappedPipe {std::string ExportId,ContainerPipeName;};
struct MappedResources
{
    std::vector<MappedDirectory> Directories;
    std::vector<MappedPipe> Pipes;
    bool Configured()const noexcept{return !Directories.empty()||!Pipes.empty();}
};
inline std::string MappingKey(std::string value)
{for(auto& c:value){if(c>='A'&&c<='Z')c+=32;}return value;}
inline void MappingPath(std::string const& value)
{
    Require(value.size()>=4&&value.size()<=32760&&((value[0]>='A'&&value[0]<='Z')||(value[0]>='a'&&value[0]<='z'))&&value[1]==':'&&value[2]=='\\',"Select an ordinary local absolute directory path");
    Require(value.back()!='\\'&&value.find_first_of("/\r\n\t\0",0,5)==value.npos&&value.find(':',2)==value.npos,"Directory path contains a forbidden alias");
    for(std::size_t start=3;start<value.size();)
    {
        auto end=value.find('\\',start);if(end==value.npos)end=value.size();auto component=value.substr(start,end-start);
        Require(!component.empty()&&component!="."&&component!=".."&&component.back()!='.'&&component.back()!=' ',"Directory path has an ambiguous component");
        Require(component.find_first_of("<>\"|?*")==component.npos,"Invalid directory path component");
        auto device=MappingKey(component.substr(0,component.find('.')));
        Require(device!="con"&&device!="prn"&&device!="aux"&&device!="nul"&&!(device.size()==4&&(device.rfind("com",0)==0||device.rfind("lpt",0)==0)&&device[3]>='0'&&device[3]<='9'),"DOS device names are not directory paths");
        start=end+1;
    }
}
// Portable code must not invent Unicode casing rules for Windows paths.
// Native admission installs CompareStringOrdinal; pure tests can inject the
// same contract. Without that authority a non-ASCII comparison fails closed.
using MappingPathEqual=bool(*)(std::string const&,std::string const&);
inline bool ConservativeMappingPathEqual(std::string const& a,std::string const& b)
{
    auto ascii=[](std::string const& value){return std::all_of(value.begin(),value.end(),[](unsigned char c){return c<128;});};
    Require(ascii(a)&&ascii(b),"Windows ordinal path comparison is required for non-ASCII mapped directories");
    return MappingKey(a)==MappingKey(b);
}
inline std::atomic<MappingPathEqual>& MappingPathComparer()
{static std::atomic<MappingPathEqual> compare{&ConservativeMappingPathEqual};return compare;}
inline void InstallMappingPathComparer(MappingPathEqual compare)
{Require(compare!=nullptr,"Mapped path comparison authority is required");MappingPathComparer().store(compare);}
inline bool MappingContains(std::string const& root,std::string const& path)
{
    auto equal=MappingPathComparer().load();
    if(equal(root,path))return true;
    // Compare complete directory prefixes, rather than cutting UTF-8 at the
    // byte length of another spelling or assuming uppercase preserves bytes.
    for(auto end=path.find('\\',3);end!=path.npos;end=path.find('\\',end+1))
        if(equal(root,path.substr(0,end)))return true;
    return false;
}
inline void PipeLeaf(std::string const& value)
{
    Require(!value.empty()&&value.size()<=180,"Enter a local container pipe name");
    for(auto c:value)Require((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.',"Pipe names use ASCII letters, digits, dot, underscore and hyphen");
    Require(value!="."&&value!="..","Invalid pipe name");
}
inline void ValidateMappings(MappedResources const& value)
{
    Require(value.Directories.size()<=32&&value.Pipes.size()<=32,"At most 32 directory and pipe mappings are supported");
    std::vector<std::string> destinations,sources;std::set<std::string> pipes,exports;
    for(auto const& row:value.Directories)
    {
        MappingPath(row.HostPath);MappingPath(row.ContainerPath);
        Require(row.Identity.size()==48&&row.Identity.find_first_not_of("0123456789abcdef")==row.Identity.npos,"Select the directory again to capture its file identity");
        for(auto const& path:destinations)Require(!MappingContains(path,row.ContainerPath)&&!MappingContains(row.ContainerPath,path),"Container mapped directories must not overlap");
        for(auto const& path:sources)Require(!MappingContains(path,row.HostPath)&&!MappingContains(row.HostPath,path),"Host mapped directories must not overlap");
        destinations.push_back(row.ContainerPath);sources.push_back(row.HostPath);
    }
    for(auto const& row:value.Pipes)
    {PipeLeaf(row.ContainerPipeName);Require(pipes.emplace(MappingKey(row.ContainerPipeName)).second&&exports.emplace(Guid(row.ExportId)).second,"Duplicate mapped pipe or export");}
}
inline MappedResources ParseMappings(Json const& value)
{
    Keys(value,{"Directories","Pipes"});Require(value.at("Directories").is_array()&&value.at("Pipes").is_array(),"Mapped resources must be arrays");
    Require(value.at("Directories").size()<=32&&value.at("Pipes").size()<=32,"Too many mapped resources");MappedResources result;
    for(auto const& row:value.at("Directories"))
    {
        Keys(row,{"HostPath","ContainerPath","Identity","ReadOnly"});Require(row.at("HostPath").is_string()&&row.at("ContainerPath").is_string()&&row.at("Identity").is_string()&&row.at("ReadOnly").is_boolean(),"Invalid mapped directory fields");
        result.Directories.push_back({row.at("HostPath").get<std::string>(),row.at("ContainerPath").get<std::string>(),row.at("Identity").get<std::string>(),row.at("ReadOnly").get<bool>()});
    }
    for(auto const& row:value.at("Pipes"))
    {Keys(row,{"ExportId","ContainerPipeName"});Require(row.at("ContainerPipeName").is_string(),"Pipe name must be text");result.Pipes.push_back({Guid(row.at("ExportId")),row.at("ContainerPipeName").get<std::string>()});}
    ValidateMappings(result);return result;
}
inline Json DescribeMappings(MappedResources const& value)
{
    ValidateMappings(value);Json directories=Json::array(),pipes=Json::array();
    for(auto const& row:value.Directories)directories.push_back({{"HostPath",row.HostPath},{"ContainerPath",row.ContainerPath},{"Identity",row.Identity},{"ReadOnly",row.ReadOnly}});
    for(auto const& row:value.Pipes)pipes.push_back({{"ExportId",Guid(row.ExportId)},{"ContainerPipeName",row.ContainerPipeName}});
    return {{"Directories",directories},{"Pipes",pipes}};
}
// Pure admission seam: a test adapter must return a retained identity lease.
// The real adapter is responsible for caller authority, protected namespaces,
// resolved identity and desired access; a saved pathname alone cannot admit it.
struct MappingAdmission {std::string NativePath;std::shared_ptr<void> Lifetime;};
class MappingAuthority
{
public:
    virtual ~MappingAuthority()=default;
    virtual MappingAdmission Directory(MappedDirectory const&)=0;
    virtual MappingAdmission Pipe(MappedPipe const&)=0;
};
struct AdmittedMappings
{
    Json Native=Json::object();std::vector<std::shared_ptr<void>> Lifetimes;
    AdmittedMappings(MappedResources const& value,MappingAuthority& authority)
    {
        ValidateMappings(value);Json directories=Json::array(),pipes=Json::array();
        for(auto const& row:value.Directories)
        {auto admitted=authority.Directory(row);Require(!admitted.NativePath.empty()&&admitted.Lifetime!=nullptr,"Directory mapping authority did not pin its resource");directories.push_back({{"HostPath",admitted.NativePath},{"HostPathType","AbsolutePath"},{"ContainerPath",row.ContainerPath},{"ReadOnly",row.ReadOnly}});Lifetimes.push_back(std::move(admitted.Lifetime));}
        for(auto const& row:value.Pipes)
        {auto admitted=authority.Pipe(row);Require(!admitted.NativePath.empty()&&admitted.Lifetime!=nullptr,"Pipe export authority did not retain its provider");pipes.push_back({{"HostPath",admitted.NativePath},{"HostPathType","AbsolutePath"},{"ContainerPipeName",row.ContainerPipeName}});Lifetimes.push_back(std::move(admitted.Lifetime));}
        if(!directories.empty())Native["MappedDirectories"]=std::move(directories);
        if(!pipes.empty())Native["MappedPipes"]=std::move(pipes);
    }
};

inline bool PipeHostNameEqual(std::string const& a,std::string const& b)
{return MappingPathComparer().load()(a,b);}
// Local host endpoints are selected by this user and enrolled with a native
// owner/DACL/server receipt. A guest path never supplies this authority.
inline std::string PublicExportPath(std::string const& value)
{
    std::string prefix="\\\\.\\pipe\\";
    Require(value.size()>prefix.size()&&value.size()<=256&&MappingKey(value.substr(0,prefix.size()))==MappingKey(prefix),"Enter a nonempty local named pipe path beginning \\\\.\\pipe\\");
    auto name=value.substr(prefix.size());
    Require(name.find_first_of("/\r\n\t\0",0,5)==name.npos,"Remote, control or aliased pipe paths are forbidden");
    for(auto c:name)Require(static_cast<unsigned char>(c)>=32&&static_cast<unsigned char>(c)!=127,"Pipe names cannot contain control characters");
    for(std::size_t start=0;start<name.size();)
    {
        auto end=name.find('\\',start);if(end==name.npos)end=name.size();auto component=name.substr(start,end-start);
        Require(!component.empty()&&component!="."&&component!=".."&&component.back()!='.'&&component.back()!=' '&&component.find_first_of(":<>\"|?*")==component.npos,"The selected local pipe name contains a forbidden alias");start=end+1;
    }
    Require(name.back()!='\\',"The local pipe name must identify an endpoint");
    auto key=MappingKey(name);std::string dedicated="nanabox.publicexport.";
    if(key.rfind(dedicated,0)==0)
    {
        Require(name.size()==dedicated.size()+36,"A dedicated public export uses its GUID identity");return prefix+"NanaBox.PublicExport."+Guid(name.substr(dedicated.size()));
    }
    Require(key.find("nanabox")==key.npos&&key.find("winfsp")==key.npos,"NanaBox private administration, runtime and filesystem endpoints cannot be exported");
    // Use the same Windows ordinal authority for private/system name parts;
    // Unicode case aliases must not bypass the ASCII fast checks above.
    for(std::size_t start=0;start<name.size();)
    {
        auto end=name.find_first_of(".\\",start);if(end==name.npos)end=name.size();auto part=name.substr(start,end-start);
        if(!part.empty())
        {
            for(auto reserved:{"nanabox","winfsp","basicsession","enhancedsession","lsarpc","samr","netlogon","svcctl","atsvc","epmapper","spoolss","wkssvc","srvsvc","protected_storage","ntsvcs","winreg","eventlog","vmcompute","hns","hcs"})
                Require(!PipeHostNameEqual(part,reserved),"Private control, system RPC or compute-service endpoints cannot be exported");
        }
        start=end+1;
    }
    return prefix+MappingKey(name);
}
inline void PipeExportUser(std::string const& owner)
{auto key=MappingKey(owner);Require(!owner.empty()&&key!="s-1-5-18"&&key!="s-1-5-19"&&key!="s-1-5-20","Select a user-owned provider; system and service identities are not pipe export owners");}
inline void ValidatePipeWitness(Json const& row)
{
    Keys(row,{"HostPath","ServerPid","ServerCreationTime","ServerOwnerSid"});
    Require(row.at("HostPath").is_string()&&row.at("ServerOwnerSid").is_string()&&row.at("ServerCreationTime").is_string(),"Invalid pipe provider identity");
    (void)PublicExportPath(row.at("HostPath").get<std::string>());Require(Unsigned(row.at("ServerPid"),UINT32_MAX)>0,"A pipe provider PID must be nonzero");
    auto stamp=row.at("ServerCreationTime").get<std::string>();Require(stamp.size()==16&&stamp.find_first_not_of("0123456789abcdef")==stamp.npos,"Invalid pipe server creation time");
    PipeExportUser(row.at("ServerOwnerSid").get<std::string>());
}
inline void ValidatePipeExports(Json const& data)
{
    Keys(data,{"Version","Revision","Exports"});Require(Unsigned(data.at("Version"),1)==1&&data.at("Exports").is_array()&&data.at("Exports").size()<=256,"Invalid protected pipe export catalog");(void)Unsigned(data.at("Revision"),UINT64_MAX);
    std::set<std::string> ids;std::vector<std::string> paths;
    for(auto const& row:data.at("Exports"))
    {
        Keys(row,{"Id","OwnerSid","HostPath","ServerPid","ServerCreationTime","ServerOwnerSid"});Require(row.at("OwnerSid").is_string(),"Invalid export owner");auto witness=row;witness.erase("Id");witness.erase("OwnerSid");ValidatePipeWitness(witness);
        Require(row.at("OwnerSid")==row.at("ServerOwnerSid"),"Export provider must belong to its authenticated owner");
        Require(ids.emplace(Guid(row.at("Id"))).second,"Duplicate pipe export identity");
        auto path=PublicExportPath(row.at("HostPath").get<std::string>());
        for(auto const& existing:paths)Require(!PipeHostNameEqual(existing,path),"Duplicate pipe export endpoint");
        paths.push_back(std::move(path));
    }
}
struct PipeExportObservation {Json Witness;std::shared_ptr<void> Lifetime;};
class PipeExportEffects
{
public:
    virtual ~PipeExportEffects()=default;
    virtual Json ReadLocked()=0;
    virtual void SaveLocked(Json const&)=0;
    virtual PipeExportObservation Observe(std::string const& canonicalPath,std::string const& authenticatedOwner)=0;
};
inline Json RegisterPipeExport(PipeExportEffects& effects,std::string const& path,std::string const& owner,std::string const& newId,std::uint64_t expectedRevision)
{
    PipeExportUser(owner);auto canonical=PublicExportPath(path);auto id=Guid(newId);auto data=effects.ReadLocked();ValidatePipeExports(data);
    Require(Unsigned(data.at("Revision"),UINT64_MAX)==expectedRevision,"Refresh the pipe export catalog before registering");Require(data.at("Exports").size()<256&&expectedRevision<UINT64_MAX,"Pipe export catalog bound exceeded");
    for(auto const& row:data.at("Exports"))Require(Guid(row.at("Id"))!=id&&!PipeHostNameEqual(row.at("HostPath").get<std::string>(),canonical),"This immutable public export or identity is already registered");
    auto observed=effects.Observe(canonical,owner);Require(observed.Lifetime!=nullptr,"The pipe export authority did not retain its provider");ValidatePipeWitness(observed.Witness);
    Require(observed.Witness.at("HostPath")==canonical&&observed.Witness.at("ServerOwnerSid")==owner,"The observed provider differs from the selected owner or endpoint");
    auto row=observed.Witness;row["Id"]=id;row["OwnerSid"]=owner;data["Exports"].push_back(row);data["Revision"]=expectedRevision+1;ValidatePipeExports(data);
    effects.SaveLocked(data);auto readback=effects.ReadLocked();ValidatePipeExports(readback);Require(readback==data,"Pipe export publication could not be verified");return row;
}
inline Json OwnedPipeExport(Json const& data,std::string const& id,std::string const& owner)
{
    ValidatePipeExports(data);auto canonical=Guid(id);for(auto const& row:data.at("Exports"))if(Guid(row.at("Id"))==canonical){Require(row.at("OwnerSid")==owner,"The pipe export belongs to another caller");return row;}
    throw std::invalid_argument("Select a registered owned public pipe export");
}
}
