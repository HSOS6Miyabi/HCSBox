#include "../GuestTool/GuestPackageUploadStatus.h"
#include "../NanaBox/GuestSetupPlan.h"

int main()
{
    using namespace NanaBox;
    struct Upload {int Deadline;};
    Upload upload{100};
    if(GuestPackageUploadActive(static_cast<Upload*>(nullptr),99))return 1;
    if(!GuestPackageUploadActive(&upload,99)||GuestPackageUploadActive(&upload,100)||
        GuestPackageUploadActive(&upload,101)||upload.Deadline!=100)return 2;
    nlohmann::json status{{"Installed",true},{"CanManage",false},{"LastResult",""},
        {"Platform","windows-x64"},{"CannotManageReason","Busy"}};
    if(PlanGuestSetup("windows-x64",&status).Action!=GuestSetupAction::Pending)return 3;
    status["MaintenanceUploadActive"]=true;
    if(PlanGuestSetup("windows-x64",&status).Action!=GuestSetupAction::Pending)return 4;
    status.erase("MaintenanceUploadActive");status["CannotManageReason"]="";status["LastResult"]="Pending";
    if(PlanGuestSetup("windows-x64",&status).Action!=GuestSetupAction::Pending)return 5;
}
