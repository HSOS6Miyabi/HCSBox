// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifdef _WIN32
#include "WindowsGuestToolNativeLedger.h"
#include "WindowsGuestToolNativeStageWindows.h"
#include <cstring>

namespace NanaBox::GuestToolOwnedUpdate::Ledger
{
    // Disabled worker-side persistence seam. Only a verified current
    // LocalSystem owner and the exact protected detached job may call this.
    class WindowsStore
    {
        std::wstring Directory;
        Detail::FileHandle PinnedDirectory;
        Id Job{};
        bool Exists(wchar_t const* leaf)const
        {
            const auto attributes=::GetFileAttributesW((Directory+leaf).c_str());
            if(attributes!=INVALID_FILE_ATTRIBUTES)return true;
            if(::GetLastError()==ERROR_FILE_NOT_FOUND)return false;
            Detail::Fail(L"Cannot determine the protected update artifact state");
        }
        static void RequireSystem()
        {
            HANDLE raw=nullptr;
            if(!::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,&raw))
                Detail::Fail(L"Cannot inspect ledger writer identity");
            struct Close {HANDLE Value;~Close(){::CloseHandle(Value);}} token{raw};
            alignas(TOKEN_USER) unsigned char storage[sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE]{};
            DWORD bytes=0;
            if(!::GetTokenInformation(raw,TokenUser,storage,sizeof(storage),&bytes)||
               !::IsWellKnownSid(reinterpret_cast<TOKEN_USER*>(storage)->User.Sid,WinLocalSystemSid))
                Detail::Fail(L"Native update ledger requires LocalSystem",ERROR_ACCESS_DENIED);
        }
        static void CheckObject(HANDLE object,bool directory)
        {
            BY_HANDLE_FILE_INFORMATION info{};
            if(!::GetFileInformationByHandle(object,&info)||
               info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT||
               static_cast<bool>(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=directory||
               (!directory&&info.nNumberOfLinks!=1))
                Detail::Fail(L"Untrusted native update ledger artifact",ERROR_ACCESS_DENIED);
            PSID owner=nullptr;PACL acl=nullptr;PSECURITY_DESCRIPTOR raw=nullptr;
            const auto status=::GetSecurityInfo(object,SE_FILE_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,
                &owner,nullptr,&acl,nullptr,&raw);
            struct Free {PSECURITY_DESCRIPTOR Value;~Free(){if(Value)::LocalFree(Value);}} release{raw};
            SECURITY_DESCRIPTOR_CONTROL control{};DWORD revision{};
            PVOID entry=nullptr;
            if(status||!owner||!::IsWellKnownSid(owner,WinLocalSystemSid)||!acl||acl->AceCount!=1||
               !::GetSecurityDescriptorControl(raw,&control,&revision)||(directory&&!(control&SE_DACL_PROTECTED))||
               !::GetAce(acl,0,&entry))
                Detail::Fail(L"Native update ledger has untrusted ownership or access",ERROR_ACCESS_DENIED);
            const auto* ace=static_cast<ACCESS_ALLOWED_ACE const*>(entry);
            if(ace->Header.AceType!=ACCESS_ALLOWED_ACE_TYPE||
               (ace->Header.AceFlags&INHERIT_ONLY_ACE)||ace->Mask!=FILE_ALL_ACCESS||
               !::IsWellKnownSid(const_cast<DWORD*>(&ace->SidStart),WinLocalSystemSid))
                Detail::Fail(L"Native update ledger is not restricted to LocalSystem",ERROR_ACCESS_DENIED);
        }
        static constexpr wchar_t ResultFile[]=L"\\native-result.bin";
        static constexpr wchar_t TempFile[]=L"\\native-result.pending";
        static constexpr wchar_t LockFile[]=L"\\native-result.lock";
        static constexpr wchar_t ImageFile[]=L"\\installed-worker-copy.exe";

        void Lock(Detail::FileHandle& lock)
        {
            lock.value=::CreateFileW((Directory+LockFile).c_str(),DELETE|READ_CONTROL|FILE_READ_ATTRIBUTES,
                0,nullptr,CREATE_NEW,FILE_FLAG_DELETE_ON_CLOSE|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
            if(lock.value==INVALID_HANDLE_VALUE)Detail::Fail(L"Native update result already has a writer");
            CheckObject(lock.value,false);
        }
        Wire Read()
        {
            Detail::FileHandle file;
            file.value=::CreateFileW((Directory+ResultFile).c_str(),GENERIC_READ|READ_CONTROL,FILE_SHARE_READ,
                nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
            if(file.value==INVALID_HANDLE_VALUE)Detail::Fail(L"Cannot open the protected native update result");
            CheckObject(file.value,false);
            LARGE_INTEGER size{};Wire bytes{};DWORD read=0;
            if(!::GetFileSizeEx(file.value,&size)||size.QuadPart!=static_cast<LONGLONG>(bytes.size())||
               !::ReadFile(file.value,bytes.data(),static_cast<DWORD>(bytes.size()),&read,nullptr)||read!=bytes.size())
                Detail::Fail(L"Invalid protected native update result size",ERROR_INVALID_DATA);
            return bytes;
        }
        void Write(Wire const& bytes,bool replace)
        {
            const auto temp=Directory+TempFile;
            {
                Detail::FileHandle file;
                file.value=::CreateFileW(temp.c_str(),GENERIC_WRITE|READ_CONTROL|FILE_READ_ATTRIBUTES,0,nullptr,
                    CREATE_NEW,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
                if(file.value==INVALID_HANDLE_VALUE)Detail::Fail(L"An interrupted native update write requires review");
                CheckObject(file.value,false);
                DWORD written=0;
                if(!::WriteFile(file.value,bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr)||
                   written!=bytes.size()||!::FlushFileBuffers(file.value))
                    Detail::Fail(L"Cannot durably write the update result");
            }
            // Both names live under the same pinned non-linked SYSTEM-only
            // directory. Retain the pending file on error, as ambiguity.
            if(!::MoveFileExW(temp.c_str(),(Directory+ResultFile).c_str(),
                MOVEFILE_WRITE_THROUGH|(replace?MOVEFILE_REPLACE_EXISTING:0)))
                Detail::Fail(L"Cannot publish the protected update result");
        }
    public:
        explicit WindowsStore(std::wstring directory):Directory(std::move(directory))
        {
            RequireSystem();
            wchar_t system[32768];auto const length=::GetSystemDirectoryW(system,32768);
            if(!length||length>=32768)Detail::Fail(L"Cannot verify native update ledger root");
            auto const prefix=std::wstring(system,length)+L"\\NanaBoxGuestNative-";
            GUID id{};wchar_t formatted[40]{};
            if(Directory.size()!=prefix.size()+38||_wcsnicmp(Directory.c_str(),prefix.c_str(),prefix.size())||
               FAILED(::CLSIDFromString(Directory.c_str()+prefix.size(),&id))||
               !::StringFromGUID2(id,formatted,40)||_wcsicmp(formatted,Directory.c_str()+prefix.size()))
                Detail::Fail(L"Invalid protected native update job path",ERROR_INVALID_NAME);
            static_assert(sizeof(id)==16);
            std::memcpy(Job.data(),&id,Job.size());
            PinnedDirectory.value=::CreateFileW(Directory.c_str(),READ_CONTROL|FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
                FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr);
            if(PinnedDirectory.value==INVALID_HANDLE_VALUE)Detail::Fail(L"Cannot pin protected native update job directory");
            CheckObject(PinnedDirectory.value,true);
        }
        Id Identity()const noexcept{return Job;}
        Record Snapshot()
        {
            if(Exists(TempFile))throw std::runtime_error("Native update has an interrupted result write; recovery required");
            auto const r=Decode(Read(),HashNativeStage);
            if(r.Job!=Job)throw std::runtime_error("Native update result belongs to a different job");
            if(Exists(TempFile))throw std::runtime_error("Native update result changed during inspection");
            return r;
        }
        void Reserve(Record const& record)
        {
            Detail::FileHandle lock;Lock(lock);
            if(record.Job!=Job||record.State!=Phase::Reserved||Exists(ResultFile)||Exists(TempFile))
                throw std::runtime_error("Native update job cannot be reserved twice");
            Write(Encode(record,HashNativeStage),false);
        }
        void Advance(Record const& expected,Record const& record)
        {
            Detail::FileHandle lock;Lock(lock);
            if(expected.Job!=Job||!CanAdvance(expected,record)||Exists(TempFile)||
               Read()!=Encode(expected,HashNativeStage))
                throw std::runtime_error("Native update ledger transition is stale or ambiguous");
            Write(Encode(record,HashNativeStage),true);
        }

        // Retain the ledger. Only the precise copy is eligible, and only
        // after a known terminal outcome and an independently proven worker
        // exit for its original PID plus creation time. No traversal.
        template<class WorkerExited>
        bool DeleteCompletedWorkerCopy(Record const& expected,WorkerExited workerExited)
        {
            Detail::FileHandle lock;Lock(lock);
            if(expected.Job!=Job||!Complete(expected.State)||Exists(TempFile)||
               Read()!=Encode(expected,HashNativeStage))return false;
            // The provider must return an actual exited process identity
            // from the original authenticated process object (or zero).
            const auto exited=workerExited(expected.Worker);
            if(!Known(exited)||!(exited==expected.Worker))return false;
            Detail::FileHandle file;
            file.value=::CreateFileW((Directory+ImageFile).c_str(),GENERIC_READ|READ_CONTROL|DELETE,FILE_SHARE_READ,
                nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
            if(file.value==INVALID_HANDLE_VALUE)return false;
            CheckObject(file.value,false);
            LARGE_INTEGER size{};
            if(!::GetFileSizeEx(file.value,&size)||size.QuadPart<=0||size.QuadPart>32*1024*1024)return false;
            std::vector<unsigned char> bytes(static_cast<std::size_t>(size.QuadPart));
            DWORD read=0;
            if(!::ReadFile(file.value,bytes.data(),static_cast<DWORD>(bytes.size()),&read,nullptr)||
               read!=bytes.size()||!CleanupEligible(expected,exited,
                    HashNativeStage(bytes.data(),bytes.size()),false))return false;
            FILE_DISPOSITION_INFO disposition{TRUE};
            // Delete by validated handle, not by lossy path re-lookup.
            return ::SetFileInformationByHandle(file.value,FileDispositionInfo,&disposition,sizeof(disposition))!=FALSE;
        }
    };
}
#endif
