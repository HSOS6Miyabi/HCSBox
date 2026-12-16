// Portable runner: c++ -std=c++17 -Wall -Wextra -Werror Tests/NativeScsiInventory.Tests.cpp -o inventory-test
#include "../NanaBox/NativeScsiInventory.h"
#include <string_view>

using namespace NanaBox::NativeScsiInventory;
using namespace std::literals;
static_assert(SelectEvidence(false, true, false) == Evidence::RuntimeAcknowledged);
static_assert(SelectEvidence(false, false, false) == Evidence::ConfiguredOnly);
static_assert(SelectEvidence(false, true, true) == Evidence::TransitionUnverified);
static_assert(SelectEvidence(false, false, true) == Evidence::TransitionUnverified);
static_assert(SelectEvidence(true, true, false) == Evidence::NotApplicable);
static_assert(!HasTransientInventory(Evidence::ConfiguredOnly));
static_assert(!HasTransientInventory(Evidence::NotApplicable));
static_assert(HasTransientInventory(Evidence::RuntimeAcknowledged));
static_assert(OpticalMedia(Kind::Dvd, false) == "Empty"sv);
static_assert(OpticalMedia(Kind::Dvd, true) == "Mounted"sv);
static_assert(OpticalMedia(Kind::VirtualDisk, true) == "NotApplicable"sv);
static_assert(OpticalMedia(Kind::PhysicalDisk, true) == "NotApplicable"sv);
static_assert(KindName(Kind::Dvd) == "Dvd"sv);
static_assert(OriginName(Origin::GuestTools) == "GuestTools"sv);
static_assert(SelectEvidence(false,true,false,true)==Evidence::TransitionUnverified);
static_assert(SelectEvidence(true,true,false,true)==Evidence::NotApplicable);
static_assert([]{
    OnlinePivotEvidence evidence;
    if(evidence.AppliesTo(0)||evidence.AppliesTo(7))return false;
    evidence.Begin(7);
    if(!evidence.AppliesTo(7)||evidence.AppliesTo(8))return false;
    evidence.AcceptPublication(8);
    if(!evidence.AppliesTo(7))return false;
    evidence.AcceptPublication(7);
    if(evidence.AppliesTo(7))return false;
    evidence.Begin(7);
    evidence.RecordUnverified(7);
    evidence.AcceptPublication(7);
    if(!evidence.AppliesTo(7)||evidence.AppliesTo(8)||evidence.AppliesTo(0))return false;
    evidence.RecordUnverified(0);
    return evidence.AppliesTo(7);
}());
int main() {}

static_assert(OpticalMediaState(Kind::Dvd, true, Evidence::ConfiguredOnly) == "ConfiguredWithImage"sv);
static_assert(OpticalMediaState(Kind::Dvd, false, Evidence::ConfiguredOnly) == "ConfiguredEmpty"sv);
static_assert(OpticalMediaState(Kind::Dvd, true, Evidence::RuntimeAcknowledged) == "OwnerAcknowledgedImage"sv);
static_assert(OpticalMediaState(Kind::Dvd, false, Evidence::RuntimeAcknowledged) == "OwnerAcknowledgedEmpty"sv);
static_assert(OpticalMediaState(Kind::Dvd, true, Evidence::TransitionUnverified) == "Unverified"sv);
static_assert(OpticalMediaState(Kind::Dvd, false, Evidence::TransitionUnverified) == "Unverified"sv);
static_assert(OpticalMediaState(Kind::Dvd, true, Evidence::NotApplicable) == "NotApplicable"sv);
static_assert(OpticalMediaState(Kind::VirtualDisk, true, Evidence::RuntimeAcknowledged) == "NotApplicable"sv);
static_assert(OpticalMediaState(Kind::Dvd, true, SelectEvidence(false,true,false,true)) == "Unverified"sv);
