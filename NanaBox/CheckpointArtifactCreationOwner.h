// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointArtifactGraph.h"

namespace NanaBox
{
// Pending acknowledged outputs are recovery evidence in their own right.
// Pin exactly the receipt's artifact, rather than every artifact owned by a VM.
inline std::set<std::string> CheckpointCreationIntentReferences(nlohmann::json const& ledger)
{
    std::set<std::string> result;
    for(auto const& intent:ledger.at("CreationIntents"))
    {
        if(intent.at("State")=="Closed")continue;
        if(!intent.contains("ArtifactId"))
        {
            if(intent.at("State")!="Creating"&&intent.at("State")!="UnknownPartialRetained")
                throw winrt::hresult_access_denied(L"An acknowledged creation receipt is missing its output identity.");
            for(auto const& value:intent.at("SourceReferences"))
            {auto identity=value.get<std::string>();ValidateCheckpointArtifactIdentity(identity);result.emplace(std::move(identity));}
            continue;
        }
        if(intent.at("State")!="Acknowledged"&&intent.at("State")!="AcknowledgedRetained")
            throw winrt::hresult_access_denied(L"A creation receipt has an inconsistent acknowledgement state.");
        nlohmann::json const* artifact=nullptr;
        for(auto const& item:ledger.at("Artifacts"))if(item.at("Id")==intent.at("ArtifactId"))
        {if(artifact)throw winrt::hresult_access_denied();artifact=&item;}
        if(!artifact||artifact->at("State")=="Deleted"||artifact->at("Origin")!="AcknowledgedCreation"||
            !artifact->at("CreationFlushed").get<bool>()||artifact->at("CreationOperation")!=intent.at("Operation")||
            artifact->at("Path")!=intent.at("Target")||artifact->at("OwnerConfiguration")!=intent.at("Configuration"))
            throw winrt::hresult_access_denied(L"A pending creation receipt has no unique acknowledged output.");
        auto identity=artifact->at("BackingIdentity").get<std::string>();ValidateCheckpointArtifactIdentity(identity);
        result.emplace(std::move(identity));
    }
    return result;
}

inline nlohmann::json PlanCheckpointCreationOperationCompletion(nlohmann::json const& ledger,std::string const& operation)
{
    auto next=ledger;
    for(auto& intent:next.at("CreationIntents"))if(intent.at("Operation")==operation)
    {
        if(intent.at("State")=="Creating")
        {intent["State"]="UnknownPartialRetained";continue;}
        bool clone=intent.value("RetainUnpublishedOutput",false);
        if(!clone)
        {if(intent.at("State")=="Acknowledged")intent["State"]="Closed";continue;}
        if(intent.at("State")!="Acknowledged"&&intent.at("State")!="AcknowledgedRetained"&&intent.at("State")!="Closed")continue;
        bool published=false;
        if(intent.contains("ClonePublicationOwner"))
        {
            std::size_t matches=0;
            for(auto const& artifact:next.at("Artifacts"))if(artifact.at("Id")==intent.at("ArtifactId"))
            {
                ++matches;
                published=artifact.at("State")!="Deleted"&&artifact.at("Origin")=="AcknowledgedCreation"&&
                    artifact.at("CreationFlushed").get<bool>()&&artifact.at("CreationOperation")==operation&&
                    artifact.at("Path")==intent.at("Target")&&artifact.at("OwnerConfiguration")==intent.at("Configuration")&&
                    intent.at("ClonePublicationOwner")==intent.at("Configuration");
            }
            if(matches!=1||!published)throw winrt::hresult_access_denied(L"Clone completion has inconsistent publication evidence.");
        }
        if(published)
        {intent["State"]="Closed";intent.erase("RetentionReason");}
        else
        {intent["State"]="AcknowledgedRetained";intent["RetentionReason"]="UnpublishedCloneOutputRequiresExplicitRecovery";}
    }
    return next;
}

// Pure ledger planner used by the native registry after it pins and verifies
// every referenced file. Only creation receipts from this exact operation can
// change owner. Unreferenced acknowledged/partial outputs remain retained.
inline nlohmann::json PlanCheckpointCreationOwnerTransfer(nlohmann::json const& ledger,
    std::string const& operation,std::string const& expectedOwner,std::string const& newOwner,
    std::map<std::string,std::string> const& referencedFiles)
{
    auto next=ledger;
    for(auto const& [identity,path]:referencedFiles)
    {
        nlohmann::json* artifact=nullptr;
        for(auto& item:next.at("Artifacts"))if(item.at("BackingIdentity")==identity&&item.at("State")!="Deleted")
        {
            if(artifact)throw winrt::hresult_access_denied(L"A clone backing identity has multiple creation records.");
            artifact=&item;
        }
        if(!artifact||artifact->at("Path")!=path||artifact->at("CreationOperation")!=operation||
            artifact->at("Origin")!="AcknowledgedCreation"||artifact->at("Exposure")!="ClosedManaged"||
            artifact->at("State")!="Live"||!artifact->at("CreationFlushed").get<bool>()||
            (artifact->at("OwnerConfiguration")!=expectedOwner&&artifact->at("OwnerConfiguration")!=newOwner))
            throw winrt::hresult_access_denied(L"Only this operation's closed native clone outputs can change owner.");
        nlohmann::json* intent=nullptr;
        for(auto& item:next.at("CreationIntents"))if(item.at("Id")==artifact->at("Id"))
        {if(intent)throw winrt::hresult_access_denied();intent=&item;}
        if(!intent||intent->at("ArtifactId")!=artifact->at("Id")||intent->at("Target")!=path||
            intent->at("Operation")!=operation||(intent->at("State")!="Acknowledged"&&intent->at("State")!="Closed")||
            (intent->at("Configuration")!=expectedOwner&&intent->at("Configuration")!=newOwner))
            throw winrt::hresult_access_denied(L"A clone owner transfer requires its acknowledged native creation receipt.");
        (*artifact)["OwnerConfiguration"]=newOwner;(*intent)["Configuration"]=newOwner;
        // Native registry verified the protected final configuration's actual
        // file identities before invoking this planner. This is publication
        // evidence, never a field accepted from a management request.
        (*intent)["ClonePublicationOwner"]=newOwner;
    }
    return next;
}
}
