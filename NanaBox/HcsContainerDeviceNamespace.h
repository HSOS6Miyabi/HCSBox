// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
// Field/type source: MicrosoftDocs/Virtualization-Documentation SchemaReference.
// RegistryLayer.fileaccesstoken is intentionally forbidden: official memory-only handle.
#include "HcnNetworkOwnership.h"
#include <optional>
#include <vector>
#include <set>
#include <stdexcept>
#include <cstdint>
namespace NanaBox::ContainerNamespaces
{
using Json=nlohmann::json;
inline void Need(bool ok){if(!ok)throw std::invalid_argument("Invalid typed device namespace component");}
inline std::string Text(Json const& j,bool nul=false){Need(j.is_string());auto value=j.get<std::string>();Need(value.size()<=65536&&(nul||value.find('\0')==value.npos));return value;}
inline std::uint64_t Number(Json const& j,std::uint64_t maximum){Need(j.is_number_unsigned()||(j.is_number_integer()&&j.get<std::int64_t>()>=0));auto value=j.get<std::uint64_t>();Need(value<=maximum);return value;}
inline void Keys(Json const& j,std::initializer_list<char const*> allowed,unsigned depth){Need(depth<=16&&j.is_object());std::set<std::string> names;for(auto name:allowed)names.emplace(name);for(auto const& [name,value]:j.items()){(void)value;Need(names.count(name)!=0);}}
inline std::string Guid(Json const& j){auto value=HcnNetworkOwnership::GuidKey(Text(j));Need(!value.empty());return value;}
inline bool Boolean(Json const& j){Need(j.is_boolean());return j.get<bool>();}
inline void Array(Json const& j){Need(j.is_array()&&j.size()<=128);}
struct NullableBytes {std::optional<std::string> Data;};
inline NullableBytes Binary(Json const& j){if(j.is_null())return {};auto text=Text(j);Need(text.size()%4==0);std::size_t padding=0;for(std::size_t i=0;i<text.size();++i){auto c=text[i];if(c=='='){++padding;Need(i>=text.size()-2&&padding<=2);}else Need(!padding&&((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='+'||c=='/'));}return {text};}
inline Json Describe(NullableBytes const& bytes){return bytes.Data?Json(*bytes.Data):Json(nullptr);}
enum class FilesystemIsolationMode {Hard,Soft};
inline char const* Name(FilesystemIsolationMode v){switch(v){case FilesystemIsolationMode::Hard:return "hard";case FilesystemIsolationMode::Soft:return "soft";}throw std::invalid_argument("Unknown namespace enum");}
inline FilesystemIsolationMode ParseFilesystemIsolationMode(Json const& j){auto text=Text(j);if(text=="hard")return FilesystemIsolationMode::Hard;if(text=="soft")return FilesystemIsolationMode::Soft;throw std::invalid_argument("Unknown namespace enum");}
enum class FilesystemNestingMode {Inner,Outer};
inline char const* Name(FilesystemNestingMode v){switch(v){case FilesystemNestingMode::Inner:return "inner";case FilesystemNestingMode::Outer:return "outer";}throw std::invalid_argument("Unknown namespace enum");}
inline FilesystemNestingMode ParseFilesystemNestingMode(Json const& j){auto text=Text(j);if(text=="inner")return FilesystemNestingMode::Inner;if(text=="outer")return FilesystemNestingMode::Outer;throw std::invalid_argument("Unknown namespace enum");}
enum class JobTerminationPolicy {PermanentQuiescent,KillOnHandleClose};
inline char const* Name(JobTerminationPolicy v){switch(v){case JobTerminationPolicy::PermanentQuiescent:return "PermanentQuiescent";case JobTerminationPolicy::KillOnHandleClose:return "KillOnHandleClose";}throw std::invalid_argument("Unknown namespace enum");}
inline JobTerminationPolicy ParseJobTerminationPolicy(Json const& j){auto text=Text(j);if(text=="PermanentQuiescent")return JobTerminationPolicy::PermanentQuiescent;if(text=="KillOnHandleClose")return JobTerminationPolicy::KillOnHandleClose;throw std::invalid_argument("Unknown namespace enum");}
enum class ObjectDirectoryShadow {False,True,Ifexists};
inline char const* Name(ObjectDirectoryShadow v){switch(v){case ObjectDirectoryShadow::False:return "false";case ObjectDirectoryShadow::True:return "true";case ObjectDirectoryShadow::Ifexists:return "ifexists";}throw std::invalid_argument("Unknown namespace enum");}
inline ObjectDirectoryShadow ParseObjectDirectoryShadow(Json const& j){auto text=Text(j);if(text=="false")return ObjectDirectoryShadow::False;if(text=="true")return ObjectDirectoryShadow::True;if(text=="ifexists")return ObjectDirectoryShadow::Ifexists;throw std::invalid_argument("Unknown namespace enum");}
enum class ObjectSymlinkScope {Local,Global,GlobalDropSilo};
inline char const* Name(ObjectSymlinkScope v){switch(v){case ObjectSymlinkScope::Local:return "Local";case ObjectSymlinkScope::Global:return "Global";case ObjectSymlinkScope::GlobalDropSilo:return "GlobalDropSilo";}throw std::invalid_argument("Unknown namespace enum");}
inline ObjectSymlinkScope ParseObjectSymlinkScope(Json const& j){auto text=Text(j);if(text=="Local")return ObjectSymlinkScope::Local;if(text=="Global")return ObjectSymlinkScope::Global;if(text=="GlobalDropSilo")return ObjectSymlinkScope::GlobalDropSilo;throw std::invalid_argument("Unknown namespace enum");}
struct JobCpu
{
    std::optional<std::uint32_t> rate;
    std::optional<std::uint32_t> weight;
};
inline Json Describe(JobCpu const& value,unsigned depth=0);
inline JobCpu ParseJobCpu(Json const& j,unsigned depth=0);
struct JobMemory
{
    std::optional<std::uint64_t> limit;
};
inline Json Describe(JobMemory const& value,unsigned depth=0);
inline JobMemory ParseJobMemory(Json const& j,unsigned depth=0);
struct JobSystemRoot
{
    std::optional<std::string> path;
};
inline Json Describe(JobSystemRoot const& value,unsigned depth=0);
inline JobSystemRoot ParseJobSystemRoot(Json const& j,unsigned depth=0);
struct JobNamespace
{
    std::optional<JobCpu> cpu;
    std::optional<JobMemory> memory;
    std::optional<JobSystemRoot> systemroot;
    std::optional<JobTerminationPolicy> terminationpolicy;
    std::optional<bool> threadimpersonation;
};
inline Json Describe(JobNamespace const& value,unsigned depth=0);
inline JobNamespace ParseJobNamespace(Json const& j,unsigned depth=0);
struct FilesystemLayer
{
    std::optional<std::string> identifier;
    std::optional<std::string> path;
};
inline Json Describe(FilesystemLayer const& value,unsigned depth=0);
inline FilesystemLayer ParseFilesystemLayer(Json const& j,unsigned depth=0);
struct ContainersDef_BatchedBinding
{
    std::optional<std::string> filepath;
    std::optional<std::vector<std::string>> bindingroots;
};
inline Json Describe(ContainersDef_BatchedBinding const& value,unsigned depth=0);
inline ContainersDef_BatchedBinding ParseContainersDef_BatchedBinding(Json const& j,unsigned depth=0);
struct FilesystemNamespace
{
    std::optional<std::string> path;
    std::optional<FilesystemIsolationMode> isolation;
    std::optional<FilesystemNestingMode> nesting;
    std::optional<std::vector<FilesystemLayer>> layer;
    std::optional<std::vector<ContainersDef_BatchedBinding>> bindings;
};
inline Json Describe(FilesystemNamespace const& value,unsigned depth=0);
inline FilesystemNamespace ParseFilesystemNamespace(Json const& j,unsigned depth=0);
struct MountManagerMountPoint
{
    std::optional<std::string> name;
    std::optional<std::string> path;
};
inline Json Describe(MountManagerMountPoint const& value,unsigned depth=0);
inline MountManagerMountPoint ParseMountManagerMountPoint(Json const& j,unsigned depth=0);
struct MountManagerNamespace
{
    std::optional<std::vector<MountManagerMountPoint>> mount_point;
};
inline Json Describe(MountManagerNamespace const& value,unsigned depth=0);
inline MountManagerNamespace ParseMountManagerNamespace(Json const& j,unsigned depth=0);
struct NamedPipeSymlink
{
    std::optional<std::string> name;
    std::optional<std::string> path;
};
inline Json Describe(NamedPipeSymlink const& value,unsigned depth=0);
inline NamedPipeSymlink ParseNamedPipeSymlink(Json const& j,unsigned depth=0);
struct NamedPipeNamespace
{
    std::optional<std::vector<NamedPipeSymlink>> symlink;
};
inline Json Describe(NamedPipeNamespace const& value,unsigned depth=0);
inline NamedPipeNamespace ParseNamedPipeNamespace(Json const& j,unsigned depth=0);
struct ObjectSymlink
{
    std::optional<std::string> name;
    std::optional<std::string> path;
    std::optional<ObjectSymlinkScope> scope;
    std::optional<std::string> pathtoclone;
    std::optional<std::uint32_t> access_mask;
};
inline Json Describe(ObjectSymlink const& value,unsigned depth=0);
inline ObjectSymlink ParseObjectSymlink(Json const& j,unsigned depth=0);
struct ObjectDirectory
{
    std::optional<std::string> name;
    std::optional<std::string> clonesd;
    std::optional<ObjectDirectoryShadow> shadow;
    std::optional<std::vector<ObjectSymlink>> symlink;
    std::optional<std::vector<ObjectDirectory>> objdir;
};
inline Json Describe(ObjectDirectory const& value,unsigned depth=0);
inline ObjectDirectory ParseObjectDirectory(Json const& j,unsigned depth=0);
struct ObjectNamespace
{
    std::optional<ObjectDirectoryShadow> shadow;
    std::optional<std::vector<ObjectSymlink>> symlink;
    std::optional<std::vector<ObjectDirectory>> objdir;
};
inline Json Describe(ObjectNamespace const& value,unsigned depth=0);
inline ObjectNamespace ParseObjectNamespace(Json const& j,unsigned depth=0);
struct RegistryDeleteKey
{
    std::optional<std::string> name;
};
inline Json Describe(RegistryDeleteKey const& value,unsigned depth=0);
inline RegistryDeleteKey ParseRegistryDeleteKey(Json const& j,unsigned depth=0);
struct RegistryMakeValue
{
    std::optional<std::string> name;
    std::optional<std::string> data_multistring;
    std::optional<std::uint32_t> data_dword;
    std::optional<std::string> data_string;
    std::optional<NullableBytes> data_binary;
};
inline Json Describe(RegistryMakeValue const& value,unsigned depth=0);
inline RegistryMakeValue ParseRegistryMakeValue(Json const& j,unsigned depth=0);
struct RegistryMakeKey
{
    std::optional<std::string> name;
    std::optional<std::string> clonesd;
    std::optional<std::vector<RegistryMakeKey>> mkkey;
    std::optional<std::vector<RegistryMakeValue>> mkvalue;
    std::optional<bool> Volatile;
};
inline Json Describe(RegistryMakeKey const& value,unsigned depth=0);
inline RegistryMakeKey ParseRegistryMakeKey(Json const& j,unsigned depth=0);
struct RegistryLayer
{
    std::optional<std::string> hosthive;
    std::optional<std::string> filepath;
    std::optional<std::string> identifier;
    std::optional<bool> readonly;
    std::optional<bool> immutable;
    std::optional<bool> inherittrustclass;
    std::optional<bool> trustedhive;
    std::optional<bool> writethrough;
};
inline Json Describe(RegistryLayer const& value,unsigned depth=0);
inline RegistryLayer ParseRegistryLayer(Json const& j,unsigned depth=0);
struct RegistryHiveStack
{
    std::optional<std::string> hive;
    std::optional<std::vector<RegistryLayer>> layer;
    std::optional<std::vector<RegistryMakeKey>> mkkey;
    std::optional<std::vector<RegistryDeleteKey>> delkey;
};
inline Json Describe(RegistryHiveStack const& value,unsigned depth=0);
inline RegistryHiveStack ParseRegistryHiveStack(Json const& j,unsigned depth=0);
struct RegistryRedirectionNode
{
    std::optional<std::string> containerpath;
    std::optional<std::string> hostpath;
    std::optional<std::string> hivestack;
    std::optional<std::uint32_t> access_mask;
    std::optional<bool> trustedhive;
    std::optional<bool> exitnode;
};
inline Json Describe(RegistryRedirectionNode const& value,unsigned depth=0);
inline RegistryRedirectionNode ParseRegistryRedirectionNode(Json const& j,unsigned depth=0);
struct RegistrySymlink
{
    std::optional<std::string> key;
    std::optional<std::string> target;
};
inline Json Describe(RegistrySymlink const& value,unsigned depth=0);
inline RegistrySymlink ParseRegistrySymlink(Json const& j,unsigned depth=0);
struct RegistryNamespace
{
    std::optional<std::vector<RegistrySymlink>> symlink;
    std::optional<std::vector<RegistryRedirectionNode>> redirectionnode;
    std::optional<std::vector<RegistryHiveStack>> hivestack;
};
inline Json Describe(RegistryNamespace const& value,unsigned depth=0);
inline RegistryNamespace ParseRegistryNamespace(Json const& j,unsigned depth=0);
struct NetworkNamespace
{
    std::optional<std::string> compartment;
};
inline Json Describe(NetworkNamespace const& value,unsigned depth=0);
inline NetworkNamespace ParseNetworkNamespace(Json const& j,unsigned depth=0);
struct HostFiles
{
    std::optional<std::string> base_image_path;
    std::optional<std::string> sandbox_path;
    std::optional<std::vector<std::string>> file;
};
inline Json Describe(HostFiles const& value,unsigned depth=0);
inline HostFiles ParseHostFiles(Json const& j,unsigned depth=0);
struct NamespaceExtras
{
    std::optional<JobNamespace> job;
    std::optional<FilesystemNamespace> filesystem;
    std::optional<MountManagerNamespace> mountmgr;
    std::optional<NamedPipeNamespace> namedpipe;
    std::optional<ObjectNamespace> ob;
    std::optional<RegistryNamespace> registry;
    std::optional<NetworkNamespace> network;
    std::optional<HostFiles> hostfiles;
};
inline Json Describe(NamespaceExtras const& value,unsigned depth=0);
inline NamespaceExtras ParseNamespaceExtras(Json const& j,unsigned depth=0);
inline Json Describe(JobCpu const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.rate)j["rate"]=*value.rate;
    if(value.weight)j["weight"]=*value.weight;
    (void)ParseJobCpu(j,depth);return j;
}
inline JobCpu ParseJobCpu(Json const& j,unsigned depth)
{Keys(j,{"rate","weight"},depth);JobCpu value;
    if(j.contains("rate"))value.rate=static_cast<std::uint32_t>(Number(j.at("rate"),UINT32_MAX));
    if(j.contains("weight"))value.weight=static_cast<std::uint32_t>(Number(j.at("weight"),UINT32_MAX));
    return value;
}
inline Json Describe(JobMemory const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.limit)j["limit"]=*value.limit;
    (void)ParseJobMemory(j,depth);return j;
}
inline JobMemory ParseJobMemory(Json const& j,unsigned depth)
{Keys(j,{"limit"},depth);JobMemory value;
    if(j.contains("limit"))value.limit=static_cast<std::uint64_t>(Number(j.at("limit"),UINT64_MAX));
    return value;
}
inline Json Describe(JobSystemRoot const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.path)j["path"]=*value.path;
    (void)ParseJobSystemRoot(j,depth);return j;
}
inline JobSystemRoot ParseJobSystemRoot(Json const& j,unsigned depth)
{Keys(j,{"path"},depth);JobSystemRoot value;
    if(j.contains("path"))value.path=Text(j.at("path"));
    return value;
}
inline Json Describe(JobNamespace const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.cpu)j["cpu"]=Describe(*value.cpu,depth+1);
    if(value.memory)j["memory"]=Describe(*value.memory,depth+1);
    if(value.systemroot)j["systemroot"]=Describe(*value.systemroot,depth+1);
    if(value.terminationpolicy)j["terminationpolicy"]=Name(*value.terminationpolicy);
    if(value.threadimpersonation)j["threadimpersonation"]=*value.threadimpersonation;
    (void)ParseJobNamespace(j,depth);return j;
}
inline JobNamespace ParseJobNamespace(Json const& j,unsigned depth)
{Keys(j,{"cpu","memory","systemroot","terminationpolicy","threadimpersonation"},depth);JobNamespace value;
    if(j.contains("cpu"))value.cpu=ParseJobCpu(j.at("cpu"),depth+1);
    if(j.contains("memory"))value.memory=ParseJobMemory(j.at("memory"),depth+1);
    if(j.contains("systemroot"))value.systemroot=ParseJobSystemRoot(j.at("systemroot"),depth+1);
    if(j.contains("terminationpolicy"))value.terminationpolicy=ParseJobTerminationPolicy(j.at("terminationpolicy"));
    if(j.contains("threadimpersonation"))value.threadimpersonation=Boolean(j.at("threadimpersonation"));
    return value;
}
inline Json Describe(FilesystemLayer const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.identifier)j["identifier"]=*value.identifier;
    if(value.path)j["path"]=*value.path;
    (void)ParseFilesystemLayer(j,depth);return j;
}
inline FilesystemLayer ParseFilesystemLayer(Json const& j,unsigned depth)
{Keys(j,{"identifier","path"},depth);FilesystemLayer value;
    if(j.contains("identifier"))value.identifier=Guid(j.at("identifier"));
    if(j.contains("path"))value.path=Text(j.at("path"));
    return value;
}
inline Json Describe(ContainersDef_BatchedBinding const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.filepath)j["filepath"]=*value.filepath;
    if(value.bindingroots){Need(value.bindingroots->size()<=128);j["bindingroots"]=Json::array();for(auto const& entry:*value.bindingroots)j["bindingroots"].push_back(entry);}
    (void)ParseContainersDef_BatchedBinding(j,depth);return j;
}
inline ContainersDef_BatchedBinding ParseContainersDef_BatchedBinding(Json const& j,unsigned depth)
{Keys(j,{"filepath","bindingroots"},depth);ContainersDef_BatchedBinding value;
    if(j.contains("filepath"))value.filepath=Text(j.at("filepath"));
    if(j.contains("bindingroots")){Array(j.at("bindingroots"));std::vector<std::string> entries;for(auto const& entry:j.at("bindingroots"))entries.push_back(Text(entry));value.bindingroots=std::move(entries);}
    return value;
}
inline Json Describe(FilesystemNamespace const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.path)j["path"]=*value.path;
    if(value.isolation)j["isolation"]=Name(*value.isolation);
    if(value.nesting)j["nesting"]=Name(*value.nesting);
    if(value.layer){Need(value.layer->size()<=128);j["layer"]=Json::array();for(auto const& entry:*value.layer)j["layer"].push_back(Describe(entry,depth+1));}
    if(value.bindings){Need(value.bindings->size()<=128);j["bindings"]=Json::array();for(auto const& entry:*value.bindings)j["bindings"].push_back(Describe(entry,depth+1));}
    (void)ParseFilesystemNamespace(j,depth);return j;
}
inline FilesystemNamespace ParseFilesystemNamespace(Json const& j,unsigned depth)
{Keys(j,{"path","isolation","nesting","layer","bindings"},depth);FilesystemNamespace value;
    if(j.contains("path"))value.path=Text(j.at("path"));
    if(j.contains("isolation"))value.isolation=ParseFilesystemIsolationMode(j.at("isolation"));
    if(j.contains("nesting"))value.nesting=ParseFilesystemNestingMode(j.at("nesting"));
    if(j.contains("layer")){Array(j.at("layer"));std::vector<FilesystemLayer> entries;for(auto const& entry:j.at("layer"))entries.push_back(ParseFilesystemLayer(entry,depth+1));value.layer=std::move(entries);}
    if(j.contains("bindings")){Array(j.at("bindings"));std::vector<ContainersDef_BatchedBinding> entries;for(auto const& entry:j.at("bindings"))entries.push_back(ParseContainersDef_BatchedBinding(entry,depth+1));value.bindings=std::move(entries);}
    return value;
}
inline Json Describe(MountManagerMountPoint const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.name)j["name"]=*value.name;
    if(value.path)j["path"]=*value.path;
    (void)ParseMountManagerMountPoint(j,depth);return j;
}
inline MountManagerMountPoint ParseMountManagerMountPoint(Json const& j,unsigned depth)
{Keys(j,{"name","path"},depth);MountManagerMountPoint value;
    if(j.contains("name"))value.name=Text(j.at("name"));
    if(j.contains("path"))value.path=Text(j.at("path"));
    return value;
}
inline Json Describe(MountManagerNamespace const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.mount_point){Need(value.mount_point->size()<=128);j["mount_point"]=Json::array();for(auto const& entry:*value.mount_point)j["mount_point"].push_back(Describe(entry,depth+1));}
    (void)ParseMountManagerNamespace(j,depth);return j;
}
inline MountManagerNamespace ParseMountManagerNamespace(Json const& j,unsigned depth)
{Keys(j,{"mount_point"},depth);MountManagerNamespace value;
    if(j.contains("mount_point")){Array(j.at("mount_point"));std::vector<MountManagerMountPoint> entries;for(auto const& entry:j.at("mount_point"))entries.push_back(ParseMountManagerMountPoint(entry,depth+1));value.mount_point=std::move(entries);}
    return value;
}
inline Json Describe(NamedPipeSymlink const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.name)j["name"]=*value.name;
    if(value.path)j["path"]=*value.path;
    (void)ParseNamedPipeSymlink(j,depth);return j;
}
inline NamedPipeSymlink ParseNamedPipeSymlink(Json const& j,unsigned depth)
{Keys(j,{"name","path"},depth);NamedPipeSymlink value;
    if(j.contains("name"))value.name=Text(j.at("name"));
    if(j.contains("path"))value.path=Text(j.at("path"));
    return value;
}
inline Json Describe(NamedPipeNamespace const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.symlink){Need(value.symlink->size()<=128);j["symlink"]=Json::array();for(auto const& entry:*value.symlink)j["symlink"].push_back(Describe(entry,depth+1));}
    (void)ParseNamedPipeNamespace(j,depth);return j;
}
inline NamedPipeNamespace ParseNamedPipeNamespace(Json const& j,unsigned depth)
{Keys(j,{"symlink"},depth);NamedPipeNamespace value;
    if(j.contains("symlink")){Array(j.at("symlink"));std::vector<NamedPipeSymlink> entries;for(auto const& entry:j.at("symlink"))entries.push_back(ParseNamedPipeSymlink(entry,depth+1));value.symlink=std::move(entries);}
    return value;
}
inline Json Describe(ObjectSymlink const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.name)j["name"]=*value.name;
    if(value.path)j["path"]=*value.path;
    if(value.scope)j["scope"]=Name(*value.scope);
    if(value.pathtoclone)j["pathtoclone"]=*value.pathtoclone;
    if(value.access_mask)j["access_mask"]=*value.access_mask;
    (void)ParseObjectSymlink(j,depth);return j;
}
inline ObjectSymlink ParseObjectSymlink(Json const& j,unsigned depth)
{Keys(j,{"name","path","scope","pathtoclone","access_mask"},depth);ObjectSymlink value;
    if(j.contains("name"))value.name=Text(j.at("name"));
    if(j.contains("path"))value.path=Text(j.at("path"));
    if(j.contains("scope"))value.scope=ParseObjectSymlinkScope(j.at("scope"));
    if(j.contains("pathtoclone"))value.pathtoclone=Text(j.at("pathtoclone"));
    if(j.contains("access_mask"))value.access_mask=static_cast<std::uint32_t>(Number(j.at("access_mask"),UINT32_MAX));
    return value;
}
inline Json Describe(ObjectDirectory const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.name)j["name"]=*value.name;
    if(value.clonesd)j["clonesd"]=*value.clonesd;
    if(value.shadow)j["shadow"]=Name(*value.shadow);
    if(value.symlink){Need(value.symlink->size()<=128);j["symlink"]=Json::array();for(auto const& entry:*value.symlink)j["symlink"].push_back(Describe(entry,depth+1));}
    if(value.objdir){Need(value.objdir->size()<=128);j["objdir"]=Json::array();for(auto const& entry:*value.objdir)j["objdir"].push_back(Describe(entry,depth+1));}
    (void)ParseObjectDirectory(j,depth);return j;
}
inline ObjectDirectory ParseObjectDirectory(Json const& j,unsigned depth)
{Keys(j,{"name","clonesd","shadow","symlink","objdir"},depth);ObjectDirectory value;
    if(j.contains("name"))value.name=Text(j.at("name"));
    if(j.contains("clonesd"))value.clonesd=Text(j.at("clonesd"));
    if(j.contains("shadow"))value.shadow=ParseObjectDirectoryShadow(j.at("shadow"));
    if(j.contains("symlink")){Array(j.at("symlink"));std::vector<ObjectSymlink> entries;for(auto const& entry:j.at("symlink"))entries.push_back(ParseObjectSymlink(entry,depth+1));value.symlink=std::move(entries);}
    if(j.contains("objdir")){Array(j.at("objdir"));std::vector<ObjectDirectory> entries;for(auto const& entry:j.at("objdir"))entries.push_back(ParseObjectDirectory(entry,depth+1));value.objdir=std::move(entries);}
    return value;
}
inline Json Describe(ObjectNamespace const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.shadow)j["shadow"]=Name(*value.shadow);
    if(value.symlink){Need(value.symlink->size()<=128);j["symlink"]=Json::array();for(auto const& entry:*value.symlink)j["symlink"].push_back(Describe(entry,depth+1));}
    if(value.objdir){Need(value.objdir->size()<=128);j["objdir"]=Json::array();for(auto const& entry:*value.objdir)j["objdir"].push_back(Describe(entry,depth+1));}
    (void)ParseObjectNamespace(j,depth);return j;
}
inline ObjectNamespace ParseObjectNamespace(Json const& j,unsigned depth)
{Keys(j,{"shadow","symlink","objdir"},depth);ObjectNamespace value;
    if(j.contains("shadow"))value.shadow=ParseObjectDirectoryShadow(j.at("shadow"));
    if(j.contains("symlink")){Array(j.at("symlink"));std::vector<ObjectSymlink> entries;for(auto const& entry:j.at("symlink"))entries.push_back(ParseObjectSymlink(entry,depth+1));value.symlink=std::move(entries);}
    if(j.contains("objdir")){Array(j.at("objdir"));std::vector<ObjectDirectory> entries;for(auto const& entry:j.at("objdir"))entries.push_back(ParseObjectDirectory(entry,depth+1));value.objdir=std::move(entries);}
    return value;
}
inline Json Describe(RegistryDeleteKey const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.name)j["name"]=*value.name;
    (void)ParseRegistryDeleteKey(j,depth);return j;
}
inline RegistryDeleteKey ParseRegistryDeleteKey(Json const& j,unsigned depth)
{Keys(j,{"name"},depth);RegistryDeleteKey value;
    if(j.contains("name"))value.name=Text(j.at("name"));
    return value;
}
inline Json Describe(RegistryMakeValue const& value,unsigned depth)
{Need(depth<=16);Need(static_cast<unsigned>(value.data_multistring.has_value())+static_cast<unsigned>(value.data_dword.has_value())+static_cast<unsigned>(value.data_string.has_value())+static_cast<unsigned>(value.data_binary.has_value())==1);Json j=Json::object();
    if(value.name)j["name"]=*value.name;
    if(value.data_multistring)j["data_multistring"]=*value.data_multistring;
    if(value.data_dword)j["data_dword"]=*value.data_dword;
    if(value.data_string)j["data_string"]=*value.data_string;
    if(value.data_binary)j["data_binary"]=Describe(*value.data_binary);
    (void)ParseRegistryMakeValue(j,depth);return j;
}
inline RegistryMakeValue ParseRegistryMakeValue(Json const& j,unsigned depth)
{Keys(j,{"name","data_multistring","data_dword","data_string","data_binary"},depth);RegistryMakeValue value;
    if(j.contains("name"))value.name=Text(j.at("name"));
    if(j.contains("data_multistring"))value.data_multistring=Text(j.at("data_multistring"),true);
    if(j.contains("data_dword"))value.data_dword=static_cast<std::uint32_t>(Number(j.at("data_dword"),UINT32_MAX));
    if(j.contains("data_string"))value.data_string=Text(j.at("data_string"));
    if(j.contains("data_binary"))value.data_binary=Binary(j.at("data_binary"));
    Need(static_cast<unsigned>(value.data_multistring.has_value())+static_cast<unsigned>(value.data_dword.has_value())+static_cast<unsigned>(value.data_string.has_value())+static_cast<unsigned>(value.data_binary.has_value())==1);return value;
}
inline Json Describe(RegistryMakeKey const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.name)j["name"]=*value.name;
    if(value.clonesd)j["clonesd"]=*value.clonesd;
    if(value.mkkey){Need(value.mkkey->size()<=128);j["mkkey"]=Json::array();for(auto const& entry:*value.mkkey)j["mkkey"].push_back(Describe(entry,depth+1));}
    if(value.mkvalue){Need(value.mkvalue->size()<=128);j["mkvalue"]=Json::array();for(auto const& entry:*value.mkvalue)j["mkvalue"].push_back(Describe(entry,depth+1));}
    if(value.Volatile)j["volatile"]=*value.Volatile;
    (void)ParseRegistryMakeKey(j,depth);return j;
}
inline RegistryMakeKey ParseRegistryMakeKey(Json const& j,unsigned depth)
{Keys(j,{"name","clonesd","mkkey","mkvalue","volatile"},depth);RegistryMakeKey value;
    if(j.contains("name"))value.name=Text(j.at("name"));
    if(j.contains("clonesd"))value.clonesd=Text(j.at("clonesd"));
    if(j.contains("mkkey")){Array(j.at("mkkey"));std::vector<RegistryMakeKey> entries;for(auto const& entry:j.at("mkkey"))entries.push_back(ParseRegistryMakeKey(entry,depth+1));value.mkkey=std::move(entries);}
    if(j.contains("mkvalue")){Array(j.at("mkvalue"));std::vector<RegistryMakeValue> entries;for(auto const& entry:j.at("mkvalue"))entries.push_back(ParseRegistryMakeValue(entry,depth+1));value.mkvalue=std::move(entries);}
    if(j.contains("volatile"))value.Volatile=Boolean(j.at("volatile"));
    return value;
}
inline Json Describe(RegistryLayer const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.hosthive)j["hosthive"]=*value.hosthive;
    if(value.filepath)j["filepath"]=*value.filepath;
    if(value.identifier)j["identifier"]=*value.identifier;
    if(value.readonly)j["readonly"]=*value.readonly;
    if(value.immutable)j["immutable"]=*value.immutable;
    if(value.inherittrustclass)j["inherittrustclass"]=*value.inherittrustclass;
    if(value.trustedhive)j["trustedhive"]=*value.trustedhive;
    if(value.writethrough)j["writethrough"]=*value.writethrough;
    (void)ParseRegistryLayer(j,depth);return j;
}
inline RegistryLayer ParseRegistryLayer(Json const& j,unsigned depth)
{Keys(j,{"hosthive","filepath","identifier","readonly","immutable","inherittrustclass","trustedhive","writethrough"},depth);RegistryLayer value;
    if(j.contains("hosthive"))value.hosthive=Text(j.at("hosthive"));
    if(j.contains("filepath"))value.filepath=Text(j.at("filepath"));
    if(j.contains("identifier"))value.identifier=Guid(j.at("identifier"));
    if(j.contains("readonly"))value.readonly=Boolean(j.at("readonly"));
    if(j.contains("immutable"))value.immutable=Boolean(j.at("immutable"));
    if(j.contains("inherittrustclass"))value.inherittrustclass=Boolean(j.at("inherittrustclass"));
    if(j.contains("trustedhive"))value.trustedhive=Boolean(j.at("trustedhive"));
    if(j.contains("writethrough"))value.writethrough=Boolean(j.at("writethrough"));
    return value;
}
inline Json Describe(RegistryHiveStack const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.hive)j["hive"]=*value.hive;
    if(value.layer){Need(value.layer->size()<=128);j["layer"]=Json::array();for(auto const& entry:*value.layer)j["layer"].push_back(Describe(entry,depth+1));}
    if(value.mkkey){Need(value.mkkey->size()<=128);j["mkkey"]=Json::array();for(auto const& entry:*value.mkkey)j["mkkey"].push_back(Describe(entry,depth+1));}
    if(value.delkey){Need(value.delkey->size()<=128);j["delkey"]=Json::array();for(auto const& entry:*value.delkey)j["delkey"].push_back(Describe(entry,depth+1));}
    (void)ParseRegistryHiveStack(j,depth);return j;
}
inline RegistryHiveStack ParseRegistryHiveStack(Json const& j,unsigned depth)
{Keys(j,{"hive","layer","mkkey","delkey"},depth);RegistryHiveStack value;
    if(j.contains("hive"))value.hive=Text(j.at("hive"));
    if(j.contains("layer")){Array(j.at("layer"));std::vector<RegistryLayer> entries;for(auto const& entry:j.at("layer"))entries.push_back(ParseRegistryLayer(entry,depth+1));value.layer=std::move(entries);}
    if(j.contains("mkkey")){Array(j.at("mkkey"));std::vector<RegistryMakeKey> entries;for(auto const& entry:j.at("mkkey"))entries.push_back(ParseRegistryMakeKey(entry,depth+1));value.mkkey=std::move(entries);}
    if(j.contains("delkey")){Array(j.at("delkey"));std::vector<RegistryDeleteKey> entries;for(auto const& entry:j.at("delkey"))entries.push_back(ParseRegistryDeleteKey(entry,depth+1));value.delkey=std::move(entries);}
    return value;
}
inline Json Describe(RegistryRedirectionNode const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.containerpath)j["containerpath"]=*value.containerpath;
    if(value.hostpath)j["hostpath"]=*value.hostpath;
    if(value.hivestack)j["hivestack"]=*value.hivestack;
    if(value.access_mask)j["access_mask"]=*value.access_mask;
    if(value.trustedhive)j["trustedhive"]=*value.trustedhive;
    if(value.exitnode)j["exitnode"]=*value.exitnode;
    (void)ParseRegistryRedirectionNode(j,depth);return j;
}
inline RegistryRedirectionNode ParseRegistryRedirectionNode(Json const& j,unsigned depth)
{Keys(j,{"containerpath","hostpath","hivestack","access_mask","trustedhive","exitnode"},depth);RegistryRedirectionNode value;
    if(j.contains("containerpath"))value.containerpath=Text(j.at("containerpath"));
    if(j.contains("hostpath"))value.hostpath=Text(j.at("hostpath"));
    if(j.contains("hivestack"))value.hivestack=Text(j.at("hivestack"));
    if(j.contains("access_mask"))value.access_mask=static_cast<std::uint32_t>(Number(j.at("access_mask"),UINT32_MAX));
    if(j.contains("trustedhive"))value.trustedhive=Boolean(j.at("trustedhive"));
    if(j.contains("exitnode"))value.exitnode=Boolean(j.at("exitnode"));
    return value;
}
inline Json Describe(RegistrySymlink const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.key)j["key"]=*value.key;
    if(value.target)j["target"]=*value.target;
    (void)ParseRegistrySymlink(j,depth);return j;
}
inline RegistrySymlink ParseRegistrySymlink(Json const& j,unsigned depth)
{Keys(j,{"key","target"},depth);RegistrySymlink value;
    if(j.contains("key"))value.key=Text(j.at("key"));
    if(j.contains("target"))value.target=Text(j.at("target"));
    return value;
}
inline Json Describe(RegistryNamespace const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.symlink){Need(value.symlink->size()<=128);j["symlink"]=Json::array();for(auto const& entry:*value.symlink)j["symlink"].push_back(Describe(entry,depth+1));}
    if(value.redirectionnode){Need(value.redirectionnode->size()<=128);j["redirectionnode"]=Json::array();for(auto const& entry:*value.redirectionnode)j["redirectionnode"].push_back(Describe(entry,depth+1));}
    if(value.hivestack){Need(value.hivestack->size()<=128);j["hivestack"]=Json::array();for(auto const& entry:*value.hivestack)j["hivestack"].push_back(Describe(entry,depth+1));}
    (void)ParseRegistryNamespace(j,depth);return j;
}
inline RegistryNamespace ParseRegistryNamespace(Json const& j,unsigned depth)
{Keys(j,{"symlink","redirectionnode","hivestack"},depth);RegistryNamespace value;
    if(j.contains("symlink")){Array(j.at("symlink"));std::vector<RegistrySymlink> entries;for(auto const& entry:j.at("symlink"))entries.push_back(ParseRegistrySymlink(entry,depth+1));value.symlink=std::move(entries);}
    if(j.contains("redirectionnode")){Array(j.at("redirectionnode"));std::vector<RegistryRedirectionNode> entries;for(auto const& entry:j.at("redirectionnode"))entries.push_back(ParseRegistryRedirectionNode(entry,depth+1));value.redirectionnode=std::move(entries);}
    if(j.contains("hivestack")){Array(j.at("hivestack"));std::vector<RegistryHiveStack> entries;for(auto const& entry:j.at("hivestack"))entries.push_back(ParseRegistryHiveStack(entry,depth+1));value.hivestack=std::move(entries);}
    return value;
}
inline Json Describe(NetworkNamespace const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.compartment)j["compartment"]=*value.compartment;
    (void)ParseNetworkNamespace(j,depth);return j;
}
inline NetworkNamespace ParseNetworkNamespace(Json const& j,unsigned depth)
{Keys(j,{"compartment"},depth);NetworkNamespace value;
    if(j.contains("compartment"))value.compartment=Text(j.at("compartment"));
    return value;
}
inline Json Describe(HostFiles const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.base_image_path)j["base_image_path"]=*value.base_image_path;
    if(value.sandbox_path)j["sandbox_path"]=*value.sandbox_path;
    if(value.file){Need(value.file->size()<=128);j["file"]=Json::array();for(auto const& entry:*value.file)j["file"].push_back(entry);}
    (void)ParseHostFiles(j,depth);return j;
}
inline HostFiles ParseHostFiles(Json const& j,unsigned depth)
{Keys(j,{"base_image_path","sandbox_path","file"},depth);HostFiles value;
    if(j.contains("base_image_path"))value.base_image_path=Text(j.at("base_image_path"));
    if(j.contains("sandbox_path"))value.sandbox_path=Text(j.at("sandbox_path"));
    if(j.contains("file")){Array(j.at("file"));std::vector<std::string> entries;for(auto const& entry:j.at("file"))entries.push_back(Text(entry));value.file=std::move(entries);}
    return value;
}
inline Json Describe(NamespaceExtras const& value,unsigned depth)
{Need(depth<=16);Json j=Json::object();
    if(value.job)j["job"]=Describe(*value.job,depth+1);
    if(value.filesystem)j["filesystem"]=Describe(*value.filesystem,depth+1);
    if(value.mountmgr)j["mountmgr"]=Describe(*value.mountmgr,depth+1);
    if(value.namedpipe)j["namedpipe"]=Describe(*value.namedpipe,depth+1);
    if(value.ob)j["ob"]=Describe(*value.ob,depth+1);
    if(value.registry)j["registry"]=Describe(*value.registry,depth+1);
    if(value.network)j["network"]=Describe(*value.network,depth+1);
    if(value.hostfiles)j["hostfiles"]=Describe(*value.hostfiles,depth+1);
    (void)ParseNamespaceExtras(j,depth);return j;
}
inline NamespaceExtras ParseNamespaceExtras(Json const& j,unsigned depth)
{Keys(j,{"job","filesystem","mountmgr","namedpipe","ob","registry","network","hostfiles"},depth);NamespaceExtras value;
    if(j.contains("job"))value.job=ParseJobNamespace(j.at("job"),depth+1);
    if(j.contains("filesystem"))value.filesystem=ParseFilesystemNamespace(j.at("filesystem"),depth+1);
    if(j.contains("mountmgr"))value.mountmgr=ParseMountManagerNamespace(j.at("mountmgr"),depth+1);
    if(j.contains("namedpipe"))value.namedpipe=ParseNamedPipeNamespace(j.at("namedpipe"),depth+1);
    if(j.contains("ob"))value.ob=ParseObjectNamespace(j.at("ob"),depth+1);
    if(j.contains("registry"))value.registry=ParseRegistryNamespace(j.at("registry"),depth+1);
    if(j.contains("network"))value.network=ParseNetworkNamespace(j.at("network"),depth+1);
    if(j.contains("hostfiles"))value.hostfiles=ParseHostFiles(j.at("hostfiles"),depth+1);
    return value;
}
}
