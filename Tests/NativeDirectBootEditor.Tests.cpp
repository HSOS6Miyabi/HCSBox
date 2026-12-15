#include "../NanaBox/NativeDirectBootEditor.h"
#include <string>

int main()
{
    using namespace NanaBox::NativeDirectBootEditor;
    const char* kernel = R"(D:\guest images\vmlinuz)";
    if (Validate(true, false, false, kernel, "", "root=/dev/sda") != Issue::None) return 1;
    if (Validate(true, false, false, kernel, "E:/staged/initrd", "") != Issue::None) return 2;
    if (Validate(false, false, false, kernel, "", "") != Issue::Guest) return 3;
    if (Validate(true, true, false, kernel, "", "") != Issue::SecureBoot) return 4;
    if (Validate(true, false, true, kernel, "", "") != Issue::UefiConsole) return 5;
    for (auto invalid : {"", "D:relative", "D:/", "../vmlinuz", R"(\\share\x)", R"(\\?\D:\k)",
                         "D:/kernel:stream", "D:/kernel?", "D:/ke\nrnel"})
    {
        if (Validate(true, false, false, invalid, "", "") != Issue::KernelPath) return 6;
    }
    if (Validate(true, false, false, kernel, "relative.initrd", "") != Issue::InitrdPath) return 7;
    if (Validate(true, false, false, kernel, "", std::string("x\0y", 3)) != Issue::CommandLine) return 8;
    if (Validate(true, false, false, kernel, "", "bad\rvalue") != Issue::CommandLine) return 9;
    if (Validate(true, false, false, kernel, "", std::string(32768, 'x')) != Issue::CommandLine) return 10;
}
