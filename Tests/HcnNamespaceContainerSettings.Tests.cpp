#include <iostream>
#include <stdexcept>
#include <string>
#include "HcnNamespaceContainerSettings.h"
using namespace NanaBox::HcnNamespaceContainers;
using Json=nlohmann::json;
int checks=0;
void Check(bool v,char const* name){++checks;if(!v)throw std::runtime_error(name);}
template<class F> void Reject(F&& f,char const* name){++checks;try{f();}catch(std::exception const&){return;}throw std::runtime_error(name);}
const std::string id="11111111-1111-4111-8111-111111111111";
const std::string epoch="22222222-2222-4222-8222-222222222222";
const std::string kernel="33333333-3333-4333-8333-333333333333";
const std::string runtime="44444444-4444-4444-8444-444444444444";
const std::string hcsns="55555555-5555-4555-8555-555555555555";
const std::string hcnns="66666666-6666-4666-8666-666666666666";
const std::string caller="S-1-5-21-1000";
Json Item(){return {{"Id",id},{"OwnerSid",caller},{"Epoch",epoch},{"KernelId",kernel},{"RuntimeId",runtime},{"Phase","Running"},{"Configuration",{{"NamespaceId",hcsns}}}};}
Json Obs(){return {{"SystemType","Container"},{"Owner","NanaBox.Container."+id+"."+epoch},{"RuntimeId",runtime},{"ObservedHcsNamespaceId",hcsns},{"Id",kernel},{"State","Running"}};}
Json Ns(Json members=Json::array()){return {{"ID",hcnns},{"Type","Host"},{"Resources",std::move(members)}};}
Json Membership(std::string const& value){return {{"Type","Container"},{"Data",{{"ID",value}}}};}
Json Receipt(Json const& item=Item(),Json const& obs=Obs(),Json const& before=Ns(),Json const& after=Ns(Json::array({Membership(kernel)}))){return CreationReceipt(item,obs,before,after,hcnns);}
Json Request(std::string action,Json const& ns=Ns(),Json const& item=Item(),std::uint64_t rev=7){return {{"Action",action},{"NamespaceId",hcnns},{"ExpectedNamespaceProperties",ns},{"ExpectedCatalogRevision",rev},{"Selection",Selection(item)}};}
Json Row(Json const& rec=Receipt()){return {{"Phase","Bound"},{"Id",id},{"Epoch",epoch},{"KernelId",kernel},{"RuntimeId",runtime},{"OwnerSid",caller},{"HcsNamespaceId",hcsns},{"NamespaceId",hcnns},{"ContainerId",kernel},{"Receipt",rec}};}
int main(){try{
 auto item=Item();auto obs=Obs();auto before=Ns();auto after=Ns(Json::array({Membership(kernel)}));
 auto receipt=CreationReceipt(item,obs,before,after,hcnns);
 Check(receipt.at("ContainerId")==kernel,"creation receipt uses exact HCS Basic.Id");
 Check(BindingFromReceipt(receipt,item,obs,caller).ContainerId==kernel,"receipt binds exact ID");
 auto bad=obs;bad["Id"]="77777777-7777-4777-8777-777777777777";Reject([&]{CreationReceipt(item,bad,before,after,hcnns);},"wrong Basic.Id accepted");
 bad=obs;bad.erase("Id");Reject([&]{CreationReceipt(item,bad,before,after,hcnns);},"missing Basic.Id accepted");
 bad=obs;bad["Owner"]="NanaBox.Container."+id+".88888888-8888-4888-8888-888888888888";Reject([&]{CreationReceipt(item,bad,before,after,hcnns);},"wrong owner/epoch accepted");
 bad=obs;bad["ObservedHcsNamespaceId"]="99999999-9999-4999-8999-999999999999";Reject([&]{CreationReceipt(item,bad,before,after,hcnns);},"wrong scoped HCS namespace accepted");
 bad=obs;bad["RuntimeId"]="aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";Reject([&]{CreationReceipt(item,bad,before,after,hcnns);},"wrong runtime epoch accepted");
 auto changed=after;changed["Resources"].push_back(Membership("bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb"));Reject([&]{CreationReceipt(item,obs,before,changed,hcnns);},"two new memberships accepted");
 changed=Ns(Json::array({Membership(kernel)}));Reject([&]{CreationReceipt(item,obs,Ns(Json::array({Membership("bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb")})),changed,hcnns);},"old membership loss accepted");
 changed=after;changed["ID"]="cccccccc-cccc-4ccc-8ccc-cccccccccccc";Reject([&]{CreationReceipt(item,obs,before,changed,hcnns);},"namespace ID drift accepted");
 changed=after;changed["Type"]="Guest";Reject([&]{CreationReceipt(item,obs,before,changed,hcnns);},"guest namespace accepted");
 const std::string hcnns2="77777777-7777-4777-8777-777777777777";
 auto otherNs=Ns();otherNs["ID"]=hcnns2;auto otherAfter=otherNs;otherAfter["Resources"].push_back(Membership(kernel));
 auto otherReceipt=CreationReceipt(item,obs,otherNs,otherAfter,hcnns2);auto otherBinding=BindingFromReceipt(otherReceipt,item,obs,caller);
 Reject([&]{Build(Request("HcnNamespaceContainerAdd",Ns(),item),Ns(),item,obs,caller,7,true,otherBinding);},"provider mapping from another HCN namespace accepted"); auto binding=BindingFromReceipt(receipt,item,obs,caller);
 auto empty=Ns();auto add=Request("HcnNamespaceContainerAdd",empty,item,7);
 auto addPayload=Build(add,empty,item,obs,caller,7,true,binding);
 Check(addPayload.at("ResourceType")=="Container"&&addPayload.at("RequestType")=="Add"&&addPayload.at("Settings").at("ContainerId")==kernel,"Add payload and exact ID");
 auto present=Ns(Json::array({Membership(kernel)}));auto remove=Request("HcnNamespaceContainerRemove",present,item,7);
 Check(Build(remove,present,item,obs,caller,7,true,binding).at("RequestType")=="Remove","Remove payload");
 Reject([&]{Build(add,present,item,obs,caller,7,true,binding);},"Add stale membership accepted");
 Reject([&]{Build(remove,empty,item,obs,caller,7,true,binding);},"Remove absent membership accepted");
 Reject([&]{Build(add,empty,item,obs,caller,8,true,binding);},"catalog revision drift accepted");
 Reject([&]{Build(add,empty,item,obs,caller,7,false,binding);},"foreign namespace ownership accepted");
 auto altered=empty;altered["Name"]="concurrent change";Reject([&]{Build(add,altered,item,obs,caller,7,true,binding);},"bad namespace properties accepted");
 auto foreign=Item();foreign["OwnerSid"]="S-1-5-21-2000";Reject([&]{Build(Request("HcnNamespaceContainerAdd",empty,foreign),empty,foreign,obs,caller,7,true,binding);},"foreign container owner accepted");
 auto pending=PendingMembership(Row(receipt),true);Check(pending.at("Phase")=="PendingAdd","Add journal pending mark");
 Reject([&]{BindingFromLedgerRow(pending,item,obs,caller);},"pending Add allowed to replay");
 auto detached=Row(receipt);detached["Phase"]="Detached";auto pendingRemove=PendingMembership(detached,false);Check(pendingRemove.at("Phase")=="PendingRemove","Remove journal pending mark");
 Reject([&]{BindingFromLedgerRow(pendingRemove,item,obs,caller);},"pending Remove allowed to replay");
 RequireMembershipReconciliation(Row(receipt));Check(true,"settled Bound mapping can reconcile");
 auto appliedAdd=Row(receipt);appliedAdd["Phase"]="AppliedAdd";RequireMembershipReconciliation(appliedAdd);Check(true,"durable AppliedAdd can reconcile");
 auto appliedRemove=Row(receipt);appliedRemove["Phase"]="AppliedRemove";RequireMembershipReconciliation(appliedRemove);Check(true,"durable AppliedRemove can reconcile");
 auto uncertain=Row(receipt);uncertain["Phase"]="Uncertain";Reject([&]{RequireMembershipReconciliation(uncertain);},"uncertain membership operation allowed to settle");
 Reject([&]{RequireMembershipReconciliation(pending);},"unknown PendingAdd allowed to settle from one readback");
 Reject([&]{RequireMembershipReconciliation(pendingRemove);},"unknown PendingRemove allowed to settle from one readback"); unsigned applied=0;bool unknown=false;
 try{Execute(add,item,caller,7,true,binding,[&]{return empty;},[&]{return obs;},[&](Json const& p){++applied;Check(p.at("RequestType")=="Add","apply payload type");unknown=true;throw std::runtime_error("simulated unknown native outcome");});}catch(std::exception const&){}
 Check(unknown&&applied==1,"unknown outcome submitted more than once");
 Reject([&]{RequireRetirement(Row(receipt),item,false,empty);},"container mapping retired before HCS absence");
 Reject([&]{RequireRetirement(Row(receipt),item,true,present);},"container mapping retired while namespace still references it");
 auto foreignRow=Row(receipt);foreignRow["Epoch"]="dddddddd-dddd-4ddd-8ddd-dddddddddddd";Reject([&]{RequireRetirement(foreignRow,item,true,empty);},"wrong epoch retired");
 RequireRetirement(Row(receipt),item,true,empty);Check(true,"detached container mapping retired after native absence and namespace detach");
 auto dup=Ns(Json::array({Membership(kernel),Membership(kernel)}));Reject([&]{Members(dup);},"duplicate namespace membership accepted");
 auto nsContainers=Json::array({Json{{"Id",id},{"Phase","Created"},{"Configuration",{{"Options",{{"Networking",{{"NamespaceId",hcnns}}}}}}}}});
 RequireNamespaceRetirement(hcnns,empty,Json::array(),Json::array());Check(true,"empty namespace with no provider dependencies can retire");
 Reject([&]{RequireNamespaceRetirement(hcnns,present,Json::array(),Json::array());},"namespace with Container resource retired");
 auto retained=Json::array({Json{{"NamespaceId",hcnns},{"Phase","Detached"}}});Reject([&]{RequireNamespaceRetirement(hcnns,empty,retained,Json::array());},"namespace with retained mapping retired");
 auto other=Json::array({Json{{"NamespaceId","eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee"},{"Phase","Bound"}}});RequireNamespaceRetirement(hcnns,empty,other,Json::array());Check(true,"other namespace mapping does not block retirement");
 Reject([&]{RequireNamespaceRetirement(hcnns,empty,Json::array(),nsContainers);},"namespace referenced by a live container configuration retired");
 nsContainers[0]["Phase"]="Deleted";RequireNamespaceRetirement(hcnns,empty,Json::array(),nsContainers);Check(true,"deleted container config does not block namespace retirement");
 Reject([&]{RequireNamespaceRetirement("ffffffff-ffff-4fff-8fff-ffffffffffff",empty,Json::array(),Json::array());},"namespace retirement identity mismatch accepted"); std::cout<<"HcnNamespaceContainerSettings: "<<checks<<" checks passed\n";return 0;
 }catch(std::exception const& e){std::cerr<<"FAIL after "<<checks<<" checks: "<<e.what()<<"\n";return 1;}}
