// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include <Windows.h>
#include <wbemidl.h>
#include <wmiutils.h>
#include <winrt/base.h>
#include <cstdint>
#include <iostream>

#include "GpuDriverInventoryWmi.h"

namespace
{
    int Checks = 0, Failures = 0;
    void Check(bool value, char const* name)
    {
        ++Checks;
        if (!value) { ++Failures; std::cerr << "FAIL: " << name << '\n'; }
    }
    template<class F> bool Rejects(F&& f) { try { f(); return false; } catch (...) { return true; } }
    constexpr wchar_t const* LocalFile = LR"(CIM_DataFile.Name="C:\\Windows\\System32\\driver.sys")";
}

int main()
{
    try
    {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    auto unqualified = NanaBox::GpuInventoryWmi::FileFromReference(LocalFile);
    Check(unqualified == LR"(C:\Windows\System32\driver.sys)", "unqualified CIM_DataFile Name resolves local absolute drive path");
    auto scoped = NanaBox::GpuInventoryWmi::FileFromReference(
        LR"(\\.\root\cimv2:CIM_DataFile.Name="C:\\Windows\\System32\\driver.sys")");
    Check(scoped == unqualified, "explicit local root/cimv2 reference is accepted");
    auto localhost = NanaBox::GpuInventoryWmi::FileFromReference(
        LR"(\\localhost\root\cimv2:CIM_DataFile.Name="C:\\Windows\\System32\\driver.sys")");
    Check(localhost == unqualified, "localhost-scoped reference is accepted");

    Check(Rejects([&] { (void)NanaBox::GpuInventoryWmi::FileFromReference(
        LR"(\\remote.invalid\root\cimv2:CIM_DataFile.Name="C:\\Windows\\System32\\driver.sys")"); }),
        "remote WMI server is rejected");
    Check(Rejects([&] { (void)NanaBox::GpuInventoryWmi::FileFromReference(
        LR"(\\.\root\default:CIM_DataFile.Name="C:\\Windows\\System32\\driver.sys")"); }),
        "non-root/cimv2 namespace is rejected");
    Check(Rejects([&] { (void)NanaBox::GpuInventoryWmi::FileFromReference(
        LR"(Win32_Process.Handle="1234")"); }), "non-CIM_DataFile class is rejected");
    Check(Rejects([&] { (void)NanaBox::GpuInventoryWmi::FileFromReference(
        LR"(CIM_DataFile.Name="C:\\Windows\\System32\\driver.sys",Extra="x")"); }),
        "reference with extra keys is rejected");
    Check(Rejects([&] { (void)NanaBox::GpuInventoryWmi::FileFromReference(
        LR"(CIM_DataFile.Name=123)"); }), "non-string Name key is rejected");
    Check(Rejects([&] { (void)NanaBox::GpuInventoryWmi::FileFromReference(
        LR"(CIM_DataFile.Name="")"); }), "empty Name path is rejected");
    Check(Rejects([&] { (void)NanaBox::GpuInventoryWmi::FileFromReference(
        LR"(CIM_DataFile.Name="relative.sys")"); }), "relative Name path is rejected");
    Check(Rejects([&] { (void)NanaBox::GpuInventoryWmi::FileFromReference(
        LR"(CIM_DataFile.Name="C:relative.sys")"); }), "drive-relative Name path is rejected");
    Check(Rejects([&] { (void)NanaBox::GpuInventoryWmi::FileFromReference(
        LR"(CIM_DataFile.Name="C:\Windows\System32\driver.sys:stream")"); }), "alternate data stream path is rejected");
    Check(Rejects([&] { (void)NanaBox::GpuInventoryWmi::FileFromReference(
        LR"(CIM_DataFile.Name="\\server\share\driver.sys")"); }), "UNC Name path is rejected");
    Check(Rejects([&] { (void)NanaBox::GpuInventoryWmi::FileFromReference(std::wstring(65537, L'x')); }),
        "WMI reference text above 64 KiB is rejected");
    Check(Rejects([&] { (void)NanaBox::GpuInventoryWmi::FileFromReference(std::wstring(L"CIM_DataFile.Name=\"C:\\\\x.sys\"") + L'\0' + L"tail"); }),
        "embedded NUL in WMI reference text is rejected");

    auto query = NanaBox::GpuInventoryWmi::AssociationQuery(L"PCI\\VEN_10DE&DEV_1234");
    Check(query.find(L"SELECT Dependent FROM Win32_PnPSignedDriverCIMDataFile WHERE Antecedent=") == 0,
          "association query uses direct Antecedent equality rather than ASSOCIATORS OF");
    Check(query.find(LR"(PCI\\\\VEN_10DE&DEV_1234)") != query.npos,
          "device identity is escaped as a quoted WMI key");
    Check(Rejects([&] { (void)NanaBox::GpuInventoryWmi::AssociationQuery(L""); }),
          "empty device identity is rejected before query construction");
    Check(Rejects([&] { (void)NanaBox::GpuInventoryWmi::AssociationQuery(std::wstring(4097, L'x')); }),
          "device identity above 4096 characters is rejected");
    Check(Rejects([&] { (void)NanaBox::GpuInventoryWmi::AssociationQuery(std::wstring(L"id\0suffix", 9)); }),
          "embedded NUL in device identity is rejected");

    winrt::uninit_apartment();
    std::cout << "GPU inventory WMI production helper checks: " << Checks << " checks, " << Failures << " failures\n";
    return Failures ? 1 : 0;
    }
    catch (winrt::hresult_error const& error)
    {
        std::cerr << "UNCAUGHT_HRESULT=0x" << std::hex << static_cast<std::uint32_t>(error.code().value)
                  << " MESSAGE=" << winrt::to_string(error.message()) << '\n';
        return 2;
    }
    catch (std::exception const& error)
    {
        std::cerr << "UNCAUGHT_STD_EXCEPTION=" << error.what() << '\n';
        return 3;
    }
    catch (...)
    {
        std::cerr << "UNCAUGHT_UNKNOWN_EXCEPTION\n";
        return 4;
    }
}
