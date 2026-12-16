// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/GuestLinuxPciInventory.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>

namespace fs=std::filesystem;
using namespace NanaBox::GuestLinuxPciInventory;
struct Fixture
{
    fs::path Directory;
    Fixture()
    {
        auto pattern=(fs::temp_directory_path()/"hcs-pci-fixture.XXXXXX").string();
        auto created=::mkdtemp(pattern.data());
        assert(created);
        Directory=created;
    }
    ~Fixture()
    {
        std::error_code error;
        fs::remove_all(Directory,error);
    }
};
void Entry(fs::path const& dir,char const* name,char const* type,
    char const* vendor="0x1234\n",char const* device="0x5678\n")
{
    auto folder=dir/name;
    fs::create_directory(folder);
    std::ofstream(folder/"class")<<type;
    std::ofstream(folder/"vendor")<<vendor;
    std::ofstream(folder/"device")<<device;
}
int main()
{
    Fixture fixture;
    auto const root=fixture.Directory/"devices";
    assert(Inspect(root).Status==State::NotReported);
    fs::create_directory(root);
    auto empty=Inspect(root);
    assert(empty.Status==State::Observed&&empty.Functions.empty());
    assert(Inspect(fixture.Directory/"not-root"/"fake").Status==State::NotReported);
    std::ofstream(fixture.Directory/"ordinary-file")<<"not a directory";
    assert(Inspect(fixture.Directory/"ordinary-file").Status==State::Unreadable);

    Entry(root,"0000:11:01.0","0x020000\n");
    Entry(root,"0000:03:01.0","0x060400\n");
    Entry(root,"0000:10:01.0","0x030000\n");
    fs::create_symlink("../../drivers/vfio-pci",root/"0000:11:01.0"/"driver");
    auto rows=Inspect(root);
    assert(rows.Status==State::Observed&&rows.Functions.size()==2);
    assert(rows.Functions[0].Bdf=="0000:03:01.0"&&rows.Functions[0].DriverName.empty());
    assert(rows.Functions[1].Bdf=="0000:11:01.0"&&rows.Functions[1].DriverName=="vfio-pci");
    assert(rows.Functions[0].Vendor==rows.Functions[1].Vendor&&rows.Functions[0].Device==rows.Functions[1].Device);

    Entry(root,"0000:14:01.0","0x020000extra\n");
    Entry(root,"0000:15:01.0","0x020000\n","0x12z4\n");
    Entry(root,"0000:16:01.0","0x020000\n");
    Entry(root,"0000:16:21.1","0x020000\n");
    fs::create_symlink("../../drivers/bad name",root/"0000:16:01.0"/"driver");
    fs::remove(root/"0000:16:01.0"/"device");
    rows=Inspect(root);
    assert(rows.Status==State::Partial&&rows.UnreadableOrInvalid==4&&rows.Functions.size()==2);
    assert(Driver(root/"0000:16:01.0"/"driver").empty());

    auto many=fixture.Directory/"many";
    fs::create_directory(many);
    for(unsigned index=0;index<=MaximumReported;++index)
    {
        char name[24];
        std::snprintf(name,sizeof(name),"0000:%02x:01.0",index);
        Entry(many,name,"0x020000\n");
    }
    rows=Inspect(many);
    assert(rows.Status==State::LimitExceeded&&rows.Functions.size()==MaximumReported);

    auto unrecognized=fixture.Directory/"unrecognized";
    fs::create_directory(unrecognized);
    for(std::size_t index=0;index<=MaximumScanned;++index)
        fs::create_directory(unrecognized/("entry-"+std::to_string(index)));
    auto capped=Inspect(unrecognized);
    assert(capped.Status==State::LimitExceeded&&capped.UnreadableOrInvalid==MaximumScanned);
    assert(capped.Functions.empty());
}
