#include "pch.h"
#include "CheckpointArtifactIdentity.h"
#include <iostream>

namespace
{
    int Checks=0,Failures=0;
    void Check(bool value,char const* label){++Checks;if(!value){++Failures;std::cerr<<"FAIL: "<<label<<"\n";}}
    bool Rejects(std::string const& path)
    {try{(void)NanaBox::CheckpointArtifacts::ValidateVolumePath(path);return false;}catch(...){return true;}}
}
int main()
{
    using NanaBox::CheckpointArtifacts::ValidateVolumePath;
    constexpr char valid[]="\\\\?\\Volume{11111111-1111-4111-8111-111111111111}\\NanaBox\\artifact.vhdx";
    Check(ValidateVolumePath(valid).size()==sizeof(valid)-1,"valid volume-GUID absolute path passes pure validation");
    Check(Rejects("C:\\NanaBox\\artifact.vhdx"),"drive-letter path is rejected");
    Check(Rejects("\\\\?\\Volume{11111111-1111-4111-8111-111111111111}\\NanaBox\\..\\artifact.vhdx"),
        "parent traversal path is rejected");
    Check(Rejects("\\\\?\\Volume{11111111-1111-4111-8111-111111111111}\\NanaBox:stream"),
        "alternate stream colon is rejected");
    Check(Rejects("\\\\?\\Volume{not-a-guid}\\artifact.vhdx"),"malformed volume GUID is rejected");
    Check(Rejects("\\\\?\\Volume{11111111-1111-4111-8111-111111111111}"),"volume root without a child path is rejected");
    std::cout<<"Production checkpoint artifact path helper: "<<Checks<<" checks, "<<Failures<<" failures\n";
    return Failures?1:0;
}
