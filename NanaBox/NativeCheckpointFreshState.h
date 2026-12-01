// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointArtifactNative.h"

namespace NanaBox
{
    // Retain the system DLL and resolve the real native creator before writing
    // a creation intent. Empty files made with CreateFile are not HCS state.
    class NativeCheckpointFreshState
    {
        using Create=HRESULT(WINAPI*)(PCWSTR);
        HMODULE Library=nullptr;
        Create Guest=nullptr,Runtime=nullptr;
    public:
        NativeCheckpointFreshState(bool guest,bool runtime)
        {
            if(!guest&&!runtime)return;
            Library=::LoadLibraryExW(L"computecore.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
            if(!Library)winrt::throw_last_error();
            Guest=reinterpret_cast<Create>(::GetProcAddress(Library,"HcsCreateEmptyGuestStateFile"));
            Runtime=reinterpret_cast<Create>(::GetProcAddress(Library,"HcsCreateEmptyRuntimeStateFile"));
            if((guest&&!Guest)||(runtime&&!Runtime))
            {
                ::FreeLibrary(Library);Library=nullptr;
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND),
                    L"This Windows build cannot create the fresh HCS guest/runtime state required for this checkpoint restore.");
            }
        }
        ~NativeCheckpointFreshState(){if(Library)::FreeLibrary(Library);}
        NativeCheckpointFreshState(NativeCheckpointFreshState const&)=delete;
        NativeCheckpointFreshState& operator=(NativeCheckpointFreshState const&)=delete;

        std::string CreateArtifact(std::wstring const& configuration,std::string const& operation,
            std::wstring const& storageRoot,std::wstring const& destination,CheckpointArtifactKind kind)const
        {
            auto create=kind==CheckpointArtifactKind::GuestState?Guest:
                kind==CheckpointArtifactKind::RuntimeState?Runtime:nullptr;
            if(!create)throw winrt::hresult_invalid_argument(L"No native creator is available for this checkpoint state kind.");
            CheckpointArtifactRegistry registry;
            auto intent=registry.BeginCreation(configuration,operation,storageRoot,destination,kind);
            winrt::check_hresult(create(destination.c_str()));
            (void)AcknowledgeNativeCheckpointFile(registry,intent,destination);
            return winrt::to_string(destination);
        }
    };
}
