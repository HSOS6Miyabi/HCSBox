// Standalone lab diagnostic, not built into HCSBox or Guest Tool.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstring>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winioctl.h>
#include <vmgenerationcounter.h>
#endif

using Id=std::array<unsigned char,16>;
bool Valid(Id const& id) noexcept
{
    return std::any_of(id.begin(),id.end(),[](unsigned char byte){return byte!=0;});
}
bool Decode(char const* text,Id& id) noexcept
{
    if(std::strlen(text)!=32)return false;
    auto nibble=[](char c){return c>='0'&&c<='9'?c-'0':
        c>='a'&&c<='f'?10+c-'a':-1;};
    for(std::size_t i=0;i<id.size();++i)
    {
        const auto hi=nibble(text[2*i]),lo=nibble(text[2*i+1]);
        if(hi<0||lo<0)return false;
        id[i]=static_cast<unsigned char>((hi<<4)|lo);
    }
    return Valid(id);
}
constexpr bool ExactRead(bool ok,std::size_t size) noexcept
{
    return ok&&size==sizeof(Id);
}
static_assert(!ExactRead(false,16)&&!ExactRead(true,0)&&!ExactRead(true,15)&&
    !ExactRead(true,17)&&ExactRead(true,16));

#ifdef _WIN32
int Sample()
{
    // The SDK requires both access rights for this IOCTL. The only operation
    // issued is one documented zero-input READ; no WriteFile, waits for
    // change, driver installation, enumeration or arbitrary IOCTL selector.
    const auto device=::CreateFileW(L"\\\\.\\VmGenerationCounter",GENERIC_READ|GENERIC_WRITE,
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr);
    if(device==INVALID_HANDLE_VALUE)
    {
        std::fprintf(stderr,"Generation sample unavailable (open error %lu).\n",::GetLastError());
        return 1;
    }
    VM_GENCOUNTER raw{};DWORD size=0;
    const auto ok=::DeviceIoControl(device,IOCTL_VMGENCOUNTER_READ,nullptr,0,&raw,
        static_cast<DWORD>(sizeof(raw)),&size,nullptr);
    const auto error=ok ? 0ul : ::GetLastError();
    ::CloseHandle(device);
    Id id{};
    static_assert(sizeof(raw)==sizeof(id));
    if(!ExactRead(ok!=FALSE,size))
    {
        std::fprintf(stderr,"Generation sample unavailable (read error %lu; returned %lu bytes).\n",error,size);
        return 1;
    }
    std::memcpy(id.data(),&raw,id.size());
    if(!Valid(id)){std::fputs("Generation sample is all zero.\n",stderr);return 1;}
    for(auto byte:id)std::printf("%02x",static_cast<unsigned>(byte));
    std::putchar('\n');
    return 0;
}
#endif

int main(int argc,char** argv)
{
    if(argc==2&&std::strcmp(argv[1],"--sample-guest")==0)
    {
#ifdef _WIN32
        return Sample();
#else
        std::fputs("Windows guest generation device unavailable on this platform.\n",stderr);
        return 1;
#endif
    }
    // Four initial fields plus one or more post-restore observations. The
    // operator supplies independently recorded host RuntimeIds in each pair.
    if(argc>=8&&argc<=68&&argc%2==0&&std::strcmp(argv[1],"--compare-lab")==0)
    {
        Id runtime{},pauseRuntime{},first{},pause{};
        if(!Decode(argv[2],runtime)||!Decode(argv[3],first)||
           !Decode(argv[4],pauseRuntime)||!Decode(argv[5],pause)||runtime!=pauseRuntime||first!=pause)
        {std::fputs("Invalid or changing pause/resume baseline.\n",stderr);return 1;}
        std::array<Id,32> seen{};std::size_t count=1;seen[0]=first;
        for(int i=6;i<argc;i+=2)
        {
            Id currentRuntime{},generation{};
            auto const end=seen.begin()+static_cast<std::ptrdiff_t>(count);
            if(!Decode(argv[i],currentRuntime)||!Decode(argv[i+1],generation)||
                runtime!=currentRuntime||std::find(seen.begin(),end,generation)!=end)
            {std::fputs("Restore invalid, RuntimeId changed, or generation repeated.\n",stderr);return 1;}
            seen[count++]=generation;
        }
        std::puts("Observed expected lab transition pattern; not an update-admission proof.");
        return 0;
    }
    std::fputs("Usage: --sample-guest | --compare-lab BASE_RT BASE_GEN PAUSE_RT PAUSE_GEN RESTORE_RT RESTORE_GEN [RESTORE_RT RESTORE_GEN ...]\n",stderr);
    return 2;
}
