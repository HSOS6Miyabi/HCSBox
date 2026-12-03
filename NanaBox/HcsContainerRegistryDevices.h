// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcnNetworkOwnership.h"
#include "HcsContainerDeviceNamespace.h"
#include <variant>
#include <Windows.h>
#include <winrt/base.h>
#include <vector>
#include <stdexcept>
#include <cstdint>
#include <algorithm>
#include <cctype>
#include <optional>
#include <set>
#include <limits>

namespace NanaBox::ContainerExtras
{
using Json=nlohmann::json;
inline void Need(bool ok,char const* message){if(!ok)throw std::invalid_argument(message);}
inline void Supported(bool ok,char const* message){if(!ok)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),winrt::to_hstring(message));}
inline void Fields(Json const& j,std::initializer_list<char const*> names)
{Need(j.is_object()&&j.size()==names.size(),"Unexpected registry/device fields");for(auto n:names)Need(j.contains(n),"Missing registry/device field");}
inline std::string Text(Json const& j,std::size_t limit,bool empty=false)
{Need(j.is_string(),"Expected text");auto s=j.get<std::string>();Need((empty||!s.empty())&&s.size()<=limit&&s.find('\0')==s.npos,"Invalid text length or embedded NUL");return s;}
inline std::string Guid(Json const& j)
{auto s=HcnNetworkOwnership::GuidKey(Text(j,38));Need(!s.empty(),"Expected nonzero GUID");return s;}
// Microsoft lists only these interface classes for managed process-container
// sharing; other GUIDs are explicitly documented as undefined behavior.
inline std::vector<std::pair<std::string,std::string>> const& OfficialDeviceClasses()
{static std::vector<std::pair<std::string,std::string>> const value={{"916ef1cb-8426-468d-a6f7-9ae8076881b3","GPIO"},{"a11ee3c6-8421-4202-a3e7-b91ff90188e4","I2C bus"},{"86e0d1e0-8089-11d0-9ce4-08003e301f73","COM port"},{"dcde6af9-6610-4285-828f-caaf78c424cc","SPI bus"},{"5b45201d-f2f2-4f3b-85bb-30ff1f953599","DirectX GPU"}};return value;}
inline std::string DeviceClass(Json const& value)
{auto id=Guid(value);bool allowed=false;for(auto const& row:OfficialDeviceClasses())allowed=allowed||row.first==id;Supported(allowed,"Unsupported: managed container device sharing accepts only Microsoft-documented GPIO, I2C, COM, SPI and DirectX GPU interface classes");return id;}
inline std::string Fold(std::string s){std::transform(s.begin(),s.end(),s.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});return s;}
inline std::uint64_t Number(Json const& j,std::uint64_t maximum)
{Need(j.is_number_unsigned()||(j.is_number_integer()&&j.get<std::int64_t>()>=0),"Expected unsigned integer");auto n=j.get<std::uint64_t>();Need(n<=maximum,"Integer out of range");return n;}
inline bool Boolean(Json const& j){Need(j.is_boolean(),"Expected boolean");return j.get<bool>();}
inline void Array(Json const& j,std::size_t maximum){Need(j.is_array()&&j.size()<=maximum,"Invalid collection or too many entries");}
inline std::string RelativeKey(Json const& j)
{
    auto s=Text(j,2048);Need(s.front()!='\\'&&s.back()!='\\'&&s.find('/')==s.npos,"Use a hive-relative registry key");
    std::size_t start=0;while(start<s.size()){auto end=s.find('\\',start);if(end==s.npos)end=s.size();auto part=s.substr(start,end-start);Need(!part.empty()&&part!="."&&part!="..","Invalid registry key component");start=end+1;}return s;
}
inline int Ordinal(std::string const& a,std::string const& b)
{auto left=winrt::to_hstring(a),right=winrt::to_hstring(b);auto result=::CompareStringOrdinal(left.c_str(),static_cast<int>(left.size()),right.c_str(),static_cast<int>(right.size()),TRUE);Need(result!=0,"Invalid Unicode registry identity");return result;}
struct OrdinalLess {bool operator()(std::string const& a,std::string const& b)const{return Ordinal(a,b)==CSTR_LESS_THAN;}};
struct ValueIdentityLess
{bool operator()(std::pair<std::string,std::string> const& a,std::pair<std::string,std::string> const& b)const{auto keys=Ordinal(a.first,b.first);return keys==CSTR_LESS_THAN||(keys==CSTR_EQUAL&&Ordinal(a.second,b.second)==CSTR_LESS_THAN);}};
inline bool KeyContains(std::string const& parent,std::string const& child)
{auto a=winrt::to_hstring(parent),b=winrt::to_hstring(child);if(b.size()<a.size())return false;auto result=::CompareStringOrdinal(a.c_str(),static_cast<int>(a.size()),b.c_str(),static_cast<int>(a.size()),TRUE);Need(result!=0,"Invalid Unicode registry identity");return result==CSTR_EQUAL&&(b.size()==a.size()||b.c_str()[a.size()]==L'\\');}
enum class Hive {System,Software,Security,Sam};
inline char const* HiveName(Hive h){switch(h){case Hive::System:return "System";case Hive::Software:return "Software";case Hive::Security:return "Security";case Hive::Sam:return "Sam";}throw std::invalid_argument("Unknown registry hive");}
struct Key {Hive Root=Hive::Software;std::string Name;bool Volatile=false;};
inline Json Describe(Key const& k){(void)RelativeKey(k.Name);return {{"Hive",HiveName(k.Root)},{"Name",k.Name},{"Volatile",k.Volatile}};}
inline Key ParseKey(Json const& j)
{Fields(j,{"Hive","Name","Volatile"});auto h=Text(j.at("Hive"),16);Hive root;if(h=="System")root=Hive::System;else if(h=="Software")root=Hive::Software;else if(h=="Security")root=Hive::Security;else if(h=="Sam")root=Hive::Sam;else throw std::invalid_argument("Unknown registry hive");return {root,RelativeKey(j.at("Name")),Boolean(j.at("Volatile"))};}
struct StringData {std::string Value;bool Expanded=false;};
struct BinaryData {std::string Base64;std::optional<std::uint32_t> CustomType;bool None=false;};
struct MultiStringData {std::vector<std::string> Values;};
using Data=std::variant<StringData,BinaryData,std::uint32_t,std::uint64_t,MultiStringData>;
inline std::string EncodeBase64(std::vector<std::uint8_t> const& bytes)
{constexpr char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";std::string out;for(std::size_t i=0;i<bytes.size();i+=3){auto n=static_cast<unsigned>(bytes[i])<<16;if(i+1<bytes.size())n|=static_cast<unsigned>(bytes[i+1])<<8;if(i+2<bytes.size())n|=bytes[i+2];out+=alphabet[(n>>18)&63];out+=alphabet[(n>>12)&63];out+=i+1<bytes.size()?alphabet[(n>>6)&63]:'=';out+=i+2<bytes.size()?alphabet[n&63]:'=';}return out;}
inline std::string MultiStringBinary(std::vector<std::string> const& values)
{
    Need(values.size()<=128,"Too many multi-string entries");std::vector<std::uint8_t> bytes;auto unit=[&](std::uint32_t u){bytes.push_back(static_cast<std::uint8_t>(u&255));bytes.push_back(static_cast<std::uint8_t>(u>>8));Need(bytes.size()<=65536,"Multi-string exceeds 64 KiB");};
    for(auto const& value:values){(void)Text(value,65536);for(std::size_t pos=0;pos<value.size();){auto first=static_cast<unsigned char>(value[pos++]);std::uint32_t cp=first;unsigned more=0;if(first>=0xC2&&first<=0xDF){cp=first&31;more=1;}else if(first>=0xE0&&first<=0xEF){cp=first&15;more=2;}else if(first>=0xF0&&first<=0xF4){cp=first&7;more=3;}else Need(first<128,"Invalid UTF-8");Need(pos+more<=value.size(),"Truncated UTF-8");for(unsigned i=0;i<more;++i){auto c=static_cast<unsigned char>(value[pos++]);Need((c&0xC0)==0x80,"Invalid UTF-8 continuation");cp=(cp<<6)|(c&63);}Need((more!=1||cp>=0x80)&&(more!=2||cp>=0x800)&&(more!=3||cp>=0x10000)&&cp<=0x10FFFF&&!(cp>=0xD800&&cp<=0xDFFF),"Invalid UTF-8 code point");if(cp<=0xFFFF)unit(cp);else{cp-=0x10000;unit(0xD800+(cp>>10));unit(0xDC00+(cp&1023));}}unit(0);}unit(0);return EncodeBase64(bytes);
}
struct Value {Key Target;std::string Name;Data Payload=StringData{};};
inline std::string Base64(Json const& j)
{
    auto s=Text(j,87384,true);Need(s.size()%4==0,"Binary data must be padded base64");std::size_t padding=0;
    for(std::size_t i=0;i<s.size();++i){auto c=s[i];if(c=='='){++padding;Need(i>=s.size()-2&&padding<=2,"Invalid base64 padding");}else{Need(!padding&&((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='+'||c=='/'),"Invalid base64 data");}}
    if(padding){auto c=s[s.size()-padding-1];auto bits=c>='A'&&c<='Z'?c-'A':c>='a'&&c<='z'?c-'a'+26:c>='0'&&c<='9'?c-'0'+52:c=='+'?62:63;Need((bits&(padding==2?15:3))==0,"Noncanonical base64 padding bits");}return s;
}
inline Json Describe(Value const& v)
{
    auto name=Text(v.Name,16383,true);Json j{{"Key",Describe(v.Target)},{"Name",name}};
    if(auto stringData=std::get_if<StringData>(&v.Payload)){j["Type"]=stringData->Expanded?"ExpandedString":"String";j["StringValue"]=Text(stringData->Value,65536,true);}
    else if(auto binaryData=std::get_if<BinaryData>(&v.Payload)){Need(!(binaryData->None&&binaryData->CustomType),"None cannot use CustomType");j["Type"]=binaryData->CustomType?"CustomType":binaryData->None?"None":"Binary";j["BinaryValue"]=Base64(binaryData->Base64);if(binaryData->CustomType)j["CustomType"]=*binaryData->CustomType;}
    else if(auto dwordData=std::get_if<std::uint32_t>(&v.Payload)){j["Type"]="DWord";j["DWordValue"]=*dwordData;}
    else if(auto multiStringData=std::get_if<MultiStringData>(&v.Payload)){(void)MultiStringBinary(multiStringData->Values);j["Type"]="MultiString";j["StringValues"]=multiStringData->Values;}
    else {j["Type"]="QWord";j["QWordValue"]=std::get<std::uint64_t>(v.Payload);}return j;
}
inline Value ParseValue(Json const& j)
{
    Need(j.is_object()&&j.contains("Type"),"Missing registry value type");auto type=Text(j.at("Type"),20);Value v;
    if(type=="String"||type=="ExpandedString"){Fields(j,{"Key","Name","Type","StringValue"});v.Payload=StringData{Text(j.at("StringValue"),65536,true),type=="ExpandedString"};}
    else if(type=="Binary"||type=="None"||type=="CustomType")
    {if(type=="CustomType")Fields(j,{"Key","Name","Type","BinaryValue","CustomType"});else Fields(j,{"Key","Name","Type","BinaryValue"});BinaryData b{Base64(j.at("BinaryValue")),{},type=="None"};if(type=="CustomType")b.CustomType=static_cast<std::uint32_t>(Number(j.at("CustomType"),UINT32_MAX));v.Payload=std::move(b);}
    else if(type=="DWord"){Fields(j,{"Key","Name","Type","DWordValue"});v.Payload=static_cast<std::uint32_t>(Number(j.at("DWordValue"),UINT32_MAX));}
    else if(type=="QWord"){Fields(j,{"Key","Name","Type","QWordValue"});v.Payload=Number(j.at("QWordValue"),UINT64_MAX);}
    else if(type=="MultiString"){Fields(j,{"Key","Name","Type","StringValues"});Array(j.at("StringValues"),128);MultiStringData data;for(auto const& item:j.at("StringValues"))data.Values.push_back(Text(item,65536));(void)MultiStringBinary(data.Values);v.Payload=std::move(data);}
    else throw std::invalid_argument("Unknown registry value type");
    v.Target=ParseKey(j.at("Key"));v.Name=Text(j.at("Name"),16383,true);return v;
}
struct Registry {std::vector<Value> AddValues;std::vector<Key> DeleteKeys;};
enum class DeviceKind {ClassGuid,DeviceInstance,GpuMirror};
struct Device {DeviceKind Kind=DeviceKind::ClassGuid;std::string Identifier;};
inline Json Describe(Device const& d)
{
    switch(d.Kind){case DeviceKind::ClassGuid:return {{"Type","ClassGuid"},{"InterfaceClassGuid",DeviceClass(d.Identifier)}};
    case DeviceKind::DeviceInstance:return {{"Type","DeviceInstance"},{"LocationPath",Text(d.Identifier,4096)}};
    case DeviceKind::GpuMirror:Need(d.Identifier.empty(),"GPU mirror has no selector");return {{"Type","GpuMirror"}};}throw std::invalid_argument("Unknown device kind");
}
inline Device ParseDevice(Json const& j)
{
    Need(j.is_object()&&j.contains("Type"),"Missing device type");auto type=Text(j.at("Type"),20);
    if(type=="ClassGuid"){Fields(j,{"Type","InterfaceClassGuid"});return {DeviceKind::ClassGuid,DeviceClass(j.at("InterfaceClassGuid"))};}
    if(type=="DeviceInstance"){Fields(j,{"Type","LocationPath"});return {DeviceKind::DeviceInstance,Text(j.at("LocationPath"),4096)};}
    if(type=="GpuMirror"){Fields(j,{"Type"});return {DeviceKind::GpuMirror,{}};}throw std::invalid_argument("Unknown device type");
}
// A typed, device-only subset of the schema 2.3 device extension namespace.
// Other Namespace branches deliberately remain outside this feature.
enum class InterfaceKind {Inherit,DeviceInstance,ClassGuid};
struct Interface {InterfaceKind Kind=InterfaceKind::ClassGuid;std::string Id;bool Recurse=false;};
struct Category {std::string Name;std::vector<Interface> Interfaces;};
struct Instance {std::string Id,LocationPath,PortName;std::vector<Interface> Interfaces;};
struct Extension {Category Trigger;bool RequiresDriverStore=false;std::vector<Category> Categories;std::vector<Instance> Instances;bool HasDevice=true;ContainerNamespaces::NamespaceExtras Components;};
inline Json DescribeInterfaces(std::vector<Interface> const& rows,bool inherit)
{
    Need(!rows.empty()&&rows.size()<=32,"Select 1 through 32 interfaces");Json out=Json::array();std::set<std::string> ids;
    for(auto const& r:rows){Need(r.Kind==InterfaceKind::ClassGuid||r.Kind==InterfaceKind::DeviceInstance||(inherit&&r.Kind==InterfaceKind::Inherit),"Invalid interface type for this context");auto id=DeviceClass(r.Id);Need(ids.emplace(id).second,"Duplicate interface GUID");out.push_back({{"type",r.Kind==InterfaceKind::Inherit?"Inherit":r.Kind==InterfaceKind::DeviceInstance?"DeviceInstance":"ClassGuid"},{"identifier",id},{"recurse",r.Recurse}});}return out;
}
inline std::vector<Interface> ParseInterfaces(Json const& j,bool inherit)
{
    Array(j,32);std::vector<Interface> rows;for(auto const& r:j){Fields(r,{"type","identifier","recurse"});auto type=Text(r.at("type"),20);InterfaceKind kind;
    if(type=="ClassGuid")kind=InterfaceKind::ClassGuid;else if(type=="DeviceInstance")kind=InterfaceKind::DeviceInstance;else if(type=="Inherit"&&inherit)kind=InterfaceKind::Inherit;else throw std::invalid_argument("Invalid interface type");rows.push_back({kind,DeviceClass(r.at("identifier")),Boolean(r.at("recurse"))});}(void)DescribeInterfaces(rows,inherit);return rows;
}
inline Json Describe(Category const& c,bool inherit){return {{"name",Text(c.Name,256)},{"interface_class",DescribeInterfaces(c.Interfaces,inherit)}};}
inline Category ParseCategory(Json const& j,bool inherit){Fields(j,{"name","interface_class"});return {Text(j.at("name"),256),ParseInterfaces(j.at("interface_class"),inherit)};}
inline Json Describe(Extension const& e)
{
    Need(e.Categories.size()<=32&&e.Instances.size()<=32&&(!e.HasDevice||!e.Categories.empty()||!e.Instances.empty()),"Select 1 through 32 device namespace entries");Need(e.HasDevice||(e.Categories.empty()&&e.Instances.empty()&&!e.RequiresDriverStore),"Device fields require a device namespace");Json cats=Json::array(),instances=Json::array();std::set<std::string> names,ids;
    for(auto const& c:e.Categories){Need(names.emplace(Fold(c.Name)).second,"Duplicate device category");cats.push_back(Describe(c,true));}
    for(auto const& i:e.Instances){Need(ids.emplace(Fold(i.Id)).second,"Duplicate device instance");instances.push_back({{"id",Text(i.Id,4096)},{"location_path",Text(i.LocationPath,4096,true)},{"port_name",Text(i.PortName,256,true)},{"interface_class",DescribeInterfaces(i.Interfaces,true)}});}
    auto ns=ContainerNamespaces::Describe(e.Components);if(e.HasDevice)ns["device"]={{"requires_driverstore",e.RequiresDriverStore},{"device_category",cats},{"device_instance",instances}};Need(!ns.empty(),"Select a namespace component");return {{"device_category",Describe(e.Trigger,false)},{"namespace",ns}};
}
inline Extension ParseExtension(Json const& j)
{
    Fields(j,{"device_category","namespace"});auto ns=j.at("namespace");Need(ns.is_object(),"Expected namespace components");Extension e;e.Trigger=ParseCategory(j.at("device_category"),false);e.HasDevice=ns.contains("device");
    if(e.HasDevice){auto const& d=ns.at("device");Fields(d,{"requires_driverstore","device_category","device_instance"});Array(d.at("device_category"),32);Array(d.at("device_instance"),32);e.RequiresDriverStore=Boolean(d.at("requires_driverstore"));
    for(auto const& c:d.at("device_category"))e.Categories.push_back(ParseCategory(c,true));
    for(auto const& i:d.at("device_instance")){Fields(i,{"id","location_path","port_name","interface_class"});e.Instances.push_back({Text(i.at("id"),4096),Text(i.at("location_path"),4096,true),Text(i.at("port_name"),256,true),ParseInterfaces(i.at("interface_class"),true)});}ns.erase("device");}
    e.Components=ContainerNamespaces::ParseNamespaceExtras(ns);(void)Describe(e);return e;
}
struct Settings
{
    std::optional<Registry> Changes;std::vector<Device> Devices;std::vector<Extension> Extensions;
    bool Configured()const noexcept{return Changes.has_value()||!Devices.empty()||!Extensions.empty();}
};
inline Json Describe(Settings const& s)
{
    Need(s.Devices.size()<=32&&s.Extensions.size()<=16,"Too many device assignments or extensions");Json j{{"RegistryChanges",nullptr},{"AssignedDevices",Json::array()},{"AdditionalDeviceNamespace",nullptr}};
    if(s.Changes){auto const& r=*s.Changes;Need(r.AddValues.size()<=128&&r.DeleteKeys.size()<=128&&(!r.AddValues.empty()||!r.DeleteKeys.empty()),"Select registry changes");Json adds=Json::array(),deletes=Json::array();std::set<std::string,OrdinalLess> keys;std::set<std::pair<std::string,std::string>,ValueIdentityLess> values;
    for(auto const& k:r.DeleteKeys){auto identity=std::string(HiveName(k.Root))+"\\"+k.Name;Need(keys.emplace(identity).second,"Duplicate deleted registry key");deletes.push_back(Describe(k));}
    for(auto const& v:r.AddValues){auto key=std::string(HiveName(v.Target.Root))+"\\"+v.Target.Name;Need(values.emplace(key,v.Name).second,"Duplicate registry value");for(auto const& deleted:keys)Need(!KeyContains(deleted,key),"Added registry value conflicts with a deleted key");adds.push_back(Describe(v));}j["RegistryChanges"]={{"AddValues",adds},{"DeleteKeys",deletes}};}
    std::set<std::string> devices,extensions;bool gpu=false;for(auto const& d:s.Devices){auto native=Describe(d);Need(devices.emplace(Fold(native.dump())).second,"Duplicate device assignment");gpu=gpu||d.Kind==DeviceKind::GpuMirror;j["AssignedDevices"].push_back(native);}Need(!gpu||s.Devices.size()==1,"GPU mirror cannot be combined with other assignments");
    if(!s.Extensions.empty()){Json list=Json::array();for(auto const& e:s.Extensions){Need(extensions.emplace(Fold(e.Trigger.Name)).second,"Duplicate extension trigger");list.push_back(Describe(e));}j["AdditionalDeviceNamespace"]={{"device_extension",list}};}Need(j.dump().size()<=262144,"Registry/device configuration exceeds 256 KiB");return j;
}
inline Settings Parse(Json const& j)
{
    Fields(j,{"RegistryChanges","AssignedDevices","AdditionalDeviceNamespace"});Settings s;
    if(!j.at("RegistryChanges").is_null()){auto const& r=j.at("RegistryChanges");Fields(r,{"AddValues","DeleteKeys"});Array(r.at("AddValues"),128);Array(r.at("DeleteKeys"),128);Registry changes;for(auto const& v:r.at("AddValues"))changes.AddValues.push_back(ParseValue(v));for(auto const& k:r.at("DeleteKeys"))changes.DeleteKeys.push_back(ParseKey(k));s.Changes=std::move(changes);}
    Array(j.at("AssignedDevices"),32);for(auto const& d:j.at("AssignedDevices"))s.Devices.push_back(ParseDevice(d));
    if(!j.at("AdditionalDeviceNamespace").is_null()){auto const& ns=j.at("AdditionalDeviceNamespace");Fields(ns,{"device_extension"});Array(ns.at("device_extension"),16);Need(!ns.at("device_extension").empty(),"Empty device namespace");for(auto const& e:ns.at("device_extension"))s.Extensions.push_back(ParseExtension(e));}(void)Describe(s);return s;
}
inline void RequireNativeNamespaceContract(Settings const& s)
{for(auto const& extension:s.Extensions){auto const& n=extension.Components;Supported(!n.job&&!n.filesystem&&!n.mountmgr&&!n.namedpipe&&!n.registry&&!n.network&&!n.hostfiles,"Unsupported: the current Microsoft device-extension contract confirms only object and device namespace branches; generic Namespace fields are not guessed into a device extension");}}
inline Json Native(Settings const& s)
{RequireNativeNamespaceContract(s);auto j=Describe(s);if(j["RegistryChanges"].is_null())j.erase("RegistryChanges");else for(auto& value:j["RegistryChanges"]["AddValues"])if(value.at("Type")=="MultiString")
    {// HCS CustomType explicitly consumes raw registry data from BinaryValue.
     // REG_MULTI_SZ is 7: UTF-16LE NUL-separated strings, double-NUL terminated.
     // This avoids inventing an undocumented named-MultiString StringValue encoding.
     auto strings=value.at("StringValues").get<std::vector<std::string>>();value.erase("StringValues");value["Type"]="CustomType";value["CustomType"]=7;value["BinaryValue"]=MultiStringBinary(strings);}if(j["AssignedDevices"].empty())j.erase("AssignedDevices");else for(auto& d:j["AssignedDevices"])if(d.at("Type")=="ClassGuid")d.erase("Type");if(j["AdditionalDeviceNamespace"].is_null())j.erase("AdditionalDeviceNamespace");return j;}
inline unsigned SchemaMinor(Settings const& s){if(!s.Extensions.empty())return 3;for(auto const& d:s.Devices)if(d.Kind!=DeviceKind::ClassGuid)return 2;return 1;}
}
