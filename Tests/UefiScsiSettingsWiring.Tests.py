"""Exercise production UEFI Settings choices/save and parser blocks without GUI or HCS.

Supply --json-include for a provisioned nlohmann-json include directory.
Compile with GCC-compatible C++17 or MSVC (from Developer PowerShell).
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile
from xml.etree import ElementTree

ROOT = Path(__file__).resolve().parents[1]
NANA = ROOT / "NanaBox"


def between(source, first, last):
    start = source.index(first)
    return source[start:source.index(last, start + len(first))]


def read(name):
    return (NANA / name).read_text(encoding="utf-8-sig")


MOCK = r"""
#include "UefiScsiBootEditor.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstring>
#include <string>
#include <utility>

struct Item {
    std::string Id;
    explicit operator bool() const { return !Id.empty(); }
    template<class T> T try_as() const { return T{Id}; }
    std::string Tag() const { return Id; }
};
namespace winrt {
    using hstring = std::string;
    struct hresult_invalid_argument : std::invalid_argument {
        std::wstring resource;
        explicit hresult_invalid_argument(wchar_t const* value) : std::invalid_argument("Settings rejection"), resource(value) {}
    };
    namespace Windows::UI::Xaml::Controls { using ComboBoxItem = Item; }
    template<class T> T unbox_value(std::string const& item) { return item; }
    std::string to_string(std::string const& value) { return value; }
}
wchar_t const* GetSettingsString(wchar_t const* value) { return value; }
#ifndef _MSC_VER
int _stricmp(char const* a, char const* b) {
    while (*a && *b && std::tolower(static_cast<unsigned char>(*a)) == std::tolower(static_cast<unsigned char>(*b)))
        { ++a; ++b; }
    return std::tolower(static_cast<unsigned char>(*a)) - std::tolower(static_cast<unsigned char>(*b));
}
#endif
namespace NanaBox {
    enum class ScsiDeviceType { VirtualDisk, VirtualImage, PhysicalDevice };
    struct VirtualMachineConfiguration {
        struct UefiScsiBootOptions { std::string ControllerId; unsigned Location; std::optional<bool> StopOnBootFailure; };
        struct Controller { std::string Id; };
        struct Scsi { std::string ControllerId; unsigned Location; std::string Path; ScsiDeviceType Type; };
        std::vector<Controller> ScsiControllers;
        std::vector<Scsi> ScsiDevices;
        std::optional<UefiScsiBootOptions> UefiScsiBoot;
        unsigned Version = 8;
    };
}
using Config = NanaBox::VirtualMachineConfiguration;
using Json = nlohmann::json;
struct Checkbox { bool state; Checkbox IsChecked() const { return *this; } bool Value() const { return state; } };
struct Choice { Item item; int index; Item SelectedItem() const { return item; } int SelectedIndex() const { return index; } };
struct Editor {
    bool Uefi = true, Direct = false;
    Item Selected;
    int Failure = 2;
    Checkbox NativeUefiBootEnabled() { return {Uefi}; }
    Checkbox NativeDirectBootEnabled() { return {Direct}; }
    Choice NativeUefiBootTarget() { return {Selected, 0}; }
    Choice NativeUefiBootFailure() { return {{}, Failure}; }
    Config Save(Config Result, Json Additional = Json::object()) {
__EDITOR_SAVE__
        return Result;
    }
};
Json Serialize(Config const& Value) {
    Json Result = Json::object();
__SERIALIZE__
    return Result;
}
Config Parse(Json const& Value, unsigned version) {
    Config Result;
    Result.Version = version;
__PARSE__
    return Result;
}
int main() {
    const std::string first = "59359ea4-c529-43d8-864f-b8cc05bef6a6";
    const std::string selected = "6a7515b3-df11-40c4-aae6-eb2dcb15a52b";
    const std::string empty = "446c327d-fcb8-4705-8fad-72008a20f8ab";
    using Kind = NanaBox::ScsiDeviceType;
    using namespace NanaBox::UefiScsiBootEditor;
    Config original;
    original.ScsiControllers = {{first}, {selected}, {empty}};
    original.ScsiDevices = {{first, 1, "fake-nonzero.vhdx", Kind::VirtualDisk},
        {selected, 0, "fake-boot.iso", Kind::VirtualImage}, {empty, 0, "", Kind::VirtualImage}};
    std::vector<std::string_view> controllers{first, selected, empty};
    std::vector<NanaBox::UefiScsiBoot::Slot> slots{{first, 1, true}, {selected, 0, true}, {empty, 0, false}};
    auto choices = Choices(controllers, slots);
    assert(choices.size() == 1 && choices.at(0) == selected);
    assert(RetainedChoice(choices, first) == -1 && RetainedChoice(choices, selected) == 0);
    auto absent = slots;
    absent[1].HasBootableKindAndBacking = false;
    assert(Choices(controllers, absent).empty());
    Editor editor;
    editor.Selected = {selected};
    auto saved = editor.Save(original);
    assert(!original.UefiScsiBoot && original.Version == 8);
    assert(saved.Version == 9 && saved.UefiScsiBoot);
    Json output = Serialize(saved);
    auto const& boot = output.at("UefiScsiBoot");
    assert(boot.at("ControllerId") == selected && boot.at("Location") == 0 && boot.at("StopOnBootFailure") == false);
    auto restored = Parse(output, saved.Version);
    assert(restored.UefiScsiBoot && restored.UefiScsiBoot->ControllerId == selected &&
        restored.UefiScsiBoot->Location == 0 && restored.UefiScsiBoot->StopOnBootFailure == false);
    auto rejects = [&](Config fixture, wchar_t const* expected) {
        try { (void)editor.Save(fixture); } catch (winrt::hresult_invalid_argument const& failure)
        { return failure.resource == expected; }
        return false;
    };
    auto without = original;
    without.ScsiDevices.erase(without.ScsiDevices.begin() + 1);
    assert(rejects(without, L"NativeUefiBootMissing"));
    editor.Direct = true;
    assert(rejects(original, L"NativeUefiBootMutuallyExclusive"));
    std::cout << "PASS: 9 production UEFI binding/save/parser checks" << std::endl;
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--json-include", type=Path)
    args = parser.parse_args()

    source = read("VirtualMachineSettingsPage.cpp")
    config = read("NanaBox.Configuration.Parser.cpp")
    refresh = between(source, "void VirtualMachineSettingsPage::RefreshNativeUefiChoices", "void VirtualMachineSettingsPage::RefreshScsiChoices")
    assert "choice.IsEnabled(!rendered.empty())" in refresh
    assert "NativeUefiBootNoEligible" in refresh and "LUN 0" in refresh
    assert "item.Tag(winrt::box_value(winrt::to_hstring(id)))" in refresh
    assert "choice.SelectedIndex(index)" in refresh and "RetainedChoice" in refresh
    assert all(word not in refresh for word in ("HcsCreate", "OpenVirtualDisk", "GetFileAttributes", "HostOperations"))
    dialog = ElementTree.fromstring(read("VirtualMachineSettingsPage.xaml"))
    selectors = [
        node for node in dialog.iter()
        if node.attrib.get("{http://schemas.microsoft.com/winfx/2006/xaml}Name") == "NativeUefiBootTarget"
    ]
    assert len(selectors) == 1 and selectors[0].attrib["AutomationProperties.AutomationId"] == "NativeUefiBootTarget"

    editor = between(source, "bool const typedUefi = ", "if (!typedDirect)")
    serializer = between(config, "if (Value.UefiScsiBoot)", "if (Value.LinuxKernelDirect)")
    decode = between(config, 'if (auto boot = Value.find("UefiScsiBoot");', 'if (auto boot = Value.find("LinuxKernelDirect");')
    assert "NativeUefiBootMutuallyExclusive" in editor and "UefiScsiBoot::Resolve(selected, 0" in editor
    assert "WriteAllText" not in editor and "OpenVirtualDisk" not in editor
    assert "RequireCheckpointConfigurationPublication" in source  # actual GUI Apply is not a no-host-resource test

    text = "#include <iostream>\n" + MOCK.replace("__EDITOR_SAVE__", editor).replace(
        "__SERIALIZE__", serializer
    ).replace("__PARSE__", decode)
    compiler = shutil.which("cl") or shutil.which("g++") or shutil.which("clang++")
    if not compiler:
        raise RuntimeError("A C++17 compiler is required")
    include = [NANA] + ([args.json_include.resolve()] if args.json_include else [])
    with tempfile.TemporaryDirectory(prefix="hcsbox-uefi-settings-") as tmp:
        work = Path(tmp)
        source_file = work / "test.cpp"
        binary = work / "test.exe"
        source_file.write_text(text, encoding="utf-8")
        if Path(compiler).stem.lower() == "cl":
            command = [compiler, "/nologo", "/std:c++17", "/EHsc", "/W4", "/WX",
                       *[f"/I{p}" for p in include], str(source_file), f"/Fe:{binary}"]
        else:
            command = [compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror",
                       *[f"-I{p}" for p in include], str(source_file), "-o", str(binary)]
        subprocess.run(command, cwd=work, check=True)
        subprocess.run([binary], cwd=work, check=True)
    print("PASS: 8 UEFI XAML/source constraints; no GUI, HCS, disk, or host catalog operations")


if __name__ == "__main__":
    main()
