#define wmain NativePlan9FrontendEntry
#include "../GuestTool/WinFspPlan9.cpp"
#undef wmain

#include <array>
#include <iostream>
#include <string>

namespace
{
    void Check(bool condition,char const* message)
    {
        if(!condition)throw std::runtime_error(message);
    }

    void CheckStatus(NTSTATUS status,char const* operation)
    {
        if(status<0)throw std::runtime_error(std::string(operation)+" failed with NTSTATUS "+std::to_string(static_cast<std::uint32_t>(status)));
    }

    PVOID OpenPath(FSP_FILE_SYSTEM_INTERFACE const& callbacks,FSP_FILE_SYSTEM* fs,PWSTR path,
        UINT32 options,UINT32 access)
    {
        Check(callbacks.Open!=nullptr,"WinFsp Open callback is missing");
        PVOID context=nullptr;
        FSP_FSCTL_FILE_INFO info{};
        CheckStatus(callbacks.Open(fs,path,options,access,&context,&info),"Open callback");
        Check(context!=nullptr,"Open callback returned an empty file context");
        return context;
    }

    void ReadEquals(FSP_FILE_SYSTEM_INTERFACE const& callbacks,FSP_FILE_SYSTEM* fs,PVOID context,
        std::string const& expected,char const* operation)
    {
        Check(callbacks.Read!=nullptr,"WinFsp Read callback is missing");
        std::array<char,128> buffer{};
        ULONG count=0;
        CheckStatus(callbacks.Read(fs,context,buffer.data(),0,static_cast<ULONG>(buffer.size()),&count),operation);
        Check(count==expected.size(),"Read callback returned an unexpected length");
        Check(std::string(buffer.data(),count)==expected,operation);
    }

    void Cleanup(FSP_FILE_SYSTEM_INTERFACE const& callbacks,FSP_FILE_SYSTEM* fs,PVOID context,ULONG flags)
    {
        Check(callbacks.Cleanup!=nullptr,"WinFsp Cleanup callback is missing");
        callbacks.Cleanup(fs,context,nullptr,flags);
    }

    void Close(FSP_FILE_SYSTEM_INTERFACE const& callbacks,FSP_FILE_SYSTEM* fs,PVOID context)
    {
        Check(callbacks.Close!=nullptr,"WinFsp Close callback is missing");
        callbacks.Close(fs,context);
    }
}

