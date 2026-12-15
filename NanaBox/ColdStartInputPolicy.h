// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace NanaBox::DelegatedColdStart
{
    enum class ReferenceRole { Kernel, Initrd, Optical, Disk, Parent, Vmgs, Vmrs };
    enum class DiskSubtype { Fixed, Dynamic, Differencing };
    inline constexpr std::size_t MaxDepth=32, MaxDisks=32, MaxInputs=256;
    inline void RequireReference(bool v)
    {if(!v)throw std::invalid_argument("The delegated cold start does not have an exact protected host input.");}

    // Values originate only from the trusted typed model, never the RPC.
    struct Reference
    {
        ReferenceRole Role;
        std::wstring Path;
        std::string Controller;
        std::uint32_t Lun=0;
        bool operator==(Reference const&)const=default;
    };
    struct FileIdentity
    {
        std::string FileId;
        std::uint64_t Creation=0;
        bool operator==(FileIdentity const&)const=default;
        bool operator<(FileIdentity const& a)const
        {return std::pair{FileId,Creation}<std::pair{a.FileId,a.Creation};}
    };
    struct Metadata
    {
        DiskSubtype Subtype;
        std::string Identifier, ParentIdentifier;
        std::vector<std::wstring> Candidates;
        bool operator==(Metadata const&)const=default;
    };
    struct Link
    {
        std::wstring Path;
        FileIdentity Identity;
        Metadata Disk;
    };
    inline bool ReadOnly(ReferenceRole r)
    {return r==ReferenceRole::Kernel||r==ReferenceRole::Initrd||r==ReferenceRole::Optical||r==ReferenceRole::Parent;}

    // Split the bounded native single-string or MULTI_SZ reply without
    // following any locator. Add a separate provider-resolution readback only
    // after trusted, non-substitutable candidate paths have been acquired.
    inline std::vector<std::wstring> DecodeLocators(std::wstring_view buffer,bool resolved)
    {
        std::vector<std::wstring> paths;std::size_t begin=0;
        while(begin<buffer.size()&&buffer[begin])
        {
            auto end=buffer.find(L'\0',begin);
            RequireReference(end!=buffer.npos&&end-begin<=8192&&paths.size()<16);
            paths.emplace_back(buffer.substr(begin,end-begin));begin=end+1;
            if(resolved)break;
        }
        RequireReference(!paths.empty()&&(resolved||(begin<buffer.size()&&!buffer[begin])));
        return paths;
    }
    // Probe owns retained path pins for FIRST and for each candidate, including
    // trusted nearest-existing parents for absent candidates. Locator resolves
    // lexical aliases only; it must never probe a parent before it pins it.
    template<class Backend>
    std::vector<Link> WalkChain(Backend& backend,std::wstring first)
    {
        std::vector<Link> result;
        std::set<FileIdentity> visited;
        std::string expected;
        std::size_t attempts=0;
        for(auto path=std::move(first);;)
        {
            RequireReference(result.size()<MaxDepth);
            auto file=backend.Pin(path,result.empty()?ReferenceRole::Disk:ReferenceRole::Parent,false);
            RequireReference(file.has_value()&&!file->FileId.empty()&&file->Creation&&visited.emplace(*file).second);
            auto descriptor=backend.Disk(path);
            RequireReference(!descriptor.Identifier.empty()&&(expected.empty()||expected==descriptor.Identifier));
            result.push_back({path,*file,descriptor});
            if(descriptor.Subtype!=DiskSubtype::Differencing)
            {
                RequireReference((descriptor.Subtype==DiskSubtype::Fixed||descriptor.Subtype==DiskSubtype::Dynamic)&&
                    descriptor.Candidates.empty()&&descriptor.ParentIdentifier.empty());
                break;
            }
            RequireReference(!descriptor.ParentIdentifier.empty()&&!descriptor.Candidates.empty()&&descriptor.Candidates.size()<=16);
            std::optional<FileIdentity> target;
            std::wstring selected;
            for(auto const& locator:descriptor.Candidates)
            {
                RequireReference(++attempts<=MaxInputs);
                auto candidate=backend.Locator(path,locator);
                auto identity=backend.Pin(candidate,ReferenceRole::Parent,true);
                if(!identity)continue;
                if(!target){target=*identity;selected=std::move(candidate);}
                else RequireReference(*target==*identity);
            }
            RequireReference(target.has_value()&&!selected.empty());
            expected=std::move(descriptor.ParentIdentifier);path=std::move(selected);
        }
        // Only now may the provider follow its native stored paths. Every
        // followed link must identify the already pinned next parent.
        for(std::size_t i=1;i<result.size();++i)
            RequireReference(backend.ProviderParent(result[i-1].Path)==result[i].Identity);
        return result;
    }

    // A backing file may be shared only as a read-only differencing parent.
    // Duplicate optical or boot paths are rejected too, so roles can't
    // silently acquire a stronger ACL or switch mutable inputs.
    class Identities
    {
        std::map<FileIdentity,ReferenceRole> Used;
    public:
        void Add(FileIdentity identity,ReferenceRole role)
        {
            auto [it,added]=Used.emplace(std::move(identity),role);
            RequireReference(added||(it->second==ReferenceRole::Parent&&role==ReferenceRole::Parent));
        }
    };
}
