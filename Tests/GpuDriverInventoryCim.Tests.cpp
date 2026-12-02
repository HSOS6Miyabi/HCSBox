#include <Windows.h>
#include <winrt/base.h>
#include <iostream>
#include <string>
#include "GpuDriverInventoryCim.h"

namespace
{
int Checks = 0, Failures = 0;
void Check(bool value, char const *name)
{
    ++Checks;
    if (!value)
    {
        ++Failures;
        std::cerr << "FAIL: " << name << '\n';
    }
}
template <class F> bool Rejects(F &&action)
{
    try
    {
        action();
        return false;
    }
    catch (...)
    {
        return true;
    }
}
using Json = nlohmann::json;
constexpr wchar_t const *Device = L"PCI\\VEN_10DE&DEV_1234";
Json File(std::string name = "C:\\Windows\\System32\\driver.sys", std::string server = "",
          std::string nameSpace = "root\\cimv2", std::string className = "CIM_DataFile")
{
    return {{"Class", className}, {"Namespace", nameSpace}, {"Server", server}, {"Name", name}};
}
Json Result(Json const &files, std::string device = "PCI\\VEN_10DE&DEV_1234")
{
    return {{"Version", 1}, {"DeviceId", device}, {"Files", files}};
}
std::string Text(Json const &value) { return value.dump(); }
void TestAssociationScriptIsDataOnly()
{
    auto script = NanaBox::GpuInventoryWmi::AssociationScript(Device);
    auto marker = std::wstring(L"FromBase64String('");
    auto begin = script.find(marker);
    auto end = begin == script.npos ? script.npos : script.find(L"')));", begin + marker.size());
    Check(begin != script.npos && end != script.npos, "script embeds a bounded base64 request as data");
    if (begin != script.npos && end != script.npos)
    {
        auto encoded = script.substr(begin + marker.size(), end - begin - marker.size());
        std::string ascii;
        for (auto ch : encoded)
        {
            if (ch > 0x7f) throw std::runtime_error("base64 payload is not ASCII");
            ascii.push_back(static_cast<char>(ch));
        }
        DWORD size = 0;
        ::CryptStringToBinaryA(ascii.c_str(), static_cast<DWORD>(ascii.size()), CRYPT_STRING_BASE64,
                               nullptr, &size, nullptr, nullptr);
        std::string decoded(size, '\0');
        auto ok = ::CryptStringToBinaryA(ascii.c_str(), static_cast<DWORD>(ascii.size()), CRYPT_STRING_BASE64,
                                         reinterpret_cast<BYTE *>(decoded.data()), &size, nullptr, nullptr);
        decoded.resize(size);
        auto request = Json::parse(decoded, nullptr, false);
        // Independent fixed WQL expectation: project only Dependent, while the
        // nested Antecedent reference binds the exact selected device identity.
        constexpr char const *expectedQuery =
            R"(SELECT Dependent FROM Win32_PnPSignedDriverCIMDataFile WHERE Antecedent='Win32_PnPSignedDriver.DeviceID="PCI\\\\VEN_10DE&DEV_1234"')";
        Check(ok && request.is_object() && request.size() == 2 &&
                  request.value("DeviceId", std::string()) == winrt::to_string(Device) &&
                  request.value("Query", std::string()) == expectedQuery,
              "base64 payload contains the exact selected device and fixed association query");
    }
    Check(script.find(L"CimCmdlets\\Get-CimInstance") != script.npos &&
              script.find(L"Import-Module -Name") != script.npos,
          "script uses the system CIM module and fixed command");
}
void TestValidResults()
{
    auto local = NanaBox::GpuInventoryWmi::FilesFromCimResult(Text(Result(Json::array({File()}))), Device);
    Check(local.size() == 1 && local[0] == LR"(C:\Windows\System32\driver.sys)",
          "valid unqualified local CIM file result maps to an absolute drive path");
    auto localhost = NanaBox::GpuInventoryWmi::FilesFromCimResult(
        Text(Result(Json::array({File("C:\\Windows\\System32\\driver.sys", "localhost")}))), Device);
    Check(localhost.size() == 1 && localhost[0] == local[0], "localhost CIM reference is accepted");
    auto dot = NanaBox::GpuInventoryWmi::FilesFromCimResult(
        Text(Result(Json::array({File("C:\\Windows\\System32\\driver.sys", ".")}))), Device);
    Check(dot.size() == 1 && dot[0] == local[0], "dot-local CIM reference is accepted");
    auto caseInsensitive = NanaBox::GpuInventoryWmi::FilesFromCimResult(
        Text(Result(Json::array({File()}), "pci\\ven_10de&dev_1234")), Device);
    Check(caseInsensitive.size() == 1, "selection binding compares device identity case-insensitively");
}
void TestSchemaAndSelectionRejections()
{
    auto valid = Result(Json::array({File()}));
    auto rejects = [](Json const &value) {
        return Rejects([&] { (void)NanaBox::GpuInventoryWmi::FilesFromCimResult(Text(value), Device); });
    };
    Check(rejects(Json{{"Version", 1}, {"DeviceId", "PCI\\VEN_10DE&DEV_1234"}, {"Files", Json::array()}, {"Extra", 1}}),
          "unknown top-level response fields are rejected");
    auto bad = valid; bad["Version"] = true;
    Check(rejects(bad), "boolean protocol version is rejected");
    bad = valid; bad["Version"] = 1.0;
    Check(rejects(bad), "floating protocol version is rejected");
    bad = valid; bad["DeviceId"] = "PCI\\VEN_10DE&DEV_BEEF";
    Check(rejects(bad), "mismatched selected device binding is rejected");
    bad = valid; bad["Files"] = Json::array();
    Check(rejects(bad), "empty association result is rejected");
    bad = valid; bad["Files"][0]["Extra"] = "x";
    Check(rejects(bad), "unknown per-file fields are rejected");
    bad = valid; bad["Files"][0]["Class"] = "Win32_Process";
    Check(rejects(bad), "wrong CIM class is rejected");
    bad = valid; bad["Files"][0]["Namespace"] = "root\\default";
    Check(rejects(bad), "wrong CIM namespace is rejected");
    bad = valid; bad["Files"][0]["Server"] = "remote.invalid";
    Check(rejects(bad), "remote CIM server is rejected");
    bad = valid; bad["Files"][0]["Server"] = 123;
    Check(rejects(bad), "non-string server field is rejected");
    bad = valid; bad["Files"][0]["Name"] = 5;
    Check(rejects(bad), "non-string CIM Name is rejected");
}
void TestPathAndBoundsRejections()
{
    auto rejectsName = [](std::string const &name) {
        return Rejects([&] {
            (void)NanaBox::GpuInventoryWmi::FilesFromCimResult(Text(Result(Json::array({File(name)}))), Device);
        });
    };
    Check(rejectsName(""), "empty CIM Name is rejected");
    Check(rejectsName("relative.sys"), "relative CIM Name is rejected");
    Check(rejectsName("C:relative.sys"), "drive-relative CIM Name is rejected");
    Check(rejectsName(std::string("C:\\Windows\\driver.sys") + std::string(1, static_cast<char>(0))), "embedded NUL in CIM Name is rejected");
    Check(rejectsName("C:\\Windows\\driver.sys:stream"), "alternate data stream path is rejected");
    Check(rejectsName("\\\\server\\share\\driver.sys"), "UNC CIM Name is rejected");
    Check(rejectsName(std::string("C:\\") + std::string(32768, 'x')), "overlong CIM Name is rejected");
    Check(Rejects([&] { (void)NanaBox::GpuInventoryWmi::FilesFromCimResult(std::string(2097153, ' '), Device); }),
          "response above 2 MiB is rejected");
    Json many = Json::array();
    for (unsigned i = 0; i < 4097; ++i)
        many.push_back(File());
    Check(Rejects([&] { (void)NanaBox::GpuInventoryWmi::FilesFromCimResult(Text(Result(many)), Device); }),
          "association result above 4096 files is rejected");
}
}
int main()
{
    try
    {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        TestAssociationScriptIsDataOnly();
        TestValidResults();
        TestSchemaAndSelectionRejections();
        TestPathAndBoundsRejections();
        winrt::uninit_apartment();
    }
    catch (winrt::hresult_error const &error)
    {
        std::cerr << "UNCAUGHT_HRESULT=0x" << std::hex << static_cast<std::uint32_t>(error.code().value)
                  << " MESSAGE=" << winrt::to_string(error.message()) << '\n';
        return 2;
    }
    catch (std::exception const &error)
    {
        std::cerr << "UNCAUGHT_STD_EXCEPTION=" << error.what() << '\n';
        return 3;
    }
    catch (...)
    {
        std::cerr << "UNCAUGHT_UNKNOWN_EXCEPTION\n";
        return 4;
    }
    std::cout << "GPU inventory CIM production helper checks: " << Checks << " checks, " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
