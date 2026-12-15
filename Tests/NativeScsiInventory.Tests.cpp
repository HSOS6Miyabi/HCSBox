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
int main() {}
