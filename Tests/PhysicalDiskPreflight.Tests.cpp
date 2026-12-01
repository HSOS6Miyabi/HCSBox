#include <Windows.h>
#include <winioctl.h>
#include <winrt/base.h>
#include <algorithm>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace Mock
{
    STORAGE_DEVICE_NUMBER_EX Device{};
    GET_DISK_ATTRIBUTES Attributes{};
    DWORD DeviceBytes=sizeof(STORAGE_DEVICE_NUMBER_EX);
    DWORD AttributeBytes=sizeof(GET_DISK_ATTRIBUTES);
    DWORD FailControl=0;
    DWORD FailureCode=ERROR_ACCESS_DENIED;
    int OpenCalls=0;
    int DeviceCalls=0;
    int AttributeCalls=0;
    std::vector<STORAGE_DEVICE_NUMBER_EX> DeviceSequence;
    std::vector<DWORD> AttributeSequence;
    std::wstring LastPath;

    HANDLE WINAPI Create(LPCWSTR path, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE)
    {
        ++OpenCalls;
        LastPath=path;
        return ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }
    BOOL WINAPI Ioctl(HANDLE, DWORD code, LPVOID, DWORD, LPVOID output, DWORD, LPDWORD returned, LPOVERLAPPED)
    {
        if (code==IOCTL_STORAGE_GET_DEVICE_NUMBER_EX)
        {
            auto index=DeviceCalls++;
            if (FailControl==code) { ::SetLastError(FailureCode); return FALSE; }
            auto const& value=index<DeviceSequence.size()?DeviceSequence[index]:Device;
            if (output) *static_cast<STORAGE_DEVICE_NUMBER_EX*>(output)=value;
            *returned=DeviceBytes;
            return TRUE;
        }
        if (code==IOCTL_DISK_GET_DISK_ATTRIBUTES)
        {
            auto index=AttributeCalls++;
            if (FailControl==code) { ::SetLastError(FailureCode); return FALSE; }
            auto value=Attributes;
            if (index<AttributeSequence.size()) value.Attributes=AttributeSequence[index];
            if (output) *static_cast<GET_DISK_ATTRIBUTES*>(output)=value;
            *returned=AttributeBytes;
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

static constexpr wchar_t DiskPath[]=L"\\\\.\\PhysicalDrive7";

static void Check(bool condition, char const* message)
{
    if (!condition) throw std::runtime_error(message);
}

static STORAGE_DEVICE_NUMBER_EX MakeDevice(DWORD number=7, DWORD flags=STORAGE_DEVICE_FLAGS_PAGE_83_DEVICEGUID,
    DWORD version=sizeof(STORAGE_DEVICE_NUMBER_EX), DWORD size=sizeof(STORAGE_DEVICE_NUMBER_EX))
{
    STORAGE_DEVICE_NUMBER_EX value{};
    value.Version=version;
    value.Size=size;
    value.Flags=flags;
    value.DeviceNumber=number;
    value.PartitionNumber=0;
    value.DeviceType=FILE_DEVICE_DISK;
    value.DeviceGuid={0x12345678,0x1234,0x5678,{0x90,0xab,0xcd,0xef,1,2,3,4}};
    return value;
}

static void Reset()
{
    Mock::Device=MakeDevice();
    Mock::Attributes={};
    Mock::Attributes.Version=sizeof(GET_DISK_ATTRIBUTES);
    Mock::Attributes.Attributes=DISK_ATTRIBUTE_OFFLINE;
    Mock::DeviceBytes=sizeof(STORAGE_DEVICE_NUMBER_EX);
    Mock::AttributeBytes=sizeof(GET_DISK_ATTRIBUTES);
    Mock::FailControl=0;
    Mock::FailureCode=ERROR_ACCESS_DENIED;
    Mock::OpenCalls=Mock::DeviceCalls=Mock::AttributeCalls=0;
    Mock::DeviceSequence.clear();
    Mock::AttributeSequence.clear();
    Mock::LastPath.clear();
}

static int ExpectCase=0;
static void ExpectHr(HRESULT expected, auto&& action)
{
    auto caseNumber=++ExpectCase;
    try { action(); }
    catch (winrt::hresult_error const& error)
    { if(error.code()!=expected) throw std::runtime_error("unexpected HRESULT in synthetic error case " + std::to_string(caseNumber)); return; }
    throw std::runtime_error("expected HRESULT was not thrown in synthetic error case " + std::to_string(caseNumber));
}

static std::string ConfirmedIdentity()
{
    return "StorageDeviceGuid:v1:785634123412785690abcdef01020304";
}

int main()
{
    try
    {
        Reset();
        auto identity=NanaBox::CaptureOfflinePhysicalDiskIdentity(DiskPath);
        Check(identity==ConfirmedIdentity(),"captured identity must be stable GUID encoding without route number");
        Check(Mock::OpenCalls==1&&Mock::DeviceCalls==2&&Mock::AttributeCalls==1,"capture must bracket offline check with identity reads");
        Check(Mock::LastPath==DiskPath,"capture must open the selected physical drive route");

        Reset();
        ExpectHr(E_INVALIDARG,[]{ (void)NanaBox::CaptureOfflinePhysicalDiskIdentity(L"mock://disk"); });
        Check(Mock::OpenCalls==0,"invalid path must be rejected before opening");
        Reset();
        ExpectHr(E_INVALIDARG,[]{ (void)NanaBox::CaptureOfflinePhysicalDiskIdentity(L"\\\\.\\PhysicalDrive7x"); });

        Reset(); Mock::Device.Version--;
        ExpectHr(E_INVALIDARG,[]{ (void)NanaBox::CaptureOfflinePhysicalDiskIdentity(DiskPath); });
        Reset(); Mock::Device.Size--;
        ExpectHr(E_INVALIDARG,[]{ (void)NanaBox::CaptureOfflinePhysicalDiskIdentity(DiskPath); });
        Reset(); Mock::DeviceBytes--;
        ExpectHr(E_INVALIDARG,[]{ (void)NanaBox::CaptureOfflinePhysicalDiskIdentity(DiskPath); });

        Reset(); Mock::Device.DeviceGuid={};
        ExpectHr(E_INVALIDARG,[]{ (void)NanaBox::CaptureOfflinePhysicalDiskIdentity(DiskPath); });
        // Flags=0 denotes a hardware-derived serial identity, while the explicit
        // PAGE_83 bit denotes the other accepted stable source.
        Reset(); Mock::Device.Flags=0;
        Check(NanaBox::CaptureOfflinePhysicalDiskIdentity(DiskPath)==ConfirmedIdentity(),
            "serial-derived identity with Flags=0 remains eligible");
        // Random GUID reasons are 0x1 (conflict) and 0x2 (no hardware ID).
        Reset(); Mock::Device.Flags=0x1;
        ExpectHr(E_INVALIDARG,[]{ (void)NanaBox::CaptureOfflinePhysicalDiskIdentity(DiskPath); });
        Reset(); Mock::Device.Flags=0x2;
        ExpectHr(E_INVALIDARG,[]{ (void)NanaBox::CaptureOfflinePhysicalDiskIdentity(DiskPath); });
        // Unknown flag bits must also fail closed.
        Reset(); Mock::Device.Flags=0x8;
        ExpectHr(E_INVALIDARG,[]{ (void)NanaBox::CaptureOfflinePhysicalDiskIdentity(DiskPath); });

        Reset(); Mock::Device.DeviceNumber=8;
        ExpectHr(E_INVALIDARG,[]{ (void)NanaBox::CaptureOfflinePhysicalDiskIdentity(DiskPath); });
        Reset(); Mock::Device.DeviceType=FILE_DEVICE_CD_ROM;
        ExpectHr(E_INVALIDARG,[]{ (void)NanaBox::CaptureOfflinePhysicalDiskIdentity(DiskPath); });
        Reset(); Mock::Device.PartitionNumber=1;
        ExpectHr(E_INVALIDARG,[]{ (void)NanaBox::CaptureOfflinePhysicalDiskIdentity(DiskPath); });

        Reset(); Mock::DeviceSequence={MakeDevice(),MakeDevice()}; Mock::DeviceSequence[1].DeviceGuid.Data1++;
        ExpectHr(E_INVALIDARG,[]{ (void)NanaBox::CaptureOfflinePhysicalDiskIdentity(DiskPath); });
        Reset(); Mock::Attributes.Attributes=0;
        ExpectHr(HRESULT_FROM_WIN32(ERROR_BUSY),[]{ (void)NanaBox::CaptureOfflinePhysicalDiskIdentity(DiskPath); });
        Reset(); Mock::AttributeBytes--;
        ExpectHr(HRESULT_FROM_WIN32(ERROR_INVALID_DATA),[]{ (void)NanaBox::CaptureOfflinePhysicalDiskIdentity(DiskPath); });
        Reset(); Mock::Attributes.Version--;
        ExpectHr(HRESULT_FROM_WIN32(ERROR_INVALID_DATA),[]{ (void)NanaBox::CaptureOfflinePhysicalDiskIdentity(DiskPath); });
        Reset(); Mock::FailControl=IOCTL_STORAGE_GET_DEVICE_NUMBER_EX; Mock::FailureCode=ERROR_GEN_FAILURE;
        ExpectHr(HRESULT_FROM_WIN32(ERROR_GEN_FAILURE),[]{ (void)NanaBox::CaptureOfflinePhysicalDiskIdentity(DiskPath); });

        // Old configs remain syntactically readable, but an absent confirmation
        // cannot construct the authorization guard or open a route.
        Reset();
        ExpectHr(E_INVALIDARG,[]{ NanaBox::AuthorizedOfflinePhysicalDisk legacy(DiskPath,{}); });
        Check(Mock::OpenCalls==0,"legacy physical-disk config must not reach authorization");

        Reset();
        ExpectHr(E_INVALIDARG,[]{ NanaBox::AuthorizedOfflinePhysicalDisk wrong(DiskPath,"StorageDeviceGuid:v1:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"); });

        Reset();
        NanaBox::AuthorizedOfflinePhysicalDisk stable(DiskPath,ConfirmedIdentity());
        Mock::DeviceSequence={MakeDevice(),MakeDevice(),MakeDevice(),MakeDevice(),MakeDevice(),MakeDevice()};
        stable.Revalidate();
        Check(Mock::OpenCalls==2&&Mock::DeviceCalls==6&&Mock::AttributeCalls==3,"revalidation must check held handle and reopened route");

        // The held handle still sees the selected disk, but the same route now
        // resolves to another device number: reject number reuse.
        Reset();
        NanaBox::AuthorizedOfflinePhysicalDisk reused(DiskPath,ConfirmedIdentity());
        Mock::DeviceSequence={MakeDevice(),MakeDevice(),MakeDevice(),MakeDevice(),MakeDevice(8)};
        ExpectHr(E_INVALIDARG,[&]{ reused.Revalidate(); });

        // Identity changes between either pair of reads or after confirmation
        // must fail closed.
        Reset();
        Mock::DeviceSequence={MakeDevice(),MakeDevice()}; Mock::DeviceSequence[1].DeviceGuid.Data1++;
        ExpectHr(E_INVALIDARG,[]{ NanaBox::AuthorizedOfflinePhysicalDisk changed(DiskPath,ConfirmedIdentity()); });

        Reset();
        NanaBox::AuthorizedOfflinePhysicalDisk changed(DiskPath,ConfirmedIdentity());
        Mock::DeviceSequence={MakeDevice(),MakeDevice(),MakeDevice(),MakeDevice(),MakeDevice(),MakeDevice()};
        Mock::DeviceSequence[4].DeviceGuid.Data1++;
        ExpectHr(E_INVALIDARG,[&]{ changed.Revalidate(); });

        Reset();
        NanaBox::AuthorizedOfflinePhysicalDisk changedHeld(DiskPath,ConfirmedIdentity());
        Mock::DeviceSequence={MakeDevice(),MakeDevice(),MakeDevice(),MakeDevice(),MakeDevice(),MakeDevice()};
        Mock::DeviceSequence[2].DeviceGuid.Data1++;
        ExpectHr(E_INVALIDARG,[&]{ changedHeld.Revalidate(); });

        // If the disk becomes online after confirmation, do not revalidate it.
        Reset();
        NanaBox::AuthorizedOfflinePhysicalDisk online(DiskPath,ConfirmedIdentity());
        Mock::AttributeSequence={DISK_ATTRIBUTE_OFFLINE,0};
        ExpectHr(HRESULT_FROM_WIN32(ERROR_BUSY),[&]{ online.Revalidate(); });

        return 0;
    }
    catch (std::exception const& error)
    {
        std::fprintf(stderr,"PhysicalDiskPreflight synthetic failure: %s\n",error.what());
        return 1;
    }
}
