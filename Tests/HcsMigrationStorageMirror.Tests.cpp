#include <winrt/base.h>
#include "HcsMigrationStorageMirror.h"
#include <algorithm>
#include <deque>
#include <iostream>

using namespace NanaBox::HcsMigration::StorageMirror;
namespace
{
    using NanaBox::HcsMigration::Json;
    constexpr char SessionId[]="aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";
    constexpr char RuntimeId[]="bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb";
    constexpr char OperationId[]="cccccccc-cccc-4ccc-8ccc-cccccccccccc";
    struct State
    {
        std::string identity="source-identity";
        std::deque<Progress> polls;
        Progress fallback{ERROR_IO_PENDING,10,20};
        DWORD start=ERROR_IO_PENDING,cancel=ERROR_SUCCESS,breakResult=ERROR_SUCCESS;
        int admits=0,starts=0,cancels=0,breaks=0,pollCount=0,evidenceCount=0;
        bool throwStart=false,throwPoll=false;
        std::vector<std::string> events;
    };
    int checks=0,failures=0;
    void Check(bool value,char const* label){++checks;if(!value){++failures;std::cerr<<"FAIL: "<<label<<'\n';}}
    template<class F> bool Rejects(F&& f){try{f();return false;}catch(...){return true;}}
    class FakeOperation final:public Operation
    {
        std::shared_ptr<State> s;
    public:
        explicit FakeOperation(std::shared_ptr<State> value):s(std::move(value)){}
        std::string SourceIdentity()override{s->events.push_back("SourceIdentity");return s->identity;}
        Json Evidence()override{++s->evidenceCount;s->events.push_back("Evidence");return {{"Fake",true}};}
        DWORD Start()override{++s->starts;s->events.push_back("Start");if(s->throwStart)throw winrt::hresult_error(E_FAIL);return s->start;}
        Progress Poll()override{++s->pollCount;s->events.push_back("Poll");if(s->throwPoll)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_IO_INCOMPLETE));if(s->polls.empty())return s->fallback;auto p=s->polls.front();s->polls.pop_front();return p;}
        DWORD Cancel()override{++s->cancels;s->events.push_back("Cancel");return s->cancel;}
        DWORD Break()override{++s->breaks;s->events.push_back("Break");return s->breakResult;}
    };
    class FakeBackend final:public Backend
    {
        std::shared_ptr<State> s;
    public:
        explicit FakeBackend(std::shared_ptr<State> value):s(std::move(value)){}
        std::unique_ptr<Operation> Admit(Binding const&)override{++s->admits;s->events.push_back("Admit");return std::make_unique<FakeOperation>(s);}
    };
    Binding MakeBinding(){return {SessionId,RuntimeId,OperationId,"source-identity",L"C:\\fixture\\source.vhdx",L"C:\\fixture\\target"};}
    Request Req(Action a,std::string phase,std::uint64_t revision){return {a,SessionId,RuntimeId,OperationId,std::move(phase),revision,true};}
    struct Fixture
    {
        std::shared_ptr<State> state=std::make_shared<State>();
        std::shared_ptr<FakeBackend> backend=std::make_shared<FakeBackend>(state);
        std::vector<Json> journal;
        bool denyOwner=false;
        int failPersistAt=0;
        std::unique_ptr<Session> session;
        Fixture(){session=std::make_unique<Session>(MakeBinding(),backend,[this](Binding const&){state->events.push_back("Owner");if(denyOwner)throw winrt::hresult_access_denied();},[this](Json const& j){state->events.push_back("Persist:"+j.at("Phase").get<std::string>());if(failPersistAt&&static_cast<int>(journal.size()+1)==failPersistAt)throw winrt::hresult_error(E_FAIL);journal.push_back(j);});}
        Json Admit(){return session->Execute(Req(Action::Admit,"New",0));}
        Json Start(){return session->Execute(Req(Action::Start,"Admitted",2));}
    };
    void TestGuardsAndJournalOrdering()
    {
        Fixture f;
        auto bad=Req(Action::Admit,"New",0);bad.Confirmed=false;
        Check(Rejects([&]{f.session->Execute(bad);})&&f.state->admits==0,"confirmation enforced before backend");
        f.denyOwner=true;
        Check(Rejects([&]{f.Admit();})&&f.state->admits==0&&f.journal.empty(),"owner verification precedes durable mutation and backend");
        f.denyOwner=false;f.Admit();
        Check(f.journal.size()==2&&f.journal[0].at("Phase")=="AdmissionIntent"&&f.journal[1].at("Phase")=="Admitted","admission intent is journaled before backend result");
        auto stale=Req(Action::Start,"Admitted",1);
        Check(Rejects([&]{f.session->Execute(stale);})&&f.state->starts==0,"stale revision rejected without native submission");
        f.Start();
        Check(f.state->events.end()!=std::find(f.state->events.begin(),f.state->events.end(),"Persist:StartIntent")&&
            std::find(f.state->events.begin(),f.state->events.end(),"Persist:StartIntent")<std::find(f.state->events.begin(),f.state->events.end(),"Start"),"start intent is persisted before single native submission");
        Check(f.state->starts==1,"start submitted exactly once");
        Check(Rejects([&]{f.session->Execute(Req(Action::Start,"Mirroring",4));})&&f.state->starts==1,"duplicate start is rejected");
    }
    void TestSynchronizedStillPendingAndBreak()
    {
        Fixture f;f.Admit();f.Start();f.state->polls.push_back({ERROR_IO_PENDING,50,50});
        auto observed=f.session->Inspect();
        Check(observed.at("Phase")=="Synchronized"&&observed.at("NativeInFlight")==true,"full byte count with IO_PENDING remains native in flight");
        f.state->polls.push_back({ERROR_IO_PENDING,50,50});
        auto broken=f.session->Execute(Req(Action::Break,"Synchronized",5));
        Check(broken.at("Phase")=="Breaking"&&f.state->breaks==1,"break requires fresh fully mirrored pending observation");
        auto events=f.state->events;
        Check(std::find(events.begin(),events.end(),"Persist:BreakIntent")<std::find(events.begin(),events.end(),"Break"),"break intent persisted before native break");
        f.state->polls.push_back({ERROR_SUCCESS,50,50});
        auto terminal=f.session->Inspect();
        Check(terminal.at("Phase")=="Broken"&&terminal.at("NativeInFlight")==false,"only terminal native status settles break");
        Fixture rejected;rejected.Admit();rejected.Start();rejected.state->polls.push_back({ERROR_IO_PENDING,4,5});rejected.session->Inspect();
        rejected.state->polls.push_back({ERROR_IO_PENDING,4,5});
        Check(Rejects([&]{rejected.session->Execute(Req(Action::Break,"Mirroring",4));})&&rejected.state->breaks==0,"incomplete mirror cannot break");
    }
    void TestCancelRacesAndPollException()
    {
        Fixture f;f.Admit();f.Start();f.state->cancel=ERROR_NOT_FOUND;
        std::cerr<<"cancel-notfound\n";
        Check(Rejects([&]{f.session->Execute(Req(Action::Cancel,"Mirroring",4));})&&f.state->cancels==1,"cancel not-found is surfaced");
        auto u=f.session->Inspect();
        Check(u.at("Phase")=="Uncertain"&&u.at("NativeInFlight")==true,"cancel not-found retains pollable operation");
        f.state->polls.push_back({ERROR_IO_PENDING,10,20});u=f.session->Inspect();
        Check(u.at("NativeInFlight")==true,"pending poll does not settle cancel race");
        f.state->polls.push_back({ERROR_OPERATION_ABORTED,10,20});u=f.session->Inspect();
        Check(u.at("Phase")=="Cancelled"&&u.at("NativeInFlight")==false,"abort terminal status proves cancellation settlement");
        std::cerr<<"poll-exception\n";
        Fixture e;e.Admit();e.Start();e.state->throwPoll=true;
        auto threw=Rejects([&]{e.session->Inspect();});e.state->throwPoll=false;
        Check(threw&&e.session->Inspect().at("NativeInFlight")==true,"poll exception retains in-flight resources");
        std::cerr<<"cancel-success\n";
        Fixture success;success.Admit();success.Start();success.state->cancel=ERROR_SUCCESS;
        success.session->Execute(Req(Action::Cancel,"Mirroring",4));
        success.state->polls.push_back({ERROR_SUCCESS,20,20});u=success.session->Inspect();
        Check(u.at("Phase")=="UncertainOutcome"&&u.at("NativeInFlight")==false,"cancel race to normal completion remains outcome-uncertain");
    }
    void TestUncertainJournalAndIdentity()
    {
        Fixture before;before.Admit();before.failPersistAt=3;
        Check(Rejects([&]{before.Start();})&&before.state->starts==0,"failed start-intent flush prevents API call");
        auto count=before.state->pollCount;auto value=before.session->Inspect();
        Check(value.at("JournalUncertain")==true&&before.state->pollCount==count,"pre-submit journal uncertainty does not poll or submit native work");
        Check(Rejects([&]{before.session->Execute(Req(Action::Start,"StartIntent",3));})&&before.state->starts==0,"uncertain journal blocks retry");
        Fixture after;after.Admit();after.failPersistAt=4;
        Check(Rejects([&]{after.Start();})&&after.state->starts==1,"failed result flush does not resubmit start");
        auto obs=after.session->Inspect();
        Check(obs.at("JournalUncertain")==true&&obs.contains("NativeObservation"),"uncertain journal exposes separate non-durable observation");
        Fixture changed;changed.Admit();changed.state->identity="replaced";
        Check(Rejects([&]{changed.Start();})&&changed.state->starts==0,"source identity change prevents start");
    }
}
int main()
{
    std::cerr<<"guards\n";TestGuardsAndJournalOrdering();std::cerr<<"break\n";TestSynchronizedStillPendingAndBreak();std::cerr<<"cancel\n";TestCancelRacesAndPollException();std::cerr<<"uncertain\n";TestUncertainJournalAndIdentity();
    std::cout<<checks<<" checks, "<<failures<<" failures\n";return failures?1:0;
}
