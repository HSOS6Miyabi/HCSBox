#include "../NanaBox/HcsContainerCredentialGuard.h"
#include <cassert>

using namespace NanaBox::ContainerCCG;
struct Mock : Effects
{
    Catalog saved;
    bool added=false, mismatch=false;
    Catalog ReadLocked() override {return saved;}
    void SaveLocked(Catalog const& c) override {saved=c;}
    std::string AuthenticatedOwnerSid() override {return "test-owner";}
    std::string NewEpoch() override {return "test-epoch";}
    Support Capability() const override {return Support::Available;}
    std::vector<Instance> QueryPrivate() override
    {
        std::vector<Instance> result;
        if(added)result.push_back({"test-id","fake-endpoint",Transport::Lrpc,Secret("fake-cookie"),
            Secret(mismatch ? "{\"fixture\":2}" : "{\"fixture\":1}"),{}});
        return result;
    }
    std::uint32_t ModifyPrivate(Json const&) override {added=true;return 0;}
    void FenceRemovalConsumersLocked(Record const&) override {}
};
int main()
{
    for(bool mismatch:{false,true})
    {
        Mock mock; mock.mismatch=mismatch;
        AddInput add{"test-id",Transport::Lrpc,Secret("{\"fixture\":1}")};
        auto result=ExecuteWithEffects(mock,{Action::Add,0,"test-id",{}},&add);
        assert(result.Rows.size()==1);
        assert(mock.saved.Records.front().State==(mismatch?Phase::Uncertain:Phase::Active));
        assert(result.Notice.find("fixture")==std::string::npos);
        assert(result.Notice.empty()!=mismatch);
    }
}
