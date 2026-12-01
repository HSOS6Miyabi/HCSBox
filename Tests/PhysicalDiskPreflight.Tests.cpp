#include <Windows.h>
#include <winioctl.h>
#include <winrt/base.h>
#include <string>

namespace Mock
{
    STORAGE_DEVICE_NUMBER Device{};
    GET_DISK_ATTRIBUTES Attributes{};
    DWORD DeviceBytes=sizeof(STORAGE_DEVICE_NUMBER);
    DWORD AttributeBytes=sizeof(GET_DISK_ATTRIBUTES);
    DWORD FailControl=0;
    DWORD FailureCode=ERROR_ACCESS_DENIED;
    int OpenCalls=0;
    int DeviceCalls=0;
    int AttributeCalls=0;
    HANDLE WINAPI Create(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE)
    {
        ++OpenCalls;
        return ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }
    BOOL WINAPI Ioctl(HANDLE, DWORD code, LPVOID, DWORD, LPVOID output, DWORD, LPDWORD returned, LPOVERLAPPED)
    {
        if (code==IOCTL_STORAGE_GET_DEVICE_NUMBER)
        {
            ++DeviceCalls;
            if (FailControl==code) { ::SetLastError(FailureCode); return FALSE; }
            if (output) *static_cast<STORAGE_DEVICE_NUMBER*>(output)=Device;
            *returned=DeviceBytes;
            return TRUE;
        }
        if (code==IOCTL_DISK_GET_DISK_ATTRIBUTES)
        {
            ++AttributeCalls;
            if (FailControl==code) { ::SetLastError(FailureCode); return FALSE; }
            if (output) *static_cast<GET_DISK_ATTRIBUTES*>(output)=Attributes;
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

static void Reset()
{
    Mock::Device={}; Mock::Device.DeviceType=FILE_DEVICE_DISK; Mock::Device.PartitionNumber=0;
    Mock::Attributes={}; Mock::Attributes.Version=sizeof(GET_DISK_ATTRIBUTES); Mock::Attributes.Attributes=DISK_ATTRIBUTE_OFFLINE;
    Mock::DeviceBytes=sizeof(STORAGE_DEVICE_NUMBER); Mock::AttributeBytes=sizeof(GET_DISK_ATTRIBUTES);
    Mock::FailControl=0; Mock::FailureCode=ERROR_ACCESS_DENIED;
    Mock::OpenCalls=Mock::DeviceCalls=Mock::AttributeCalls=0;
}
static void ExpectHr(HRESULT expected)
{
    try { NanaBox::RequireOfflinePhysicalDisk(L"mock://whole-disk"); throw std::runtime_error("expected HRESULT was not thrown"); }
    catch (winrt::hresult_error const& error) { if (error.code()!=expected) throw std::runtime_error("unexpected HRESULT"); }
}
int main()
{
    Reset(); NanaBox::RequireOfflinePhysicalDisk(L"mock://whole-disk");
    if (Mock::OpenCalls!=1||Mock::DeviceCalls!=1||Mock::AttributeCalls!=1) return 1;
    Reset(); Mock::Device.DeviceType=FILE_DEVICE_CD_ROM; ExpectHr(E_INVALIDARG);
    if (Mock::AttributeCalls!=0) return 2;
    Reset(); Mock::Device.PartitionNumber=1; ExpectHr(E_INVALIDARG);
    if (Mock::AttributeCalls!=0) return 3;
    Reset(); Mock::Attributes.Attributes=0; ExpectHr(HRESULT_FROM_WIN32(ERROR_BUSY));
    Reset(); Mock::AttributeBytes=sizeof(GET_DISK_ATTRIBUTES)-1; ExpectHr(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
    Reset(); Mock::Attributes.Version=sizeof(GET_DISK_ATTRIBUTES)-1; ExpectHr(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
    Reset(); Mock::FailControl=IOCTL_DISK_GET_DISK_ATTRIBUTES; Mock::FailureCode=ERROR_ACCESS_DENIED; ExpectHr(HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED));
    Reset(); Mock::FailControl=IOCTL_STORAGE_GET_DEVICE_NUMBER; Mock::FailureCode=ERROR_GEN_FAILURE; ExpectHr(HRESULT_FROM_WIN32(ERROR_GEN_FAILURE));
    return 0;
}