int main(int argc,char** argv)
{
    try
    {
        Check(argc==2,"usage: WinFspPlan9NativeCallbacks.Tests.exe <synthetic-9P-port>");
        auto port=static_cast<unsigned>(std::stoul(argv[1]));
        Check(port>0&&port<=65535,"synthetic 9P port is outside the TCP range");

        Context context(port,true,false,L"",L"");
        context.P9.Connect("root",true);
        Check(context.P9.SupportsObjectDelete(),"synthetic 9P server did not negotiate opened-object deletion");
        NativePlan9Filesystem native(context);
        FSP_FILE_SYSTEM fakeFileSystem{};
        fakeFileSystem.UserContext=&native;
        auto const& callbacks=native.CallbackTestInterface();

        auto sourceTree=OpenPath(callbacks,&fakeFileSystem,const_cast<PWSTR>(L"\\src\\tree"),
            FILE_DIRECTORY_FILE,FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES);
        auto targetTree=OpenPath(callbacks,&fakeFileSystem,const_cast<PWSTR>(L"\\dst\\tree"),
            FILE_DIRECTORY_FILE,FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES);
        auto sourceItem=OpenPath(callbacks,&fakeFileSystem,const_cast<PWSTR>(L"\\src\\tree\\item.bin"),
            FILE_NON_DIRECTORY_FILE,FILE_READ_DATA|FILE_WRITE_DATA);
        auto sourceDeleteOnClose=OpenPath(callbacks,&fakeFileSystem,const_cast<PWSTR>(L"\\src\\tree\\delete-on-close.bin"),
            FILE_NON_DIRECTORY_FILE,FILE_READ_DATA|FILE_WRITE_DATA);
        auto replacedItem=OpenPath(callbacks,&fakeFileSystem,const_cast<PWSTR>(L"\\dst\\tree\\item.bin"),
            FILE_NON_DIRECTORY_FILE,FILE_READ_DATA);

        Check(!NativePlan9Filesystem::CallbackTestDetached(sourceTree),"source directory started detached");
        Check(!NativePlan9Filesystem::CallbackTestDetached(targetTree),"target directory started detached");
        Check(!NativePlan9Filesystem::CallbackTestDetached(sourceItem),"source descendant started detached");
        Check(!NativePlan9Filesystem::CallbackTestDetached(replacedItem),"target descendant started detached");

        // A second guest handle unlinks the open target child, leaving its
        // directory empty while the target FileState still owns its old FID.
        auto remoteTargetParent=context.P9.Walk("/dst/tree");
        context.P9.UnlinkAt(remoteTargetParent,"item.bin",false);

        Check(callbacks.Rename!=nullptr,"WinFsp Rename callback is missing");
        CheckStatus(callbacks.Rename(&fakeFileSystem,nullptr,const_cast<PWSTR>(L"\\src\\tree"),
            const_cast<PWSTR>(L"\\dst\\tree"),TRUE),"replace directory Rename callback");

        Check(!NativePlan9Filesystem::CallbackTestDetached(sourceTree),"renamed source directory was detached");
        Check(!NativePlan9Filesystem::CallbackTestDetached(sourceItem),"renamed source descendant was detached");
        Check(!NativePlan9Filesystem::CallbackTestDetached(sourceDeleteOnClose),"renamed delete-on-close source descendant was detached");
        Check(NativePlan9Filesystem::CallbackTestDetached(targetTree),"replaced open directory was not detached");
        Check(NativePlan9Filesystem::CallbackTestDetached(replacedItem),"replaced open descendant was not detached");

        Check(callbacks.Write!=nullptr,"WinFsp Write callback is missing");
        constexpr char replacement[]="moved-source";
        ULONG written=0;
        FSP_FSCTL_FILE_INFO info{};
        CheckStatus(callbacks.Write(&fakeFileSystem,sourceItem,const_cast<char*>(replacement),0,
            sizeof(replacement)-1,FALSE,FALSE,&written,&info),"Write through renamed source FID");
        Check(written==sizeof(replacement)-1,"Write callback returned an unexpected length");

        // A stale target handle must keep its old FID and must not delete the
        // new object that now occupies the same namespace name.
        Cleanup(callbacks,&fakeFileSystem,replacedItem,FspCleanupDelete);
        ReadEquals(callbacks,&fakeFileSystem,replacedItem,"old-target-item","read replaced target FID");
        ReadEquals(callbacks,&fakeFileSystem,sourceItem,replacement,"read renamed source FID");

        // Delete disposition must be accepted before Cleanup, which has no
        // status result. The moved child is removed through its opened FID.
        Check(callbacks.CanDelete!=nullptr,"WinFsp CanDelete callback is missing");
        CheckStatus(callbacks.CanDelete(&fakeFileSystem,sourceDeleteOnClose,
            const_cast<PWSTR>(L"\\dst\\tree\\delete-on-close.bin")),"CanDelete callback for moved child");
        Cleanup(callbacks,&fakeFileSystem,sourceDeleteOnClose,FspCleanupDelete);
        ReadEquals(callbacks,&fakeFileSystem,sourceDeleteOnClose,"source-delete","read deleted source FID");

        // The replaced directory's delete-on-close cleanup must likewise avoid
        // issuing Rmdir against the newly installed source directory.
        Cleanup(callbacks,&fakeFileSystem,targetTree,FspCleanupDelete);
        ReadEquals(callbacks,&fakeFileSystem,sourceItem,replacement,"source survives stale-target cleanup");

        Cleanup(callbacks,&fakeFileSystem,sourceTree,0);
        Cleanup(callbacks,&fakeFileSystem,sourceItem,0);
        Close(callbacks,&fakeFileSystem,sourceTree);
        Close(callbacks,&fakeFileSystem,targetTree);
        Close(callbacks,&fakeFileSystem,sourceItem);
        Close(callbacks,&fakeFileSystem,sourceDeleteOnClose);
        Close(callbacks,&fakeFileSystem,replacedItem);

        // The staged guest directory's first restart refuses an unverified
        // namespace identity. The actual callback must surface retry and
        // release its directory buffer so the caller can enumerate again.
        auto retryDirectory=OpenPath(callbacks,&fakeFileSystem,const_cast<PWSTR>(L"\\retry"),
            FILE_DIRECTORY_FILE,FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES);
        Check(callbacks.ReadDirectory!=nullptr,"WinFsp ReadDirectory callback is missing");
        std::array<BYTE,8192> retryBuffer{};
        ULONG retryCount=99;
        auto retryStatus=callbacks.ReadDirectory(&fakeFileSystem,retryDirectory,
            nullptr,nullptr,retryBuffer.data(),static_cast<ULONG>(retryBuffer.size()),&retryCount);
        Check(retryStatus==FspNtStatusFromWin32(ERROR_RETRY),
            "guest EAGAIN on Readdir maps to ERROR_RETRY");
        Check(retryCount==0,"retryable Readdir returns no partial directory entries");
        CheckStatus(callbacks.ReadDirectory(&fakeFileSystem,retryDirectory,
            nullptr,nullptr,retryBuffer.data(),static_cast<ULONG>(retryBuffer.size()),&retryCount),
            "second ReadDirectory call on the same opened FID");
        Check(retryCount>0,"retryable Readdir did not refill the directory buffer");
        Close(callbacks,&fakeFileSystem,retryDirectory);

        // The Python loopback peer closes the transport on this directory's
        // first TREADDIR. The real WinFsp callback must preserve the broken
        // wire status instead of returning the generic Guard/EIO status.
        std::cerr<<"Readdir disconnect: opening test directory\n";
        auto disconnectedDirectory=OpenPath(callbacks,&fakeFileSystem,const_cast<PWSTR>(L"\\src"),
            FILE_DIRECTORY_FILE,FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES);
        std::cerr<<"Readdir disconnect: invoking callback\n";
        Check(callbacks.ReadDirectory!=nullptr,"WinFsp ReadDirectory callback is missing");
        std::array<BYTE,8192> directoryBuffer{};
        ULONG directoryCount=99;
        auto directoryStatus=callbacks.ReadDirectory(&fakeFileSystem,disconnectedDirectory,
            nullptr,nullptr,directoryBuffer.data(),static_cast<ULONG>(directoryBuffer.size()),&directoryCount);
        std::cerr<<"Readdir disconnect: callback returned\n";
        if(directoryStatus!=FspNtStatusFromWin32(ERROR_DEVICE_NOT_CONNECTED))
            std::cerr<<"Readdir disconnect status actual=0x"<<std::hex<<static_cast<std::uint32_t>(directoryStatus)
                <<" expected=0x"<<static_cast<std::uint32_t>(FspNtStatusFromWin32(ERROR_DEVICE_NOT_CONNECTED))
                <<" count="<<std::dec<<directoryCount<<'\n';
        Check(directoryStatus==FspNtStatusFromWin32(ERROR_DEVICE_NOT_CONNECTED),
            "Readdir transport disconnect maps to ERROR_DEVICE_NOT_CONNECTED");
        Check(directoryCount==0,"disconnected Readdir returns no partial directory entries");
        Close(callbacks,&fakeFileSystem,disconnectedDirectory);
        std::cout<<"Native WinFsp replace/open-FID callbacks passed against synthetic 9P.\n";
        return 0;
    }
    catch(std::exception const& error)
    {
        std::cerr<<error.what()<<'\n';
        return 1;
    }
}
