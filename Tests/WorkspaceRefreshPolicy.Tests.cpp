// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/WorkspaceRefreshPolicy.h"

#include <iostream>
#include <stdexcept>
#include <vector>

namespace
{
    unsigned Checks = 0;
    void Require(bool result, char const* message)
    {
        if (!result) throw std::runtime_error(message);
        ++Checks;
    }
}

int main()
{
    using namespace NanaBox::WorkspaceRefresh;
    Require(ActionStatus(false,false)==VisibleAction::Idle, "no receipt is idle");
    Require(ActionStatus(false,true)==VisibleAction::Idle, "discarded receipt cannot keep a busy label");
    Require(ActionStatus(true,false)==VisibleAction::Submitting, "transport is still submitting");
    Require(ActionStatus(true,true)==VisibleAction::AwaitingObservation, "result is not yet a fresh observation");
    Require(CanConnect(true, false, "Running"), "known running and valid card enables Connect");
    Require(CanConnect(true, false, "Paused"), "known paused and valid card enables Connect");
    Require(!CanConnect(true, true, "Running"), "pending power action prevents stale running connection");
    Require(!CanConnect(true, true, "Paused"), "pending power action prevents paused connection");
    Require(!CanConnect(false, false, "Running"), "invalid configuration cannot connect");
    Require(!CanConnect(false, false, "Paused"), "invalid paused configuration cannot connect");
    Require(!CanConnect(true, false, "Unknown"), "unknown state cannot connect");
    Require(!CanConnect(true, false, "Starting"), "starting transition cannot connect");
    Require(!CanConnect(true, false, "Stopping"), "stopping transition cannot connect");
    Require(!CanConnect(true, false, "Stopped"), "stopped state cannot connect");
    Require(!CanConnect(true, false, ""), "missing runtime observation cannot connect");
    Require(CanLaunchStandalone(""), "saved standalone configuration may launch");
    Require(CanLaunchStandalone("Stopped"), "known stopped standalone may launch through Browse");
    Require(!CanLaunchStandalone("Starting"), "starting standalone must not fresh-launch");
    Require(!CanLaunchStandalone("Stopping"), "stopping standalone must not fresh-launch");
    Require(!CanLaunchStandalone("Running"), "observed running VM should connect instead");
    Require(!CanLaunchStandalone("Paused"), "observed paused VM should connect instead");
    Require(!CanLaunchStandalone("Unknown"), "unknown state must not fresh-launch");
    Require(!CanLaunchStandalone("Unexpected"), "unrecognized state must not fresh-launch");
    Require(RenderedSelection(5, 3, false) == 3, "background refresh preserves matched identity after reordering");
    Require(RenderedSelection(5, -1, false) == -1, "background disappearance clears selection");
    Require(RenderedSelection(1, -1, false) == -1, "later no-selection refresh stays unselected");
    Require(RenderedSelection(5, -1, true) == 0, "initial list or explicit search selects first visible row");
    Require(RenderedSelection(0, 0, true) == -1, "empty list has no selection");
    Require(RenderedSelection(2, 2, false) == -1, "out-of-range identity match cannot retarget a row");
    Require(RenderedSelectableSelection(2, -1, -1, true) == -1, "only ambiguous visible rows remain unselected");
    Require(RenderedSelectableSelection(3, -1, 2, true) == 2, "initial selection skips ambiguous rows");
    Require(RenderedSelectableSelection(3, -1, 2, false) == -1, "background refresh never auto-selects");
    Require(RenderedSelectableSelection(3, 1, 2, true) == 1, "explicit retained unique row wins");
    Require(RenderedSelectableSelection(2, -1, 5, true) == -1, "invalid fallback rejected");
    WorkspaceCard card{L"a",L"Title",L"Location",L"Icon",L"Description",L"Id",L"Automation",L"Tooltip",true};
    WorkspaceCardView view{L"query",L"scope",1033,{card}};
    std::optional<WorkspaceCardView> rendered=view;
    Require(!RequiresCardRebuild(rendered,view,1), "unchanged projection retains row object");
    Require(RequiresCardRebuild(std::nullopt,view,1), "no completed prior render rebuilds");
    Require(RequiresCardRebuild(rendered,view,0), "actual item count drift rebuilds");
    for (auto field : {&WorkspaceCard::Path,&WorkspaceCard::Title,&WorkspaceCard::Location,&WorkspaceCard::Icon,
                       &WorkspaceCard::Description,&WorkspaceCard::AutomationId,&WorkspaceCard::AutomationName,&WorkspaceCard::Tooltip})
    {
        auto changed=view; changed.Cards[0].*field=L"changed";
        Require(RequiresCardRebuild(rendered,changed,1), "every dynamic rendered field invalidates");
    }
    auto changed=view; changed.Cards[0].Selectable=false;
    Require(RequiresCardRebuild(rendered,changed,1), "hidden path duplicate changes enabled state");
    changed=view; changed.Query=L"other";
    Require(RequiresCardRebuild(rendered,changed,1), "explicit query change rebuilds even if same rows");
    changed=view; changed.Scope=L"other";
    Require(RequiresCardRebuild(rendered,changed,1), "scope change rebuilds");
    changed=view; changed.Language=2052;
    Require(RequiresCardRebuild(rendered,changed,1), "locale change rebuilds even if same strings");
    changed=view; changed.Cards.push_back(card); changed.Cards.back().Path=L"b";
    Require(RequiresCardRebuild(rendered,changed,1), "new row rebuilds");
    auto reordered=changed; std::swap(reordered.Cards[0],reordered.Cards[1]);
    Require(RequiresCardRebuild(changed,reordered,2), "row order change rebuilds");
    Require(!RequiresSelectionUpdate(0,0), "unchanged selection not assigned again");
    Require(RequiresSelectionUpdate(0,1), "explicit selection changes independently of card cache");
    Require(RequiresSelectionUpdate(0,-1), "deselection still applies");
    // Toy presentation objects, no XAML or lifecycle operations. Compare
    // identity tokens across actual rebuild gate and selection assignments.
    std::optional<WorkspaceCardView> toyRendered;
    std::vector<unsigned> tokens;
    unsigned nextToken=0;
    int toySelection=-1;
    auto present=[&](WorkspaceCardView const& wanted,int selection)
    {
        if (RequiresCardRebuild(toyRendered,wanted,tokens.size()))
        {
            tokens.clear();
            for (auto const& row : wanted.Cards) { (void)row; tokens.push_back(++nextToken); }
            toyRendered=wanted;
        }
        if (RequiresSelectionUpdate(toySelection,selection)) toySelection=selection;
    };
    auto two=view;two.Cards.push_back(card);two.Cards.back().Path=L"b";
    present(two,0);auto originalTokens=tokens;
    present(two,0);
    Require(tokens==originalTokens && nextToken==2, "identical refresh preserves synthetic row identities");
    present(two,1);
    Require(tokens==originalTokens && toySelection==1, "explicit selection updates without row replacement");
    auto translated=two;translated.Language=2052;
    present(translated,1);
    Require(tokens!=originalTokens && toySelection==1 && nextToken==4, "locale rebuild preserves requested selection");
    auto changedTooltip=translated;changedTooltip.Cards[1].Tooltip=L"new error";
    present(changedTooltip,1);
    Require(nextToken==6 && toySelection==1, "changed hover text invalidates previously rendered card");
    std::vector<int> const paths{1, 2, 2, 3};
    struct ToyRow { int path; std::string_view name; };
    std::vector<ToyRow> const toy{{1,"First"},{1,"Second"},{2,"Unique"}};
    std::vector<ToyRow> visible;
    std::copy_if(toy.begin(),toy.end(),std::back_inserter(visible),[](auto const& row){return row.name=="Second";});
    Require(visible.size()==1 && visible.front().name=="Second", "only the second duplicate is visible after search");
    Require(FindUniqueMatch(toy.begin(),toy.end(),[&](auto const& row){return row.path==visible.front().path;})==toy.end(),
        "hidden duplicate still prevents details from resolving to first row");
    Require(FindUniqueMatch(toy.begin(),toy.end(),[](auto const& row){return row.path==2;})->name=="Unique",
        "unique card still resolves as usual");
    Require(FindUniqueMatch(paths.begin(), paths.end(), [](int path) { return path == 1; }) == paths.begin(),
        "unique old path resolves only its row");
    Require(FindUniqueMatch(paths.begin(), paths.end(), [](int path) { return path == 2; }) == paths.end(),
        "ambiguous old or replacement path cannot resolve");
    Require(FindUniqueMatch(paths.begin(), paths.end(), [](int path) { return path == 4; }) == paths.end(),
        "absent path cannot resolve");
    Require(FindUniqueMatch(paths.begin(), paths.end(), [](int path) { return path == 3; }) == std::prev(paths.end()),
        "unique last row resolves");
    Require(StatusBudget(0, 3000) == 200, "single-worker cap");
    Require(StatusBudget(2999, 3000) == 1, "last millisecond");
    Require(StatusBudget(3000, 3000) == 0, "deadline reached");
    Require(StatusBudget(3001, 3000) == 0, "deadline passed without wrapping");

    ServiceFailures errors;
    constexpr auto denied = 0x80070005u, timeout = 0x800705B4u, unavailable = 0x80070015u;
    Require(!errors.CachedResult(L"B"), "foreground failure does not revive retired VM");
    errors.ByService[L"A"] = denied;
    Require(!errors.CachedResult(L"B"), "unrelated broken service does not revive retired VM");
    errors.ByService[L"B"] = timeout;
    Require(errors.CachedResult(L"A") == denied, "service A keeps access error");
    Require(errors.CachedResult(L"B") == timeout, "service B keeps timeout");
    errors.Enumeration = unavailable;
    Require(errors.CachedResult(L"C") == unavailable, "enumeration error applies to missing service");
    Require(errors.CachedResult(L"B") == timeout, "specific error wins over global fallback");

    auto request = std::make_shared<std::atomic_bool>(false);
    Observation early(request);
    early.ServiceInventoryComplete = early.PresenceDiscovered = true;
    Require(!early.MayRetire(request, true), "in-flight request remains locked");
    request->store(true);
    Require(!early.MayRetire(request, true), "old discovery cannot acknowledge a later completion");
    Require(!early.MayRetire(request, false), "old presence cannot acknowledge a later shutdown");

    Observation fresh(request);
    Require(!fresh.MayRetire(request, true), "partial inventory without target keeps guard");
    fresh.PresenceDiscovered = true;
    Require(fresh.MayRetire(request, false), "new foreground discovery releases shutdown");
    Require(!fresh.MayRetire(request, true), "presence is not service authority");
    fresh.ManagedTargetKnown = true;
    Require(fresh.MayRetire(request, true), "known matching target suffices despite unrelated failure");

    Observation complete(request);
    complete.ServiceInventoryComplete = true;
    Require(complete.MayRetire(request, true), "fresh rows guard unknown target without locking every VM");
    Require(!complete.MayRetire(request, false), "service inventory is not foreground authority");
    auto replacement = std::make_shared<std::atomic_bool>(true);
    Require(!complete.MayRetire(replacement, true), "old completion cannot release next request");
    Require(!complete.MayRetire(nullptr, true), "discarded receipt cannot be reused");

    // Interleave worker publication, automatic refresh, and UI result delivery.
    using Receipt = ActionReceipt<std::wstring>;
    auto action = std::make_shared<Receipt>();
    auto completion = Receipt::CompletionSignal(action);
    Require(!action->TryTakeResult() && !completion->load(), "pending action has no early result");
    action->MarkDelivered();
    Require(!completion->load(), "delivery cannot be marked before claiming the result");
    constexpr std::int32_t accessDenied = -2147024891;
    action->Publish({accessDenied, L"service action failed"});
    Require(action->ResultReady() && !completion->load(), "publication is not delivery");
    Observation between(completion);
    between.ServiceInventoryComplete = true;
    Require(!between.MayRetire(completion, true), "timer refresh cannot drop an unreported failure");

    auto failure = action->TryTakeResult();
    Require(failure && failure->HResult == accessDenied && failure->Description == L"service action failed",
        "deliver the exact current result and description");
    Require(!action->TryTakeResult(), "a modal timer tick cannot deliver the same result twice");
    Observation inDialog(completion);
    inDialog.ServiceInventoryComplete = true;
    Require(!inDialog.MayRetire(completion, true), "modal pump cannot retire while showing the error");

    action->MarkDelivered();
    Require(completion->load(), "delivery releases the result gate");
    Require(!between.MayRetire(completion, true) && !inDialog.MayRetire(completion, true),
        "refreshes started before delivery remain stale");
    Observation delivered(completion);
    delivered.ServiceInventoryComplete = true;
    Require(delivered.MayRetire(completion, true), "fresh post-delivery authority retires the request");
    auto nextAction = std::make_shared<Receipt>();
    Require(!delivered.MayRetire(Receipt::CompletionSignal(nextAction), true) && !nextAction->TryTakeResult(),
        "the previous receipt cannot release or deliver into a new request");

    std::cout << Checks << " workspace refresh policy checks passed\n";
}
