// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifndef _WIN32
#include <cerrno>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace NanaBox::GuestLinux::CloseDescriptors
{
    // Used only in the fork child, before any filesystem freeze. These wrappers
    // deliberately avoid libc directory streams, allocation and C++ locks.
    struct SystemCalls
    {
        static long CloseRange(unsigned first,unsigned last)noexcept
        {
#ifdef SYS_close_range
            return ::syscall(SYS_close_range,first,last,0u);
#else
            (void)first;(void)last;errno=ENOSYS;return -1;
#endif
        }
        static int OpenDirectory()noexcept
        {return static_cast<int>(::syscall(SYS_openat,AT_FDCWD,"/proc/self/fd",O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW,0));}
        static long ReadDirectory(int fd,void* buffer,std::size_t size)noexcept
        {
#ifdef SYS_getdents64
            return ::syscall(SYS_getdents64,fd,buffer,size);
#else
            (void)fd;(void)buffer;(void)size;errno=ENOSYS;return -1;
#endif
        }
        static int Close(int fd)noexcept
        {return static_cast<int>(::syscall(SYS_close,fd));}
    };

    // linux_dirent64 ABI, independent of libc's optional getdents64 wrapper.
    struct DirectoryEntry
    {
        std::uint64_t Inode;
        std::int64_t Offset;
        unsigned short Length;
        unsigned char Type;
        char Name[1];
    };

    inline bool Kept(int fd,int const* keep,std::size_t count)noexcept
    {
        for(std::size_t i=0;i<count&&keep[i]<=fd;++i)if(keep[i]==fd)return true;
        return false;
    }

    // An operation-only seam for tests: inject syscall results, or exercise this
    // helper alone in a disposable fork. No freeze/ioctl code is reachable here.
    // Ops must have SystemCalls' signatures and errno semantics, and must not
    // allocate, lock, open unrelated FDs or run user callbacks in production.
    template<class Ops> bool CloseExceptWith(int const* keep,std::size_t count)noexcept
    {
        if(count&&!keep){errno=EINVAL;return false;}
        for(std::size_t i=0;i<count;++i)
            if(keep[i]<0||(i&&keep[i-1]>=keep[i])){errno=EINVAL;return false;}

        unsigned first=0;bool enumerate=false;
        for(std::size_t i=0;i<count;++i)
        {
            auto preserved=static_cast<unsigned>(keep[i]);
            if(first<preserved&&Ops::CloseRange(first,preserved-1))
            {
                if(errno!=ENOSYS)return false;
                enumerate=true;break;
            }
            first=preserved+1;
        }
        if(!enumerate)
        {
            if(!Ops::CloseRange(first,~0u))return true;
            if(errno!=ENOSYS)return false;
        }

        // A previous successful range may already have closed some descriptors.
        // Enumerate what remains, including FDs above a lowered RLIMIT_NOFILE.
        // The child has no concurrent descriptor-opening threads; keep the
        // directory itself open until every returned batch has been processed.
        int directory;
        do{directory=Ops::OpenDirectory();}while(directory<0&&errno==EINTR);
        if(directory<0)return false;
        alignas(DirectoryEntry) unsigned char buffer[4096];
        constexpr std::size_t prefix=offsetof(DirectoryEntry,Name);
        bool success=true;
        for(;;)
        {
            long bytes;
            do{bytes=Ops::ReadDirectory(directory,buffer,sizeof(buffer));}while(bytes<0&&errno==EINTR);
            if(bytes<0){success=false;break;}
            if(!bytes)break;
            if(static_cast<unsigned long>(bytes)>sizeof(buffer)){errno=EIO;success=false;break;}
            std::size_t offset=0;
            while(offset<static_cast<std::size_t>(bytes))
            {
                auto available=static_cast<std::size_t>(bytes)-offset;
                if(available<prefix+1){errno=EIO;success=false;break;}
                // Copy the small native-endian record length bytewise, avoiding
                // unaligned struct access and libc memory routines after fork.
                unsigned short length;
                auto lengthBytes=reinterpret_cast<unsigned char*>(&length);
                for(std::size_t i=0;i<sizeof(length);++i)
                    lengthBytes[i]=buffer[offset+offsetof(DirectoryEntry,Length)+i];
                if(length<prefix+1||length>available){errno=EIO;success=false;break;}
                auto name=reinterpret_cast<char const*>(buffer+offset+prefix);
                auto capacity=static_cast<std::size_t>(length)-prefix;
                std::size_t size=0;while(size<capacity&&name[size])++size;
                if(!size||size==capacity){errno=EIO;success=false;break;}
                if(!(size==1&&name[0]=='.')&&!(size==2&&name[0]=='.'&&name[1]=='.'))
                {
                    int fd=0;
                    for(std::size_t i=0;i<size;++i)
                    {
                        if(name[i]<'0'||name[i]>'9'||fd>(INT_MAX-(name[i]-'0'))/10)
                        {errno=EIO;success=false;break;}
                        fd=fd*10+(name[i]-'0');
                    }
                    if(!success)break;
                    if(fd!=directory&&!Kept(fd,keep,count)&&Ops::Close(fd))
                    {success=false;break;}
                }
                offset+=length;
            }
            if(!success)break;
        }
        // Linux releases an FD even if close reports EINTR: never retry close.
        // Preserve any enumeration/close failure instead of hiding it during
        // cleanup. All failures cause the caller to exit before FIFREEZE.
        int error=errno;
        if(Ops::Close(directory)){if(success)return false;}
        if(!success)errno=error;
        return success;
    }

    inline bool CloseExcept(int const* keep,std::size_t count)noexcept
    {return CloseExceptWith<SystemCalls>(keep,count);}
}
#endif
