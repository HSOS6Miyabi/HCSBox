#include "GuestLinuxGpuMaintenance.h"
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <openssl/evp.h>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace NanaBox::GpuDeployment
{
struct LinuxProjectionTestAccess
{
    using Store=LinuxPackageStore;
    using Fd=Store::Fd;
    static std::unique_ptr<Store> Create(int root,int packages)
    {return std::unique_ptr<Store>(new Store(Fd(::fcntl(root,F_DUPFD_CLOEXEC,3)),Fd(::fcntl(packages,F_DUPFD_CLOEXEC,3))));}
    static void ProjectAt(Store& store,std::string const& id,int root){store.ProjectAt(id,root);}
    static void RetireProjectionAt(Store& store,std::string const& id,int root){store.RetireProjectionAt(id,root);}
    static void SetActive(Store& store,std::string const& id)
    {Store::Atomic(store.Directory.Value,"active.json",nlohmann::json{{"Version",1},{"PackageId",id}}.dump()+"\n");}
    static void SetPending(Store& store)
    {Store::Atomic(store.Directory.Value,"journal.json","{}\n");}
    static void ClearPending(Store& store)
    {if(::unlinkat(store.Directory.Value,"journal.json",0))throw std::runtime_error("clear fixture journal failed");}
    static nlohmann::json Receipt(Store& store,std::string const& id)
    {auto package=Store::Child(store.Packages.Value,id);return nlohmann::json::parse(Store::Read(package.Value,"projection.json"));}
    static void WriteReceipt(Store& store,std::string const& id,nlohmann::json const& receipt)
    {auto package=Store::Child(store.Packages.Value,id);Store::Atomic(package.Value,"projection.json",receipt.dump()+"\n");}
};
struct GpuReferenceCensusTestAccess
{
    static GpuReferenceReport CollectAt(std::set<GpuFileIdentity> files,std::set<int> pins,int procRoot)
    {GpuReferenceCensus census(std::move(files),std::move(pins));return census.CollectAt(procRoot);}
};
}

