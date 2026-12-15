// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/WindowsGuestToolNativeFrame.h"
#include <cassert>
#include <limits>
#include <string>

using namespace NanaBox::GuestToolOwnedUpdate;
template<class Action> void Reject(Action action)
{
    bool refused=false;
    try{action();}catch(std::runtime_error const&){refused=true;}
    assert(refused);
}
int main()
{
    auto manifest=EncodeStageManifest(3,{},2,{});
    std::vector<unsigned char> frame(manifest.begin(),manifest.end());
    frame.insert(frame.end(),64,7);
    frame.insert(frame.end(),{1,2,3,4,5});
    auto parsed=DecodeNativeStagePackage(frame.data(),frame.size());
    assert(parsed.Manifest==manifest&&parsed.Signature[63]==7);
    assert((parsed.Core==std::vector<unsigned char>{1,2,3}));
    assert((parsed.Uninstaller==std::vector<unsigned char>{4,5}));
    for(unsigned offset:{0u,7u,8u,11u,44u,47u})
    {
        auto invalid=frame;
        ++invalid[offset];
        Reject([&]{DecodeNativeStagePackage(invalid.data(),invalid.size());});
    }
    Reject([&]{DecodeNativeStagePackage(frame.data(),frame.size()-1);});
    Reject([&]{DecodeNativeStagePackage(frame.data(),NativeStageOverhead+NativeStageMaxCore+NativeStageMaxUninstaller+1);});
    Reject([&]{DecodeNativeStagePackage(nullptr,frame.size());});
    frame.push_back(0);
    Reject([&]{DecodeNativeStagePackage(frame.data(),frame.size());});
    assert(ParseDetachedHandle(L"27")==27);
    auto max=std::to_wstring((std::numeric_limits<std::uintptr_t>::max)());
    Reject([&]{ParseDetachedHandle(max.c_str());});
    Reject([&]{ParseDetachedHandle((max+L"9").c_str());});
    for(auto bad:{L"",L"0",L"027",L"+27",L"-1",L" 27",L"27 ",L"0xAB",static_cast<wchar_t const*>(nullptr)})
        Reject([&]{ParseDetachedHandle(bad);});
}
