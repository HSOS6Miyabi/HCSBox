#include <Windows.h>
#include <winioctl.h>
#include <winrt/base.h>
#include <cstdio>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace Mock
{
    STORAGE_DEVICE_NUMBER_EX DefaultDevice{};
    GET_DISK_ATTRIBUTES Attributes{};
    std::vector<STORAGE_DEVICE_NUMBER_EX> Samples;
    int Opens=0;
    int DeviceQueries=0;
    int AttributeQueries=0;

    HANDLE WINAPI Create(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE)
    {
        ++Opens;
        return ::CreateEventW(nullptr,FALSE,FALSE,nullptr);
    }

    BOOL WINAPI Ioctl(HANDLE, DWORD code, LPVOID, DWORD, LPVOID output, DWORD, LPDWORD returned, LPOVERLAPPED)
    {
        if (code==IOCTL_STORAGE_GET_DEVICE_NUMBER_EX)
        {
            auto index=DeviceQueries++;
            auto const& value=index<Samples.size()?Samples[index]:DefaultDevice;
            if (output) *static_cast<STORAGE_DEVICE_NUMBER_EX*>(output)=value;
            *returned=sizeof(STORAGE_DEVICE_NUMBER_EX);
            return TRUE;
        }
        if (code==IOCTL_DISK_GET_DISK_ATTRIBUTES)
        {
            ++AttributeQueries;
            if (output) *static_cast<GET_DISK_ATTRIBUTES*>(output)=Attributes;
            *returned=sizeof(GET_DISK_ATTRIBUTES);
            return TRUE;
        }
        ::SetLastError(ERROR_INVALID_FUNCTION);
        return FALSE;
    }
}

#define CreateFileW Mock::Create
#define DeviceIoControl Mock::Ioctl
#include "PhysicalDiskPreflight.h"
#undef CreateFileW
#undef DeviceIoControl

namespace
{
    constexpr wchar_t Path[]=L"\\\\.\\PhysicalDrive17";
    constexpr char ExpectedIdentity[]="StorageDeviceGuid:v1:785634123412785690abcdef01020304";
    int Cases=0;
    int Failures=0;

    void Check(bool value, char const* label)
    {
        ++Cases;
        if (!value)
        {
            ++Failures;
            std::fprintf(stderr,"FAIL: %s\n",label);
        }
    }

    STORAGE_DEVICE_NUMBER_EX Device(DWORD flags=STORAGE_DEVICE_FLAGS_PAGE_83_DEVICEGUID)
    {
        STORAGE_DEVICE_NUMBER_EX value{};
        value.Version=sizeof(value);
        value.Size=sizeof(value);
        value.Flags=flags;
        value.DeviceType=FILE_DEVICE_DISK;
        value.DeviceNumber=17;
        value.PartitionNumber=0;
        value.DeviceGuid={0x12345678,0x1234,0x5678,{0x90,0xab,0xcd,0xef,1,2,3,4}};
        return value;
    }

    void Reset()
    {
        Mock::DefaultDevice=Device();
        Mock::Attributes={};
        Mock::Attributes.Version=sizeof(GET_DISK_ATTRIBUTES);
        Mock::Attributes.Attributes=DISK_ATTRIBUTE_OFFLINE;
        Mock::Samples.clear();
        Mock::Opens=Mock::DeviceQueries=Mock::AttributeQueries=0;
    }

    bool Rejects(std::string const& identity)
    {
        try { NanaBox::AuthorizedOfflinePhysicalDisk binding(Path,identity); }
        catch (winrt::hresult_error const& error) { return error.code()==E_INVALIDARG; }
        return false;
    }

    void TestRejectedIdentitySources()
    {
        Reset();
        Check(Rejects(""),"empty persisted identity is rejected");
        Check(Mock::Opens==0,"empty identity is rejected before opening the route");

        for (auto flags : {DWORD(0x1),DWORD(0x2),DWORD(0x8)})
        {
            Reset();
            Mock::DefaultDevice=Device(flags);
            Check(Rejects(ExpectedIdentity),"random or unknown identity flags are rejected");
        }
    }

    void TestStableIdentityRevalidation()
    {
        Reset();
        Mock::Samples.assign(6,Device());
        bool accepted=false;
        try
        {
            NanaBox::AuthorizedOfflinePhysicalDisk binding(Path,ExpectedIdentity);
            binding.Revalidate();
            accepted=true;
        }
        catch (...) {}
        Check(accepted,"same disk identity and offline state pass constructor and revalidation");
        Check(Mock::Opens==2&&Mock::DeviceQueries==6&&Mock::AttributeQueries==3,
            "revalidation samples held and reopened handles");
    }

    void TestSamplingChangesFailClosed()
    {
        Reset();
        Mock::Samples={Device(),Device()};
        Mock::Samples[1].DeviceGuid.Data1++;
        Check(Rejects(ExpectedIdentity),"identity changing across the initial before/after sample is rejected");

        Reset();
        Mock::Samples.assign(6,Device());
        Mock::Samples[2].DeviceGuid.Data1++;
        bool heldRejected=false;
        try
        {
            NanaBox::AuthorizedOfflinePhysicalDisk binding(Path,ExpectedIdentity);
            binding.Revalidate();
        }
        catch (winrt::hresult_error const& error) { heldRejected=error.code()==E_INVALIDARG; }
        Check(heldRejected,"identity changing on the held handle during revalidation is rejected");

        Reset();
        Mock::Samples.assign(6,Device());
        Mock::Samples[4].DeviceGuid.Data1++;
        bool routeRejected=false;
        try
        {
            NanaBox::AuthorizedOfflinePhysicalDisk binding(Path,ExpectedIdentity);
            binding.Revalidate();
        }
        catch (winrt::hresult_error const& error) { routeRejected=error.code()==E_INVALIDARG; }
        Check(routeRejected,"same device-number route resolving to a changed identity is rejected");
    }
}

int main()
{
    TestRejectedIdentitySources();
    TestStableIdentityRevalidation();
    TestSamplingChangesFailClosed();
    std::cout << Cases << " physical identity binding checks; " << Failures << " failed\n";
    return Failures==0?0:1;
}