namespace
{
    namespace Fs=std::filesystem;
    using Json=nlohmann::json;
    constexpr char PackageA[]="11111111111111111111111111111111";
    constexpr char PackageB[]="22222222222222222222222222222222";
    int Checks=0,Failures=0;
    void Check(bool value,char const* label){++Checks;if(!value){++Failures;std::cerr<<"FAIL: "<<label<<'\n';}}
    template<class F> bool Rejects(F&& action){try{action();return false;}catch(...){return true;}}
    void MakeDirectory(Fs::path const& path)
    {Fs::create_directories(path);if(::chmod(path.c_str(),0700))throw std::runtime_error("chmod fixture directory failed");}
    int OpenDirectory(Fs::path const& path)
    {int fd=::open(path.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);if(fd<0)throw std::runtime_error("open fixture directory failed");return fd;}
    std::string Digest(std::string const& value)
    {
        unsigned char bytes[32]{};unsigned length=0;
        if(::EVP_Digest(value.data(),value.size(),bytes,&length,::EVP_sha256(),nullptr)!=1||length!=32)throw std::runtime_error("fixture SHA failed");
        std::string result;for(auto byte:bytes){result+="0123456789abcdef"[byte>>4];result+="0123456789abcdef"[byte&15];}return result;
    }
    std::string Elf(std::uint16_t machine)
    {
        std::string value(64,'\0');value[0]='\x7f';value[1]='E';value[2]='L';value[3]='F';value[4]=2;value[5]=1;
        value[6]=1;value[18]=static_cast<char>(machine&0xff);value[19]=static_cast<char>(machine>>8);return value;
    }
    std::string GuestMachine()
    {struct utsname value{};if(::uname(&value))throw std::runtime_error("uname failed");return value.machine;}
    struct Fixture
    {
        char name[64]="/tmp/nanabox-gpu-projection.XXXXXX";
        Fs::path Base,Packages,Projection;
        int Root=-1,PackagesFd=-1,ProjectionFd=-1;
        std::unique_ptr<NanaBox::GpuDeployment::LinuxPackageStore> Store;
        Fixture()
        {
            auto created=::mkdtemp(name);if(!created)throw std::runtime_error("mkdtemp failed");Base=created;
            if(::chmod(Base.c_str(),0700))throw std::runtime_error("chmod fixture root failed");
            Packages=Base/"packages";Projection=Base/"projection";MakeDirectory(Packages);MakeDirectory(Projection);
            Root=OpenDirectory(Base);PackagesFd=OpenDirectory(Packages);ProjectionFd=OpenDirectory(Projection);
            Store=NanaBox::GpuDeployment::LinuxProjectionTestAccess::Create(Root,PackagesFd);
        }
        ~Fixture()
        {
            Store.reset();for(auto fd:{ProjectionFd,PackagesFd,Root})if(fd>=0)::close(fd);
            std::error_code error;Fs::remove_all(Base,error);
        }
        Fs::path Package(std::string const& id)const{return Packages/id;}
        Fs::path ProjectionPath(std::string const& relative)const{return Projection/relative;}
        void AddPackage(std::string const& id,std::vector<std::pair<std::string,std::string>> files)
        {
            auto package=Package(id);MakeDirectory(package);
            Json inventory=Json::array();
            for(auto const& [path,content]:files)
            {
                auto full=package/path;MakeDirectory(full.parent_path());
                {std::ofstream output(full,std::ios::binary);output.write(content.data(),static_cast<std::streamsize>(content.size()));if(!output)throw std::runtime_error("write fixture package file failed");}
                if(::chmod(full.c_str(),0600))throw std::runtime_error("chmod package file failed");
                inventory.push_back({{"Name",path},{"Role","LinuxDriver"},{"SHA256",Digest(content)},{"Size",content.size()}});
            }
            Json manifest={{"Version",1},{"TargetOs","Linux"},{"Architecture",GuestMachine()=="aarch64"?"arm64":"amd64"},
                {"PackageId",id},{"Files",inventory},{"Drivers",Json::array()}};
            {std::ofstream output(package/"gpu-package.json",std::ios::binary);output<<manifest.dump()<<"\n";if(!output)throw std::runtime_error("write fixture manifest failed");}
            ::chmod((package/"gpu-package.json").c_str(),0600);
        }
        void Project(std::string const& id)
        {NanaBox::GpuDeployment::LinuxProjectionTestAccess::ProjectAt(*Store,id,ProjectionFd);}
        void Retire(std::string const& id)
        {NanaBox::GpuDeployment::LinuxProjectionTestAccess::RetireProjectionAt(*Store,id,ProjectionFd);}
        Json Receipt(std::string const& id)
        {return NanaBox::GpuDeployment::LinuxProjectionTestAccess::Receipt(*Store,id);}
        Fs::path Output(std::string const& relative)const{return ProjectionPath(relative);}
    };
    struct LinkIdentity{std::uint64_t Device=0,Inode=0;};
    LinkIdentity Identity(Fs::path const& path)
    {struct stat value{};if(::lstat(path.c_str(),&value))throw std::runtime_error("lstat fixture link failed");return {static_cast<std::uint64_t>(value.st_dev),static_cast<std::uint64_t>(value.st_ino)};}
    std::string LinkTarget(Fs::path const& path)
    {return Fs::read_symlink(path).string();}
    int PinLink(Fs::path const& path)
    {int fd=::open(path.c_str(),O_PATH|O_NOFOLLOW|O_CLOEXEC);if(fd<0)throw std::runtime_error("pin symlink failed");return fd;}
    void TestProjectReceiptRecoveryRetire()
    {
        Fixture f;auto content=Elf(GuestMachine()=="aarch64"?183:62);f.AddPackage(PackageA,{{"linux/drivers/vendor/a.ko",content}});
        f.Project(PackageA);auto output=f.Output("vendor/a.ko");auto receipt=f.Receipt(PackageA);
        Check(LinkTarget(output)=="/var/lib/nanabox-gpu/packages/"+std::string(PackageA)+"/linux/drivers/vendor/a.ko","projection points at the exact authenticated package file");
        Check(receipt.at("Entries").size()==1&&receipt.at("Entries")[0].at("Path")=="vendor/a.ko","atomic receipt contains the owned projection entry");
        auto identity=Identity(output);Check(receipt.at("Entries")[0].at("Link").at("Device")==identity.Device&&receipt.at("Entries")[0].at("Link").at("Inode")==identity.Inode,"receipt binds the created symlink device/inode");
        f.Project(PackageA);Check(Fs::is_symlink(output)&&Identity(output).Inode==identity.Inode,"reprojection is idempotent for the retained link identity");
        f.Retire(PackageA);Check(!Fs::exists(output)&&!Fs::exists(f.Package(PackageA)/"projection.json"),"retirement removes only receipt-owned link and commits receipt removal");
        Check(Fs::exists(f.Package(PackageA)/"linux/drivers/vendor/a.ko"),"retirement leaves authenticated package files intact");
    }
    void TestActiveAndPendingRetirementFailClosed()
    {
        Fixture f;auto content=Elf(GuestMachine()=="aarch64"?183:62);
        f.AddPackage(PackageA,{{"linux/drivers/vendor/owned.ko",content}});f.Project(PackageA);
        auto output=f.Output("vendor/owned.ko"),receipt=f.Package(PackageA)/"projection.json";
        auto identity=Identity(output);auto receiptBefore=f.Receipt(PackageA).dump();
        NanaBox::GpuDeployment::LinuxProjectionTestAccess::SetActive(*f.Store,PackageA);
        Check(Rejects([&]{f.Retire(PackageA);}),"active package generation cannot retire its owned projection");
        Check(Fs::is_symlink(output)&&Identity(output).Inode==identity.Inode&&f.Receipt(PackageA).dump()==receiptBefore,
            "active-generation guard preserves exact owned link identity and durable receipt");

        NanaBox::GpuDeployment::LinuxProjectionTestAccess::SetActive(*f.Store,PackageB);
        NanaBox::GpuDeployment::LinuxProjectionTestAccess::SetPending(*f.Store);
        Check(Rejects([&]{f.Retire(PackageA);}),"pending registration journal blocks inactive projection retirement");
        Check(Fs::is_symlink(output)&&Identity(output).Inode==identity.Inode&&f.Receipt(PackageA).dump()==receiptBefore,
            "pending-journal guard fails closed without changing the link, receipt or package");

        NanaBox::GpuDeployment::LinuxProjectionTestAccess::ClearPending(*f.Store);
        f.Retire(PackageA);
        Check(!Fs::exists(output)&&!Fs::exists(receipt)&&Fs::exists(f.Package(PackageA)/"linux/drivers/vendor/owned.ko"),
            "inactive generation retires only its receipt-owned projection and retains package payload");
    }
    void TestForeignAndCrossPackageNoOverwrite()
    {
        auto contentA=Elf(GuestMachine()=="aarch64"?183:62),contentB=contentA;contentB[30]='B';
        {
            Fixture f;f.AddPackage(PackageA,{{"linux/drivers/vendor/foreign.ko",contentA}});
            MakeDirectory(f.ProjectionPath("vendor"));auto foreign=f.Output("vendor/foreign.ko");
            {std::ofstream out(foreign,std::ios::binary);out<<"foreign exact path";}::chmod(foreign.c_str(),0600);auto before=Fs::file_size(foreign);
            Check(Rejects([&]{f.Project(PackageA);}),"wrong-content foreign destination refuses projection");
            Check(Fs::is_regular_file(foreign)&&Fs::file_size(foreign)==before,"foreign destination remains unchanged");
            Check(!Fs::exists(f.Package(PackageA)/"projection.json"),"foreign conflict is not falsely recorded as owned");
        }
        {
            Fixture f;f.AddPackage(PackageA,{{"linux/drivers/vendor/shared.ko",contentA}});f.AddPackage(PackageB,{{"linux/drivers/vendor/shared.ko",contentB}});
            f.Project(PackageA);auto output=f.Output("vendor/shared.ko");auto original=LinkTarget(output);auto inode=Identity(output).Inode;
            Check(Rejects([&]{f.Project(PackageB);}),"second package cannot adopt or replace another package projection");
            Check(Fs::is_symlink(output)&&LinkTarget(output)==original&&Identity(output).Inode==inode,"cross-package conflict preserves first package symlink identity");
            Check(!Fs::exists(f.Package(PackageB)/"projection.json"),"conflicting package receives no false ownership receipt");
        }
    }
    void TestPartialRecoveryAndWrongHash()
    {
        auto content=Elf(GuestMachine()=="aarch64"?183:62);
        {
            Fixture f;f.AddPackage(PackageA,{{"linux/drivers/vendor/recover.ko",content}});
            MakeDirectory(f.ProjectionPath("vendor"));auto parent=OpenDirectory(f.ProjectionPath("vendor"));
            constexpr char stage[]=".nanabox-gpu-fixture-stage";auto target="/var/lib/nanabox-gpu/packages/"+std::string(PackageA)+"/linux/drivers/vendor/recover.ko";
            if(::symlinkat(target.c_str(),parent,stage))throw std::runtime_error("create staged fixture link failed");
            struct stat link{},parentInfo{};if(::fstatat(parent,stage,&link,AT_SYMLINK_NOFOLLOW)||::fstat(parent,&parentInfo))throw std::runtime_error("inspect partial fixture failed");
            Json receipt={{"Version",1},{"PackageId",PackageA},{"Entries",Json::array({{{"Path","vendor/recover.ko"},{"Target",target},{"SHA256",Digest(content)},
                {"Parent",{{"Device",static_cast<std::uint64_t>(parentInfo.st_dev)},{"Inode",static_cast<std::uint64_t>(parentInfo.st_ino)}}},
                {"Link",{{"Device",static_cast<std::uint64_t>(link.st_dev)},{"Inode",static_cast<std::uint64_t>(link.st_ino)}}},{"Temporary",stage}}})}};
            NanaBox::GpuDeployment::LinuxProjectionTestAccess::WriteReceipt(*f.Store,PackageA,receipt);::close(parent);
            f.Project(PackageA);auto output=f.Output("vendor/recover.ko");
            Check(Fs::is_symlink(output)&&LinkTarget(output)==target,"recovery publishes the exact staged projection symlink");
            Check(!Fs::exists(f.Output(std::string("vendor/")+stage)),"recovery retires the exact staged hardlink after publication");
        }
        {
            Fixture f;f.AddPackage(PackageA,{{"linux/drivers/vendor/bad.ko",content}});
            auto path=f.Package(PackageA)/"linux/drivers/vendor/bad.ko";
            {std::ofstream out(path,std::ios::binary|std::ios::trunc);auto wrong=content;wrong.back()='X';out.write(wrong.data(),static_cast<std::streamsize>(wrong.size()));}
            Check(Rejects([&]{f.Project(PackageA);}),"package wrong hash fails before projection publication");
            Check(!Fs::exists(f.Output("vendor/bad.ko"))&&!Fs::exists(f.Package(PackageA)/"projection.json"),"wrong-hash package creates no link or ownership receipt");
        }
    }
    void TestIdentityRollbackAndParentReplacement()
    {
        auto content=Elf(GuestMachine()=="aarch64"?183:62);
        {
            Fixture f;f.AddPackage(PackageA,{{"linux/drivers/vendor/replaced.ko",content}});f.Project(PackageA);
            auto output=f.Output("vendor/replaced.ko");auto original=LinkTarget(output);auto originalIdentity=Identity(output);int pin=PinLink(output);
            if(::unlink(output.c_str())||::symlink(original.c_str(),output.c_str()))throw std::runtime_error("replace same-target link failed");
            auto changed=Identity(output);Check(changed.Device!=originalIdentity.Device||changed.Inode!=originalIdentity.Inode,"replacement symlink has a different recorded inode");
            Check(Rejects([&]{f.Retire(PackageA);}),"retirement rejects a replaced link even when target text is unchanged");
            Check(Fs::is_symlink(output)&&LinkTarget(output)==original&&Fs::exists(f.Package(PackageA)/"projection.json"),"identity failure preserves foreign replacement and receipt");
            ::close(pin);
        }
        {
            Fixture f;f.AddPackage(PackageA,{{"linux/drivers/vendor/a.ko",content},{"linux/drivers/vendor/b.ko",content+"B"}});f.Project(PackageA);
            auto first=f.Output("vendor/a.ko"),second=f.Output("vendor/b.ko");auto firstTarget=LinkTarget(first);
            int pin=PinLink(second);if(::unlink(second.c_str())||::symlink("/foreign/changed",second.c_str()))throw std::runtime_error("tamper second link failed");
            Check(Rejects([&]{f.Retire(PackageA);}),"retirement validates every receipt identity before deleting any link");
            Check(Fs::is_symlink(first)&&LinkTarget(first)==firstTarget,"failed retirement does not partially delete earlier valid projection");
            Check(Fs::is_symlink(second)&&LinkTarget(second)=="/foreign/changed"&&Fs::exists(f.Package(PackageA)/"projection.json"),"failed retirement preserves changed link and durable receipt");
            ::close(pin);
        }
        {
            Fixture f;f.AddPackage(PackageA,{{"linux/drivers/vendor/parent.ko",content}});f.Project(PackageA);
            Fs::rename(f.ProjectionPath("vendor"),f.ProjectionPath("vendor-old"));MakeDirectory(f.ProjectionPath("vendor"));
            {std::ofstream out(f.ProjectionPath("vendor/foreign"));out<<"retain";}
            Check(Rejects([&]{f.Retire(PackageA);}),"retirement refuses replaced parent directory identity");
            Check(Fs::is_symlink(f.ProjectionPath("vendor-old/parent.ko"))&&Fs::exists(f.ProjectionPath("vendor/foreign")),"parent replacement preserves old owned link and new foreign directory");
            Check(Fs::exists(f.Package(PackageA)/"projection.json"),"parent mismatch retains receipt for explicit recovery");
        }
    }
}
int main()
{
    try
    {
        TestProjectReceiptRecoveryRetire();TestActiveAndPendingRetirementFailClosed();TestForeignAndCrossPackageNoOverwrite();
        TestPartialRecoveryAndWrongHash();TestIdentityRollbackAndParentReplacement();
    }
    catch(std::exception const& error){++Failures;std::cerr<<"UNCAUGHT: "<<error.what()<<'\n';}
    std::cout<<"Production Linux GPU projection: "<<Checks<<" checks, "<<Failures<<" failures\n";
    return Failures?1:0;
}
