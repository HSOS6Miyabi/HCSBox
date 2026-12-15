// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

namespace
{
    // Included after the broker's protected catalog and ownership helpers.
    void WriteCloneFileNew(Fs::path const& path,std::string const& content)
    {
        Descriptor security;auto attributes=security.Attributes();
        auto temporary=path;temporary+=L"."+std::wstring(winrt::to_hstring(NanaBox::HcsNamespaceIdentity::NewKernelId()))+L".tmp";
        auto cleanup=Mile::ScopeExitTaskHandler([&](){::DeleteFileW(temporary.c_str());});
        winrt::handle file(::CreateFileW(temporary.c_str(),GENERIC_WRITE,0,&attributes,CREATE_NEW,
            FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_WRITE_THROUGH,nullptr));
        if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
        auto write=[&](char const* bytes,DWORD size)
        {DWORD written=0;winrt::check_bool(::WriteFile(file.get(),bytes,size,&written,nullptr));
            if(written!=size)winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT));};
        if(content.size()>16*1024*1024-3)throw winrt::hresult_invalid_argument();
        write("\xEF\xBB\xBF",3);write(content.data(),static_cast<DWORD>(content.size()));
        winrt::check_bool(::FlushFileBuffers(file.get()));
        file.close();
        winrt::check_bool(::MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_WRITE_THROUGH));
    }
    Json CloneRevision(Json const& profile,Fs::path const& snapshot)
    {
        NanaBox::HcsClone::SourceFile source(snapshot.wstring());
        return {{"Profile",profile},{"ConfigurationStamp",NanaBox::HcsClone::DescribeFile(source.File.get())}};
    }
    Json ExecuteStoppedCloneBroker(Catalog const& store,Json const& request,bool plan)
    {
        using namespace NanaBox;
        for(auto const& [key,value]:request.items())
            if(key!="Action"&&key!="Root"&&key!="ServiceName"&&key!="Id"&&key!="TargetName"&&
                !( !plan&&(key=="ExpectedRevision"||key=="Confirmed"||key=="OperationId")))
                throw winrt::hresult_invalid_argument(L"Unexpected stopped clone argument.");
        auto registration=OpenService(store,SERVICE_QUERY_CONFIG|SERVICE_QUERY_STATUS);
        auto id=CanonicalNativeCheckpointId(request.at("Id").get<std::string>());
        auto name=request.value("TargetName",std::string());
        if(name.empty()||name.size()>1024||name.find('\0')!=name.npos)throw winrt::hresult_invalid_argument();
        if(!plan&&!request.contains("OperationId"))throw winrt::hresult_invalid_argument(L"Create a stopped clone plan and reuse its operation identifier.");
        if(!plan&&(!request.at("Confirmed").is_boolean()||!request.at("Confirmed").get<bool>()))
            throw winrt::hresult_invalid_argument(L"Confirm independent stopped VM cloning before creating storage.");
        Json profile;unsigned count=0;
        store.Edit([&](Json& data){for(auto const& item:data.at("Machines"))
            if(CanonicalNativeCheckpointId(item.at("Id").get<std::string>())==id){profile=item;++count;}},false);
        if(count!=1)throw winrt::hresult_access_denied(L"The managed clone source is missing or ambiguous.");
        RequireNoPersistedDelegatedColdStart(profile);
        auto snapshot=store.Root/(std::wstring(winrt::to_hstring(profile.at("Id").get<std::string>()))+L".7b");
        if(profile.at("SnapshotPath").get<std::string>()!=winrt::to_string(snapshot.wstring()))throw winrt::hresult_access_denied();
        auto snapshotGuard=RequireProtectedStorage(snapshot);
        HcsClone::SourceFile sourceConfigurationPin(snapshot.wstring());
        auto configuration=DeserializeConfiguration(RuntimeStorage::ReadProtectedText(snapshot,16*1024*1024));
        if(profile.at("Name")!=configuration.Name)throw winrt::hresult_access_denied();
        auto operationRoot=store.Root/L"CloneOperations";
        std::string operation=request.contains("OperationId")?CanonicalNativeCheckpointId(request.at("OperationId").get<std::string>()):HcsNamespaceIdentity::NewKernelId();
        auto directory=operationRoot/std::wstring(winrt::to_hstring(operation));
        auto journalPath=directory/L"journal.json";auto target=directory/L"target.7b";auto storage=directory/L"Storage";
        Descriptor operationSecurity;auto operationAttributes=operationSecurity.Attributes();
        auto pipe=RuntimeControlPipe(store.Root.wstring());
        auto operationMutexName=L"Global\\NanaBox.Runtime.Clone."+pipe.substr(pipe.find_last_of(L'.')+1)+L"."+std::wstring(winrt::to_hstring(operation));
        winrt::handle operationMutex(::CreateMutexW(&operationAttributes,FALSE,operationMutexName.c_str()));
        winrt::check_pointer(operationMutex.get());
        auto wait=::WaitForSingleObject(operationMutex.get(),30000);
        if(wait!=WAIT_OBJECT_0&&wait!=WAIT_ABANDONED)winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
        auto releaseOperation=Mile::ScopeExitTaskHandler([&](){::ReleaseMutex(operationMutex.get());});
        Json envelope=Json::object();
        if(request.contains("OperationId"))
        {
            auto directoryGuard=RequireProtectedStorage(directory);
            envelope=Json::parse(RuntimeStorage::ReadProtectedText(journalPath,16*1024*1024));
            if(envelope.at("SourceId")!=id||envelope.at("TargetName")!=name||envelope.at("ExpectedRevision")!=request.at("ExpectedRevision"))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            auto targetId=CanonicalNativeCheckpointId(envelope.at("TargetId").get<std::string>());
            target=store.Root/(std::wstring(winrt::to_hstring(targetId))+L".7b");
        }
        // Recover a previously published admission before touching the source:
        // its owner may legitimately have restarted after publication.
        auto finishPublished=[&]()->Json
        {
            if(envelope.empty()||!envelope.contains("StorageJournal")||!envelope["StorageJournal"].contains("TargetConfiguration"))return nullptr;
            Json published;unsigned matches=0;
            store.Edit([&](Json& data){for(auto const& item:data.at("Machines"))if(item.at("SourcePath")==winrt::to_string(target.wstring())){published=item;++matches;}},false);
            if(!matches)return nullptr;if(matches!=1||published.at("Id")!=envelope.at("TargetId"))throw winrt::hresult_access_denied();
            if(envelope["StorageJournal"].value("Registered",false))
            {
                if(envelope["StorageJournal"].at("ManagedId")!=published.at("Id"))throw winrt::hresult_access_denied();
                return {{"Success",true},{"State","Registered"},{"OperationId",operation},{"Id",published.at("Id")},
                    {"TargetConfigurationPath",winrt::to_string(target.wstring())},{"TargetDiskRoot",winrt::to_string(storage.wstring())}};
            }
            auto expected=envelope["StorageJournal"]["TargetConfiguration"];
            auto publishedSnapshot=store.Root/(std::wstring(winrt::to_hstring(published.at("Id").get<std::string>()))+L".7b");
            if(published.at("SnapshotPath")!=winrt::to_string(publishedSnapshot.wstring())||
                Json::parse(RuntimeStorage::ReadProtectedText(target,16*1024*1024))!=expected||
                Json::parse(RuntimeStorage::ReadProtectedText(publishedSnapshot,16*1024*1024))!=expected)throw winrt::hresult_access_denied();
            CheckpointArtifactStore::Guard publication;
            auto config=DeserializeConfiguration(expected.dump());auto wd=directory.wstring();CheckpointArtifactRegistry registry;
            RequireCheckpointConfigurationPublication(target.wstring(),config,wd);
            CheckpointMaintenance::RequireFileAllowed(publishedSnapshot.wstring());
            registry.TransferCreationOperationOwner(operation,snapshot.wstring(),target.wstring(),wd);
            registry.EnrollConfiguration(target.wstring(),wd);
            RegisterCheckpointConfigurationImports(registry,target.wstring(),config,wd);
            RegisterCheckpointConfigurationExposures(registry,config,wd);
            registry.EnrollConfiguration(publishedSnapshot.wstring(),wd);
            registry.CompleteCreationOperation(operation);
            envelope["StorageJournal"]["Registered"]=true;envelope["StorageJournal"]["ManagedId"]=published.at("Id");envelope["StorageJournal"]["Phase"]="Registered";
            ::WriteAllTextToUtf8TextFile(journalPath.wstring(),envelope.dump(2));
            return {{"Success",true},{"State","Registered"},{"OperationId",operation},{"Id",published.at("Id")},
                {"TargetConfigurationPath",winrt::to_string(target.wstring())},{"TargetDiskRoot",winrt::to_string(storage.wstring())}};
        };
        if(!plan){auto recovered=finishPublished();if(!recovered.is_null())return recovered;}
        HcsStoppedOwnership sourceOwner(configuration);
        CheckpointArtifactStore::Guard publication;
        Json result;
        try
        {
        store.Edit([&](Json& data)
        {
            unsigned found=0;for(auto const& item:data.at("Machines"))if(item.at("Id")==profile.at("Id")){if(item!=profile)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));++found;}
            if(found!=1||profile.value("Phase",std::string())!="Stopped"||profile.value("ProcessId",0UL)||
                !profile.value("PendingAction",std::string()).empty()||PossibleOwnedWorker(profile)||OwnedByAnotherFrontend(profile))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Stop the registered source and finish every pending runtime action before cloning.");
            auto revision=CloneRevision(profile,snapshot);
            if(plan)
            {
                Json disks=Json::array();for(std::size_t index=0;index<configuration.ScsiDevices.size();++index)
                {
                    auto const& device=configuration.ScsiDevices[index];if(device.Path.empty())continue;
                    auto sourceDisk=ResolveCheckpointArtifactPath(device.Path,winrt::to_hstring(profile.at("WorkingDirectory").get<std::string>()).c_str());
                    if(device.Type==ScsiDeviceType::VirtualDisk)HcsClone::RequireIndependentCloneDisk(QueryCheckpointDisk(sourceDisk));
                    disks.push_back({{"DeviceIndex",index},{"Source",winrt::to_string(sourceDisk)},
                        {"Kind",device.Type==ScsiDeviceType::VirtualDisk?"VirtualDisk":"OpticalImage"}});
                }
                CreateProtectedDirectory(operationRoot);
                // Reopening the dialog must rediscover a pending operation,
                // including one whose execution response was lost entirely.
                for(auto const& candidate:Fs::directory_iterator(operationRoot))
                {
                    try
                    {
                        auto candidateId=CanonicalNativeCheckpointId(winrt::to_string(candidate.path().filename().wstring()));
                        auto candidateGuard=RequireProtectedStorage(candidate.path());
                        auto pending=Json::parse(RuntimeStorage::ReadProtectedText(candidate.path()/L"journal.json",16*1024*1024));
                        if(pending.value("Version",0)!=1||pending.at("SourceId")!=id||pending.at("TargetName")!=name||
                            pending.at("ExpectedRevision")!=revision||pending.value("StorageJournal",Json::object()).value("Registered",false))continue;
                        operation=candidateId;directory=candidate.path();journalPath=directory/L"journal.json";
                        auto targetId=CanonicalNativeCheckpointId(pending.at("TargetId").get<std::string>());
                        target=store.Root/(std::wstring(winrt::to_hstring(targetId))+L".7b");
                        storage=directory/L"Storage";envelope=std::move(pending);break;
                    }
                    catch(winrt::hresult_error const&){}
                    catch(Json::exception const&){}
                    catch(std::invalid_argument const&){}
                }
                if(envelope.empty())
                {
                    // Reserve only broker metadata. Copying begins only after
                    // the separately confirmed execution request.
                    Descriptor security;auto attributes=security.Attributes();
                    winrt::check_bool(::CreateDirectoryW(directory.c_str(),&attributes));
                    CreateProtectedDirectory(storage);
                    envelope={{"Version",1},{"SourceId",id},{"TargetName",name},{"TargetId",HcsNamespaceIdentity::NewKernelId()},{"ExpectedRevision",revision}};
                    target=store.Root/(std::wstring(winrt::to_hstring(envelope.at("TargetId").get<std::string>()))+L".7b");
                    WriteCloneFileNew(journalPath,envelope.dump(2));
                }
                result={{"Success",true},{"State","Planned"},{"SourceId",id},{"SourceName",configuration.Name},
                    {"SourceConfigurationPath",winrt::to_string(snapshot.wstring())},{"TargetName",name},{"ExpectedRevision",revision},
                    {"OperationId",operation},{"TargetConfigurationPath",winrt::to_string(target.wstring())},{"TargetDiskRoot",winrt::to_string(storage.wstring())},
                    {"Disks",disks},{"SpaceStatus","CheckedAtExecution"},{"RequiresConfirmation",true},
                    {"Warnings",Json::array({"Independent disk/configuration clone only; execution state and video memory are not copied.",
                        "Host GPU, network, read-only shares, and boot admission are checked separately; guest operating-system identity may require preparation."})}};return;
            }
            if(request.at("ExpectedRevision")!=revision)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"Refresh the stopped clone plan before creating storage.");
            if(envelope.empty())throw winrt::hresult_access_denied(L"The protected clone plan is missing.");
            auto directoryGuard=RequireProtectedStorage(directory);auto storageGuard=RequireProtectedStorage(storage);
            HcsClone::StorageRequest work;work.SourceConfigurationPath=snapshot.wstring();
            work.SourceWorkingDirectory=winrt::to_hstring(profile.at("WorkingDirectory").get<std::string>()).c_str();
            work.TargetConfigurationPath=target.wstring();work.StorageDirectory=storage.wstring();work.JournalPath=journalPath.wstring();
            work.TargetName=name;work.OperationId=operation;work.ResumeJournal=envelope.value("StorageJournal",Json::object());
            auto persist=[&](Json const& journal){envelope["StorageJournal"]=journal;::WriteAllTextToUtf8TextFile(journalPath.wstring(),envelope.dump(2));};
            HcsClone::StorageResult copied;
            try{copied=HcsClone::ExecuteStoppedCloneStorage(work,persist);}
            catch(winrt::hresult_error const& error)
            {
                // The durable journal and every acknowledged/partial output
                // remain available to this exact broker operation for recovery.
                result={{"Success",false},{"State",envelope.value("StorageJournal",Json::object()).value("Phase",std::string("RetainedFailure"))},
                    {"OperationId",operation},{"Error",static_cast<std::int32_t>(error.code())},{"Message",winrt::to_string(error.message())},
                    {"TargetConfigurationPath",winrt::to_string(target.wstring())},{"TargetDiskRoot",winrt::to_string(storage.wstring())}};return;
            }
            result={{"Success",true},{"State",copied.Journal.value("Phase",std::string())},{"OperationId",operation},
                {"TargetConfigurationPath",winrt::to_string(target.wstring())},{"TargetDiskRoot",winrt::to_string(storage.wstring())}};
            if(!copied.Ready)return;
            auto wd=directory.wstring();
            RequireCheckpointConfigurationPublication(target.wstring(),copied.Configuration,wd);
            auto content=SerializeConfiguration(copied.Configuration);
            auto ensure=[&](Fs::path const& path){CheckpointMaintenance::RequireFileAllowed(path.wstring());if(Fs::exists(path)){if(Json::parse(RuntimeStorage::ReadProtectedText(path,16*1024*1024))!=Json::parse(content))throw winrt::hresult_access_denied();}else WriteCloneFileNew(path,content);};
            ensure(target);
            CheckpointArtifactRegistry registry;
            // Clone source and runtime configuration intentionally share this
            // final protected path. A stale second enrolled source would keep
            // retired disks referenced after the runtime changes its tree.
            registry.TransferCreationOperationOwner(operation,snapshot.wstring(),target.wstring(),wd);
            registry.EnrollConfiguration(target.wstring(),wd);
            RegisterCheckpointConfigurationImports(registry,target.wstring(),copied.Configuration,wd);
            RegisterCheckpointConfigurationExposures(registry,copied.Configuration,wd);
            auto targetId=envelope.at("TargetId").get<std::string>();auto targetSnapshot=store.Root/(std::wstring(winrt::to_hstring(targetId))+L".7b");
            for(auto const& entry:data.at("Machines"))
            {auto registered=DeserializeConfiguration(RuntimeStorage::ReadProtectedText(winrt::to_hstring(entry.at("SnapshotPath").get<std::string>()).c_str(),16*1024*1024));
                if(RuntimeVmMutexName(registered.HcsIdentity.KernelName(registered.Name))==RuntimeVmMutexName(copied.Configuration.HcsIdentity.KernelName(copied.Configuration.Name)))throw winrt::hresult_invalid_argument(L"The clone identity is already registered.");}
            ensure(targetSnapshot);registry.EnrollConfiguration(targetSnapshot.wstring(),wd);
            data["Machines"].push_back({{"Id",targetId},{"Name",name},{"SourcePath",winrt::to_string(target.wstring())},
                {"SnapshotPath",winrt::to_string(targetSnapshot.wstring())},{"WorkingDirectory",winrt::to_string(wd)},
                {"Policy",NormalizePolicy(Json::object())},{"PendingAction",""},{"RequestSequence",0},{"WasRunning",false},{"Phase","Stopped"},{"ProcessId",0}});
        },false);
        if(!plan&&result.value("State",std::string())=="AwaitingAdmission")return finishPublished();
        return result;
        }
        catch(winrt::hresult_error const& error)
        {
            if(plan||envelope.empty())throw;
            // Publication can cross the artifact ledger, target configuration,
            // runtime catalog, and completion marker. Keep the prepared storage
            // journal intact so the next request can finish either side safely.
            envelope["AdmissionError"]=static_cast<std::int32_t>(error.code());
            envelope["AdmissionErrorMessage"]=winrt::to_string(error.message());
            ::WriteAllTextToUtf8TextFile(journalPath.wstring(),envelope.dump(2));
            return {{"Success",false},{"State","AwaitingRecovery"},{"OperationId",operation},
                {"Error",static_cast<std::int32_t>(error.code())},{"Message",winrt::to_string(error.message())},
                {"TargetConfigurationPath",winrt::to_string(target.wstring())},{"TargetDiskRoot",winrt::to_string(storage.wstring())}};
        }
    }
}
