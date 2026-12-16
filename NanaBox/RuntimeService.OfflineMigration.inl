// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// Included inside RuntimeService's anonymous namespace after Catalog and
// stopped clone broker declarations. Never constructs a target or connection.
    Json ExecuteOfflineMigrationPreflight(Catalog const& store,Json const& request)
    {
        using namespace NanaBox;
        namespace Migration=NanaBox::HcsMigration;
        namespace Offline=Migration::OfflineSource;
        static_assert(Offline::DefaultStageSymbolicController==DefaultScsiControllerId);
        for(auto const& [key,value]:request.items())
            if(key!="Action"&&key!="Root"&&key!="ServiceName"&&key!="Id"&&key!="TargetId")
                throw winrt::hresult_invalid_argument(L"Unexpected offline migration preflight argument.");
        auto registration=OpenService(store,SERVICE_QUERY_CONFIG|SERVICE_QUERY_STATUS);
        auto id=CanonicalNativeCheckpointId(request.at("Id").get<std::string>());
        auto target=CanonicalNativeCheckpointId(request.at("TargetId").get<std::string>());
        auto current=[&]() {
            Json row;unsigned count=0;
            store.Edit([&](Json& catalog) {
                for(auto const& machine:catalog.at("Machines"))
                    if(CanonicalNativeCheckpointId(machine.at("Id").get<std::string>())==id){row=machine;++count;}
            },false);
            if(count!=1||row.value("Phase",std::string())!="Stopped"||row.value("ProcessId",0UL)||
                !row.value("PendingAction",std::string()).empty()||row.contains("WcowOwnerSid")||
                row.value("RuntimeRole",std::string())=="WcowUtilityVm"||PossibleOwnedWorker(row)||OwnedByAnotherFrontend(row))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Select one stopped registered VM whose runtime and owner have released it.");
            return row;
        };
        auto row=current();
        auto snapshot=store.Root/(std::wstring(winrt::to_hstring(row.at("Id").get<std::string>()))+L".7b");
        if(row.at("SnapshotPath")!=winrt::to_string(snapshot.wstring()))throw winrt::hresult_access_denied();
        auto trusted=RequireProtectedStorage(snapshot);
        auto sourceContent=RuntimeStorage::ReadProtectedText(snapshot,16*1024*1024);
        auto config=DeserializeConfiguration(sourceContent);
        if(row.at("Name")!=config.Name||!config.HcsIdentity.HasKernelId()||
            config.HcsIdentity.NamespaceId.empty())throw winrt::hresult_access_denied();
        if(config.Gpu.AssignmentMode!=GpuAssignmentMode::Disabled||!config.VirtualPci.Devices.empty()||
            !config.NetworkAdapters.empty()||config.MirroredNetworking||!config.Plan9Shares.empty()||
            !config.VirtualSmbShares.empty()||config.ComPorts.UefiConsole!=UefiConsoleMode::Disabled||
            !config.ComPorts.ComPort1.empty()||!config.ComPorts.ComPort2.empty()||
            !config.AdditionalHcsSettings.empty()||config.GuestFilesystemAccess.Enabled||
            config.VirtualPMem.Configured||!config.SaveStateFile.empty())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"Selected configuration has dependencies outside the offline source storage preflight.");
        auto const& identity=config.HcsIdentity;
        auto kernel=CanonicalNativeCheckpointId(identity.KernelName(config.Name));
        auto nameSpace=CanonicalNativeCheckpointId(identity.NamespaceId);
        auto working=winrt::to_hstring(row.at("WorkingDirectory").get<std::string>());
        if(!Fs::path(working.c_str()).is_absolute())throw winrt::hresult_access_denied();
        HcsStoppedOwnership owner(config);
        auto fences=[&] {
            Migration::RequireSourceStartAdmission(nameSpace,kernel);
            if(!NativeCheckpointCoordinator(snapshot.wstring()).List().at("PendingOperation").is_null())
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Resolve the selected source's pending checkpoint before offline preflight.");
        };
        fences();
        auto snapshotCanonical=CheckpointArtifacts::Canonical(winrt::to_string(snapshot.wstring()));
        auto enrollment=Migration::PeerEnrollment::Load(target,true);
        auto const& binding=enrollment.Binding();
        if(enrollment.Role()!="Source"||enrollment.ConfigurationPath()!=Fs::path(snapshotCanonical)||
            binding.TargetId!=target||binding.SourceNamespaceId!=nameSpace||binding.SourceKernelId!=kernel)
            throw winrt::hresult_access_denied(L"The protected source enrollment is not for this exact stopped registration.");
        // This is an enrollment's historical runtime ID, not a current-epoch
        // source proof. The stage expectation labels it historical and never certifies a cut.
        Migration::StorageGroup::Owner enrolledScope{binding.SourceRuntimeId,nameSpace,kernel};
        Migration::StorageGroup::LocalProbe probe(true);
        auto plan=probe.Read(std::move(enrolledScope),config,snapshot.wstring(),sourceContent,working.c_str());
        Json enrolled=Json::array();
        for(auto const& item:enrollment.DiskBindings())
            enrolled.push_back({{"Path",winrt::to_string(CheckpointArtifacts::Canonical(item.at("Path").get<std::string>()))},
                {"BackingIdentity",item.at("BackingIdentity")}});
        Offline::RequireExactEnrolledFiles(plan,enrolled);
        auto fresh=Migration::PeerEnrollment::Load(target,true);
        if(fresh.Binding().Describe()!=binding.Describe()||fresh.Role()!=enrollment.Role()||
            fresh.ConfigurationPath()!=enrollment.ConfigurationPath()||fresh.DiskBindings()!=enrollment.DiskBindings()||
            fresh.LocalCertificateSha256()!=enrollment.LocalCertificateSha256()||
            fresh.RemoteCertificateSha256()!=enrollment.RemoteCertificateSha256()||current()!=row||
            RuntimeStorage::ReadProtectedText(snapshot,16*1024*1024)!=sourceContent)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"Source or protected peer enrollment changed during preflight.");
        fences();
        owner.VerifyAbsent();
        probe.VerifyOfflinePins();
        auto report=Offline::Observation(plan,{binding.SessionId,binding.TargetNamespaceId,binding.TargetKernelId});
        report["Success"]=true;report["Id"]=id;report["TargetId"]=target;
        return report;
    }
