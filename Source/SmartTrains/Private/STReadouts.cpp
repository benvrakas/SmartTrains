#include "Buildables/FGBuildableRailroadStation.h"
#include "Buildables/FGBuildableTrainPlatformCargo.h"
#include "FGInventoryComponent.h"
#include "FGTrain.h"
#include "FGTrainStationIdentifier.h"
#include "Resources/FGItemDescriptor.h"
#include "SmartTrains.h"
#include "STLayout.h"
#include "STSubsystem.h"
#include "FGFreightWagon.h"
#include "Buildables/FGBuildableTrainPlatform.h"

int32 ASTSubsystem::CopyPlatformToStation(AFGBuildableTrainPlatformCargo* Platform, const FString& Cause, FString& OutResult)
{
	const FSTPlatformConfig* Source = FindPlatformConfig(Platform);
	const AFGBuildableRailroadStation* Station = STLayout::FindStation(Platform);
	if (!Source || !Station)
	{
		OutResult = TEXT("This platform has no settings to copy, or no station.");
		return -1;
	}
	const FSTPlatformSettings Copy = GetPlatformSettings(Platform);
	const EFreightCargoType Type = STLayout::GetPlatformCargoType(Platform);
	int32 Copied = 0;
	for (AFGBuildableTrainPlatform* Each : STLayout::GetPlatforms(Station))
	{
		AFGBuildableTrainPlatformCargo* Other = Cast<AFGBuildableTrainPlatformCargo>(Each);
		if (Other && Other != Platform && STLayout::GetPlatformCargoType(Other) == Type && STLayout::CanMoveCargo(Other))
		{
			ApplyPlatformSettings(Other, Copy, Cause);
			++Copied;
		}
	}
	OutResult = FString::Printf(TEXT("Copied to %d %s platforms of %s."), Copied, Type == EFreightCargoType::FCT_Liquid ? TEXT("fluid") : TEXT("freight"), *STLayout::Name(Station));
	return Copied;
}

FSTPlatformSettings ASTSubsystem::GetPlatformSettings(const AFGBuildableTrainPlatformCargo* Platform) const
{
	FSTPlatformSettings Settings;
	Settings.bValid = true;
	if (const FSTPlatformConfig* Config = FindPlatformConfig(Platform))
	{
		Settings.Role = Config->Role;
		Settings.Items = Config->Items;
		Settings.Distribution = Config->Distribution;
		Settings.Priority = Config->Priority;
	}
	return Settings;
}

void ASTSubsystem::ApplyPlatformSettings(AFGBuildableTrainPlatformCargo* Platform, const FSTPlatformSettings& Settings, const FString& Cause)
{
	SetPlatformConfig(Platform, Settings.Role, Settings.Items, Cause);
	SetPlatformDistribution(Platform, Settings.Distribution, Cause);
	SetPlatformPriority(Platform, Settings.Priority, Cause);
}

FSTLoopView ASTSubsystem::MakeLoopView(const FSTLoop& Loop, double TotalNeed) const
{
	FSTLoopView View;
	View.Name = Loop.GetName();
	// Where it loads, then where it unloads.
	const TArray<TWeakObjectPtr<AFGTrainStationIdentifier>>& Loads = Loop.IsPush() ? Loop.Pushes : Loop.Round;
	const TArray<TWeakObjectPtr<AFGTrainStationIdentifier>>& Unloads = Loop.IsPush() ? Loop.Round : Loop.Pulls;
	for (const TArray<TWeakObjectPtr<AFGTrainStationIdentifier>>* List : {&Loads, &Unloads})
	{
		for (const TWeakObjectPtr<AFGTrainStationIdentifier>& Stop : *List)
		{
			View.Route.Add(STLayout::Name(Stop.Get()));
		}
	}
	for (const FSTLoopSlot& Slot : Loop.Slots)
	{
		View.Cars.Add(Slot.Items.Num() > 0 ? Slot.Items[0].Get() : nullptr);
	}
	View.Trains = Loop.Trains.Num();
	View.Target = Loop.Target;
	View.AtDepot = Loop.AtDepot;
	View.Priority = Loop.Priority;
	View.PriorityNote = Loop.DescribeRaise();
	View.Rate = static_cast<float>(Loop.Rate);
	View.RoundTrip = static_cast<float>(Loop.RoundTrip);
	View.Share = TotalNeed > 0.0 && (Loop.Trains.Num() > 0 || Loop.Target > 0) ? static_cast<float>(Loop.Need / TotalNeed) : -1.f;
	View.Use = static_cast<float>(Loop.Use);
	View.Problem = Loop.Problem;
	View.bIdle = Loop.RunLevel <= 0.0 && Loop.Sources.Num() > 0 && Loop.Trains.Num() == 0;
	View.RunNote = Loop.RunWhy.IsEmpty() || Loop.RunLevel <= 0.0 ? FString() : FString::Printf(TEXT("Runs at %.0f %%: %s."), 100.0 * Loop.RunLevel, *Loop.RunWhy);
	return View;
}

FSTPlatformView ASTSubsystem::MakePlatformView(const AFGBuildableTrainPlatformCargo* Platform, int32 AppliedEdit) const
{
	FSTPlatformView View;
	View.Platform = const_cast<AFGBuildableTrainPlatformCargo*>(Platform);
	View.AppliedEdit = AppliedEdit;
	int32 Index = INDEX_NONE;
	const AFGBuildableRailroadStation* Station = STLayout::FindStation(Platform, &Index);
	View.bOnStation = Station != nullptr;
	View.bFluid = STLayout::GetPlatformCargoType(Platform) == EFreightCargoType::FCT_Liquid;
	View.Title = Station
		? FString::Printf(TEXT("%s platform %d of %s"), View.bFluid ? TEXT("Fluid") : TEXT("Freight"), Index + 1, *STLayout::Name(Station))
		: FString::Printf(TEXT("%s platform, not on a station's output side"), View.bFluid ? TEXT("Fluid") : TEXT("Freight"));
	View.bFcc = IsFccAvailable();
	const FSTPlatformConfig* Config = FindPlatformConfig(Platform);
	if (!Config)
	{
		return View;
	}
	View.Role = Config->Role;
	View.Items = Config->Items;
	View.Distribution = Config->Distribution;
	View.Priority = Config->Priority;
	View.EditedBy = Config->EditedBy;
	const UFGInventoryComponent* Inventory = Platform ? Platform->GetInventory() : nullptr;
	const AFGTrainStationIdentifier* Identifier = STLayout::GetIdentifier(Station);
	const FSTDemand* Demand = FindDemand(Identifier);
	const FSTLoopSlot* Slot = Demand ? Demand->Slots.FindByPredicate([Platform](const FSTLoopSlot& Each) { return Each.Platform.Get() == Platform; }) : nullptr;
	View.PriorityNote = Slot ? Slot->DescribeRaise() : FString();
	for (const FSTItemRule& Rule : Config->Items)
	{
		if (!Rule.Item)
		{
			View.ItemLines.Add(TEXT("takes any cargo a train switching patterns has left"));
			continue;
		}
		const int32 Stock = Inventory ? Inventory->GetNumItems(Rule.Item) : 0;
		const int32 Capacity = STLayout::GetCapacity(Inventory, Rule.Item);
		FString Rate;
		if (Config->Role == ESTRole::Demand && Slot)
		{
			const int32 ItemIndex = Slot->Items.IndexOfByKey(Rule.Item.Get());
			Rate = Slot->ItemRates.IsValidIndex(ItemIndex) && Slot->ItemRates[ItemIndex] > 0.0
				? FString::Printf(TEXT(", uses at most %.2f car loads/min"), Slot->ItemRates[ItemIndex]) : FString(TEXT(", rate not known"));
		}
		else if (Config->Role == ESTRole::Supply)
		{
			const FSTSupplier* Supplier = mSuppliers.FindByPredicate([&](const FSTSupplier& Each)
			{
				return Each.Station.Get() == Identifier && Each.Item.Get() == Rule.Item.Get() && Each.Distribution == Config->Distribution;
			});
			Rate = Supplier && Supplier->Rate >= 0.0 ? FString::Printf(TEXT(", makes at most %.2f car loads/min, loops take %.2f"), Supplier->Rate, Supplier->Taken)
				: FString(TEXT(", rate not known"));
		}
		View.ItemLines.Add(FString::Printf(TEXT("%s / %s%s"), *STNames::Amount(Rule.Item, Stock), *STNames::Amount(Rule.Item, Capacity), *Rate));
	}
	if (Config->Role == ESTRole::Off)
	{
		return View;
	}
	// Its first item's most rate here, from the station's last factory scan (fluids in m3 like the game's menus).
	UClass* First = Config->Items.Num() > 0 ? Config->Items[0].Item.Get() : nullptr;
	if (const FStationRates* Rates = First && Identifier ? mStationRates.Find(const_cast<AFGTrainStationIdentifier*>(Identifier)) : nullptr)
	{
		const double* Rate = (Config->Role == ESTRole::Supply ? Rates->Out : Rates->In).Find(First);
		View.RatePerMinute = Rate ? static_cast<float>(*Rate / (STNames::IsFluid(First) ? 1000.0 : 1.0)) : -1.f;
	}
	TArray<UClass*> PlatformItems;
	for (const FSTItemRule& Rule : Config->Items)
	{
		if (Rule.Item)
		{
			PlatformItems.AddUnique(Rule.Item.Get());
		}
	}
	// The loops bringing a Demand platform its items: its station's loop, and the push loops of its Push suppliers.
	TArray<const FSTLoop*> Bringing;
	if (Config->Role == ESTRole::Demand)
	{
		View.Links = FindSuppliersOf(Identifier, Platform);
		const FSTLoop* Own = FindPullLoop(Identifier);
		if (Own && Own->Slots.ContainsByPredicate([Platform](const FSTLoopSlot& Each) { return Each.Platform.Get() == Platform; }))
		{
			Bringing.Add(Own);
		}
		for (const FSTFlow& Flow : mFlows)
		{
			const FSTSupplier& Supplier = mSuppliers[Flow.Supplier];
			if (Supplier.Distribution == ESTDistribution::Push && mDemands[Flow.Demand].Slots[Flow.Slot].Platform.Get() == Platform)
			{
				Bringing.AddUnique(FindPushLoop(Supplier.Station.Get()));
			}
		}
		Bringing.Remove(nullptr);
		for (const FSTLoop* Each : Bringing)
		{
			View.Loops += Each->Trains.Num();
		}
	}
	else if (Config->Role == ESTRole::Supply)
	{
		View.Links = FindLoopsTaking(Identifier, &PlatformItems, &Config->Distribution);
		TSet<FString> Consumers;
		for (const FSTSourceView& Link : View.Links)
		{
			Consumers.Add(Link.Station);
		}
		View.Loops = Consumers.Num();
	}
	if (Config->Role == ESTRole::Demand)
	{
		if (Bringing.Num() == 0)
		{
			View.Lines.Add(TEXT("No loop brings its items yet: the loop plan is worked out every few seconds."));
		}
		for (const FSTLoop* Each : Bringing)
		{
			View.Lines.Add(Each->IsPush() ? FString::Printf(TEXT("Loop of %s: %d trains (target %d)"), *Each->GetName(), Each->Trains.Num(), Each->Target)
				: FString::Printf(TEXT("Its station's loop: %d trains (target %d)"), Each->Trains.Num(), Each->Target));
			if (!Each->Problem.IsEmpty())
			{
				View.Lines.Add(Each->Problem);
			}
			else if (!Each->RunWhy.IsEmpty())
			{
				View.Lines.Add(FString::Printf(TEXT("Runs at %.0f %%: %s"), 100.0 * Each->RunLevel, *Each->RunWhy));
			}
		}
	}
	View.Arrivals = FindArrivals(Identifier, Platform);
	if (const TArray<FString>* History = Identifier ? mHistory.Find(const_cast<AFGTrainStationIdentifier*>(Identifier)) : nullptr)
	{
		for (const FString& Line : *History)
		{
			View.Lines.Add(TEXT("Recent: ") + Line);
		}
	}
	return View;
}

FSTTrainView ASTSubsystem::MakeTrainView(const AFGTrain* Train, int32 AppliedEdit) const
{
	FSTTrainView View;
	View.Train = const_cast<AFGTrain*>(Train);
	View.AppliedEdit = AppliedEdit;
	const FSTTrainState* State = FindTrainState(Train);
	View.bManaged = State && State->bManaged;
	View.bKeepVanilla = State && State->bKeepVanilla;
	View.bHeld = State && State->bHeld;
	View.bHasJob = State && State->bHasJob;
	if (View.bKeepVanilla)
	{
		View.CannotManage = TEXT("it is set to keep vanilla (/st train keepvanilla off)");
	}
	else if (STLayout::GetPossibleDockingLocomotives(Train).Num() == 0)
	{
		View.CannotManage = TEXT("it has no locomotive that can dock");
	}
	if (!View.bManaged)
	{
		View.Status = View.bKeepVanilla ? TEXT("Kept vanilla: SmartTrains and its migration leave this train alone.") : TEXT("Not managed: the timetable is yours.");
	}
	else
	{
		View.Status = FString::Printf(TEXT("%s%s"), mSettings.bObserveOnly ? TEXT("(observe only) ") : TEXT(""), *DescribeWork(*State));
		if (State->bHasJob)
		{
			View.Lines.Add(FString::Printf(TEXT("Pattern: %s"), *State->DescribePattern()));
			const FSTLoop* Loop = State->Job.Kind == ESTJobKind::Loop ? FindLoop(State->Job.Loop) : nullptr;
			if (Loop && Loop->Missing.Num() > 0)
			{
				const FString Items = FString::Join(Loop->Missing, TEXT(", "));
				View.Lines.Add(FString::Printf(TEXT("Brings no %s: no station on its rail network supplies it. Set one up (Supply %s) and its loop picks it up there."), *Items, *Items));
			}
			for (int32 Leg = 0; Leg < State->Job.Legs.Num(); ++Leg)
			{
				const FSTJobLeg& Each = State->Job.Legs[Leg];
				View.Lines.Add(FString::Printf(TEXT("%s %d. %s: %s"), Leg == State->Job.Leg ? TEXT(">") : TEXT(" "), Leg + 1, *STLayout::Name(Each.Station.Get()),
					Each.HasWork() ? *DescribeLeg(Train, Each, false) : TEXT("drive there")));
			}
		}
		else if (const FString* Observed = mObserved.Find(const_cast<AFGTrain*>(Train)))
		{
			View.Lines.Add(TEXT("Would do: ") + *Observed);
		}
	}
	for (const TPair<UClass*, int32>& Pair : GetCargo(Train))
	{
		View.Lines.Add(FString::Printf(TEXT("Carries %s %s"), *STNames::Amount(Pair.Key, Pair.Value), *STNames::Item(Pair.Key)));
	}
	FillTrainLayout(State, View);
	return View;
}

FSTStationView ASTSubsystem::MakeStationView(const AFGTrainStationIdentifier* Station, int32 AppliedEdit) const
{
	FSTStationView View;
	View.Station = const_cast<AFGTrainStationIdentifier*>(Station);
	View.AppliedEdit = AppliedEdit;
	View.bBetaTools = mSettings.bBetaTools;
	if (const TArray<FString>* Setup = mSetupLines.Find(const_cast<AFGTrainStationIdentifier*>(Station)))
	{
		View.SetupLines = *Setup;
	}
	const double* PreviewAt = mSetupPreviewAt.Find(const_cast<AFGTrainStationIdentifier*>(Station));
	View.SetupReady = PreviewAt && Now() - *PreviewAt < 120.0 ? mSetupPreviewMode.FindRef(const_cast<AFGTrainStationIdentifier*>(Station)) : 0;
	TArray<FString> Lines = DescribeStation(Station);
	if (Lines.Num() > 0)
	{
		// The first line repeats the station name, which the menu shows itself.
		Lines.RemoveAt(0);
	}
	for (FString& Line : Lines)
	{
		View.Lines.Add(Line.TrimStart());
	}
	for (const FString& Line : DescribeStatus())
	{
		View.NetworkLines.Add(Line.TrimStart());
	}
	const AFGBuildableRailroadStation* Building = Station ? Station->GetStation() : nullptr;
	const TArray<AFGBuildableTrainPlatform*> Platforms = STLayout::GetPlatforms(Building);
	const FSTLoop* Loop = FindPullLoop(Station);
	const FSTDemand* Demand = FindDemand(Station);
	bool bAnyDemand = false;
	for (int32 Index = 0; Index < Platforms.Num(); ++Index)
	{
		const AFGBuildableTrainPlatformCargo* Cargo = Cast<AFGBuildableTrainPlatformCargo>(Platforms[Index]);
		if (!Cargo)
		{
			continue;
		}
		FSTPlatformChip& Chip = View.Platforms.AddDefaulted_GetRef();
		Chip.Index = Index;
		Chip.bFluid = STLayout::GetPlatformCargoType(Cargo) == EFreightCargoType::FCT_Liquid;
		if (const FSTPlatformConfig* Config = FindPlatformConfig(Cargo))
		{
			Chip.Role = Config->Role;
			Chip.Distribution = Config->Distribution;
			Chip.Priority = Config->Priority;
			for (const FSTItemRule& Rule : Config->Items)
			{
				if (Rule.Item)
				{
					Chip.Items.Add(Rule.Item);
				}
			}
		}
		const FSTLoopSlot* Slot = Demand ? Demand->Slots.FindByPredicate([Cargo](const FSTLoopSlot& Each) { return Each.Platform.Get() == Cargo; }) : nullptr;
		Chip.Effective = Slot ? Slot->Effective : Chip.Priority;
		// The station's priority row: its Demand platforms' priority, the highest when they differ.
		if (Chip.Role == ESTRole::Demand)
		{
			View.bPriorityMixed |= bAnyDemand && Chip.Priority != View.Priority;
			View.Priority = bAnyDemand ? FMath::Max(View.Priority, Chip.Priority) : Chip.Priority;
			bAnyDemand = true;
		}
	}
	const double TotalNeed = GetTotalNeed();
	if (Loop)
	{
		View.Loops.Add_GetRef(MakeLoopView(*Loop, TotalNeed)).bOwn = true;
	}
	View.Suppliers = FindSuppliersOf(Station, nullptr);
	// The loops loading or unloading here: its own push loop first (Key), then most taken first.
	const FSTLoop* Push = FindPushLoop(Station);
	TArray<TPair<bool, FSTLoopView>> Cards;
	for (const FSTLoop& Each : mLoops)
	{
		TArray<TSubclassOf<UFGItemDescriptor>> Items;
		float Taken = 0.f;
		bool bUnloads = false;
		for (const FSTLoopSource& Source : Each.Sources)
		{
			const bool bLoadsHere = mSuppliers.IsValidIndex(Source.Supplier) && mSuppliers[Source.Supplier].Station.Get() == Station;
			const bool bUnloadsHere = Each.IsPush() && mFlows.IsValidIndex(Source.Flow) && mDemands[mFlows[Source.Flow].Demand].Station.Get() == Station;
			if (bLoadsHere || bUnloadsHere)
			{
				Items.AddUnique(Source.Item.Get());
				Taken += static_cast<float>(Source.Taken);
				bUnloads |= bUnloadsHere;
			}
		}
		if (&Each != Loop && Items.Num() > 0)
		{
			FSTLoopView& Card = Cards.Emplace_GetRef(&Each == Push, MakeLoopView(Each, TotalNeed)).Value;
			Card.Items = MoveTemp(Items);
			Card.Taken = Taken;
			Card.bUnloads = bUnloads;
		}
	}
	Cards.Sort([](const TPair<bool, FSTLoopView>& A, const TPair<bool, FSTLoopView>& B) { return A.Key != B.Key ? A.Key : A.Value.Taken > B.Value.Taken; });
	for (TPair<bool, FSTLoopView>& Card : Cards)
	{
		View.Loops.Add(MoveTemp(Card.Value));
	}
	View.Arrivals = FindArrivals(Station, nullptr);
	// One row per item: its Pull and Push suppliers together.
	for (const FSTSupplier& Supplier : mSuppliers)
	{
		if (Supplier.Station.Get() != Station)
		{
			continue;
		}
		FSTSourceView* Each = View.Supplies.FindByPredicate([&Supplier](const FSTSourceView& Row) { return Row.Item.Get() == Supplier.Item.Get(); });
		if (!Each)
		{
			Each = &View.Supplies.AddDefaulted_GetRef();
			Each->Station = STLayout::Name(Station);
			Each->Item = Supplier.Item.Get();
			Each->Rate = 0.f;
		}
		Each->Rate = Each->Rate < 0.f || Supplier.Rate < 0.0 ? -1.f : Each->Rate + static_cast<float>(Supplier.Rate);
		Each->Taken += static_cast<float>(Supplier.Taken);
	}
	return View;
}

//~ Train readout layout

float ASTSubsystem::SecondsToStop(const FSTTrainState& State) const
{
	const FSTJob& Job = State.Job;
	const AFGTrainStationIdentifier* Next = State.bHasJob && Job.Legs.IsValidIndex(Job.Leg) ? Job.Legs[Job.Leg].Station.Get() : nullptr;
	if (!Next || !IsValid(State.Train))
	{
		return -1.f;
	}
	if (State.Train->IsDocked() && State.DockedStation.Get() == Next)
	{
		return 0.f;
	}
	const float Travel = State.LastStation ? EstimateTravelSeconds(State.LastStation.Get(), Next, IsPushPull(State.Train)) : -1.f;
	return Travel < 0.f ? -1.f : FMath::Max(0.f, Travel - static_cast<float>(Now() - State.LastDepartureAt));
}

float ASTSubsystem::SecondsToLeg(const FSTTrainState& State, int32 Leg, FString& OutAfter) const
{
	OutAfter.Reset();
	const FSTJob& Job = State.Job;
	if (!State.bHasJob || !Job.Legs.IsValidIndex(Job.Leg) || !Job.Legs.IsValidIndex(Leg) || !IsValid(State.Train))
	{
		return -1.f;
	}
	if (Leg == Job.Leg)
	{
		return SecondsToStop(State);
	}
	const int32 Count = Job.Legs.Num();
	const AFGTrainStationIdentifier* First = Job.Legs[Job.Leg].Station.Get();
	OutAfter = STLayout::Name(First);
	// At a depot, held, or at its loop's consumer, where it may wait for its suppliers' stock: no known time.
	if (State.bDepot || State.bHeld || (Job.Kind == ESTJobKind::Loop && Job.Leg == Count - 1))
	{
		return -1.f;
	}
	const bool bPushPull = IsPushPull(State.Train);
	// Out of its current stop: what is left of its stay there, or its way there and the whole stay.
	float Seconds = 0.f;
	if (State.Train->IsDocked() && State.DockedStation.Get() == First)
	{
		Seconds = FMath::Max(0.f, EstimateStaySeconds(First) - static_cast<float>(Now() - State.DockedAt));
	}
	else
	{
		const float ToFirst = SecondsToStop(State);
		if (ToFirst < 0.f)
		{
			return -1.f;
		}
		Seconds = ToFirst + EstimateStaySeconds(First);
	}
	for (int32 Step = 1; Step < Count; ++Step)
	{
		const int32 From = (Job.Leg + Step - 1) % Count;
		const int32 To = (Job.Leg + Step) % Count;
		const float Travel = EstimateTravelSeconds(Job.Legs[From].Station.Get(), Job.Legs[To].Station.Get(), bPushPull);
		if (Travel < 0.f)
		{
			return -1.f;
		}
		Seconds += Travel;
		if (To == Leg)
		{
			return Seconds;
		}
		// Its loop's consumer on the way: it may wait there for its suppliers.
		if (Job.Kind == ESTJobKind::Loop && To == Count - 1)
		{
			OutAfter = STLayout::Name(Job.Legs[To].Station.Get());
			return -1.f;
		}
		Seconds += EstimateStaySeconds(Job.Legs[To].Station.Get());
		OutAfter = STLayout::Name(Job.Legs[To].Station.Get());
	}
	return -1.f;
}

TArray<FSTArrivalView> ASTSubsystem::FindArrivals(const AFGTrainStationIdentifier* Station, const AFGBuildableTrainPlatformCargo* Platform) const
{
	TArray<FSTArrivalView> Arrivals;
	TArray<int32> StepsAway;
	if (!Station)
	{
		return Arrivals;
	}
	for (const FSTTrainState& State : mTrains)
	{
		const FSTJob& Job = State.Job;
		// Given a loop through this station but not running it yet: switching patterns, it delivers its leftover cargo first.
		const bool bOnItsLoop = State.bHasJob && Job.Kind == ESTJobKind::Loop && Job.Loop == State.Loop;
		if (State.bManaged && IsValid(State.Train) && State.Loop.Contains(Station) && !bOnItsLoop)
		{
			FSTArrivalView& Arrival = Arrivals.AddDefaulted_GetRef();
			Arrival.Train = STLayout::Name(State.Train);
			Arrival.Seconds = -1.f;
			Arrival.After = State.bHasJob && Job.Legs.Num() > 0 ? STLayout::Name(Job.Legs.Last().Station.Get()) : FString();
			Arrival.Doing = State.bHasJob ? TEXT("switching to this station's loop: delivers its leftover cargo first") : TEXT("starts this station's loop");
			StepsAway.Add(MAX_int32);
			continue;
		}
		if (!State.bManaged || !State.bHasJob || !IsValid(State.Train) || !Job.Legs.IsValidIndex(Job.Leg))
		{
			continue;
		}
		// Its next visit here: a loop comes round again, other jobs end with their last leg.
		const int32 Count = Job.Legs.Num();
		const int32 Steps = Job.Kind == ESTJobKind::Loop ? Count : Count - Job.Leg;
		for (int32 Step = 0; Step < Steps; ++Step)
		{
			const int32 Index = (Job.Leg + Step) % Count;
			const FSTJobLeg& Leg = Job.Legs[Index];
			if (Leg.Station.Get() != Station)
			{
				continue;
			}
			TArray<UClass*> Loads;
			TArray<UClass*> Unloads;
			for (const FSTCarWork& Work : Leg.Work)
			{
				if (Work.Item && (!Platform || Work.Platform == Platform))
				{
					(Work.bLoad ? Loads : Unloads).AddUnique(Work.Item.Get());
				}
			}
			if (Loads.Num() == 0 && Unloads.Num() == 0)
			{
				continue;
			}
			auto Names = [](const TArray<UClass*>& Items)
			{
				TArray<FString> Each;
				for (UClass* Item : Items)
				{
					Each.Add(STNames::Item(Item));
				}
				return FString::Join(Each, TEXT(", "));
			};
			FSTArrivalView& Arrival = Arrivals.AddDefaulted_GetRef();
			Arrival.Train = STLayout::Name(State.Train);
			Arrival.Seconds = SecondsToLeg(State, Index, Arrival.After);
			Arrival.Doing = Unloads.Num() > 0 && Loads.Num() > 0 ? FString::Printf(TEXT("unloads %s, loads %s"), *Names(Unloads), *Names(Loads))
				: Unloads.Num() > 0 ? TEXT("unloads ") + Names(Unloads) : TEXT("loads ") + Names(Loads);
			StepsAway.Add(Step);
			break;
		}
	}
	// Docked, then by time, then those with no time by how many stops away.
	TArray<int32> Order;
	for (int32 Index = 0; Index < Arrivals.Num(); ++Index)
	{
		Order.Add(Index);
	}
	Order.Sort([&](int32 A, int32 B)
	{
		const float SA = Arrivals[A].Seconds;
		const float SB = Arrivals[B].Seconds;
		if ((SA >= 0.f) != (SB >= 0.f))
		{
			return SA >= 0.f;
		}
		return SA >= 0.f ? SA < SB : StepsAway[A] < StepsAway[B];
	});
	TArray<FSTArrivalView> Sorted;
	for (const int32 Index : Order)
	{
		Sorted.Add(Arrivals[Index]);
	}
	return Sorted;
}

TArray<FSTSourceView> ASTSubsystem::FindLoopsTaking(const AFGTrainStationIdentifier* Station, const TArray<UClass*>* Items, const ESTDistribution* Distribution) const
{
	TArray<FSTSourceView> Loops;
	for (const FSTLoop& Each : mLoops)
	{
		// One row per item: the loop's slots taking the same item here together.
		TMap<UClass*, int32> Rows;
		for (const FSTLoopSource& Source : Each.Sources)
		{
			UClass* Item = Source.Item.Get();
			const FSTSupplier* Supplier = mSuppliers.IsValidIndex(Source.Supplier) ? &mSuppliers[Source.Supplier] : nullptr;
			if (!Supplier || Supplier->Station.Get() != Station || !Item || (Items && !Items->Contains(Item)) || (Distribution && Supplier->Distribution != *Distribution))
			{
				continue;
			}
			if (const int32* Row = Rows.Find(Item))
			{
				Loops[*Row].Taken += static_cast<float>(Source.Taken);
				continue;
			}
			Rows.Add(Item, Loops.Num());
			FSTSourceView& Loop = Loops.AddDefaulted_GetRef();
			Loop.Station = Each.GetName();
			Loop.Item = Item;
			Loop.Seconds = EstimateTravelSeconds(Station, Each.GetAnchor(), Each.bPushPullOnly);
			Loop.Taken = static_cast<float>(Source.Taken);
			Loop.Trains = Each.Trains.Num();
			Loop.AtDepot = Each.AtDepot;
			// What the loop carries of the item over all its slots.
			for (const FSTLoopSlot& Slot : Each.Slots)
			{
				const int32 ItemIndex = Slot.Items.IndexOfByKey(Source.Item);
				if (ItemIndex != INDEX_NONE && Slot.ItemRates.IsValidIndex(ItemIndex) && Slot.ItemRates[ItemIndex] > 0.0)
				{
					Loop.Rate = FMath::Max(Loop.Rate, 0.f) + static_cast<float>(Slot.ItemRates[ItemIndex]);
				}
			}
		}
	}
	Loops.Sort([](const FSTSourceView& A, const FSTSourceView& B) { return A.Taken > B.Taken; });
	return Loops;
}

TArray<FSTSourceView> ASTSubsystem::FindSuppliersOf(const AFGTrainStationIdentifier* Station, const AFGBuildableTrainPlatformCargo* Platform) const
{
	TArray<FSTSourceView> Rows;
	// One row per supplier and item: the slots taking the same item from it together.
	TMap<TPair<int32, UClass*>, int32> RowOf;
	for (const FSTFlow& Flow : mFlows)
	{
		const FSTDemand& Demand = mDemands[Flow.Demand];
		if (Demand.Station.Get() != Station || (Platform && Demand.Slots[Flow.Slot].Platform.Get() != Platform) || !mSuppliers.IsValidIndex(Flow.Supplier))
		{
			continue;
		}
		const TPair<int32, UClass*> Key(Flow.Supplier, Flow.Item.Get());
		if (const int32* Row = RowOf.Find(Key))
		{
			Rows[*Row].Taken += static_cast<float>(Flow.Taken);
			continue;
		}
		RowOf.Add(Key, Rows.Num());
		const FSTSupplier& Supplier = mSuppliers[Flow.Supplier];
		const FSTLoop* Push = Supplier.Distribution == ESTDistribution::Push ? FindPushLoop(Supplier.Station.Get()) : nullptr;
		FSTSourceView& Each = Rows.AddDefaulted_GetRef();
		Each.Station = Push ? Push->GetName() : STLayout::Name(Supplier.Station.Get());
		Each.Item = Flow.Item.Get();
		Each.Seconds = EstimateTravelSeconds(Supplier.Station.Get(), Station, Flow.bPushPull);
		Each.Rate = static_cast<float>(Supplier.Rate);
		Each.Taken = static_cast<float>(Flow.Taken);
	}
	Rows.Sort([](const FSTSourceView& A, const FSTSourceView& B) { return A.Taken > B.Taken; });
	return Rows;
}

void ASTSubsystem::FillTrainLayout(const FSTTrainState* State, FSTTrainView& View) const
{
	if (!State || !State->bManaged)
	{
		View.State = 0;
		return;
	}
	View.State = State->bHeld ? 3 : State->bDepot ? 5 : !State->bHasJob ? 4 : (State->bConsumerWait && State->bConsumerStanding) || State->bLineWait ? 6
		: State->Job.Kind == ESTJobKind::Loop ? 1 : 2;
	if (const FSTLoop* Loop = FindLoop(State->Loop))
	{
		View.Consumer = Loop->GetName();
		View.PatternTrains = Loop->Trains.Num();
		View.PatternTarget = Loop->Target;
		View.PatternAtDepot = Loop->AtDepot;
		View.Rate = static_cast<float>(Loop->Rate);
		View.RoundTrip = static_cast<float>(Loop->RoundTrip);
		View.Use = static_cast<float>(Loop->Use);
	}
	AFGTrain* Train = State->Train;
	const bool bDocked = IsValid(Train) && Train->IsDocked();
	const FSTJob& Job = State->Job;
	const FSTJobLeg* Here = State->bHasJob && Job.Legs.IsValidIndex(Job.Leg) ? &Job.Legs[Job.Leg] : nullptr;
	// The cars of its pattern in train order: the item each delivers on its loop (or carries).
	for (AFGFreightWagon* Car : STLayout::GetCars(Train))
	{
		UClass* Item = nullptr;
		if (State->bHasJob && Job.Legs.Num() > 0)
		{
			for (const FSTCarWork& Work : Job.Legs.Last().Work)
			{
				Item = Work.Car == Car ? Work.Item.Get() : Item;
			}
		}
		if (!Item)
		{
			for (const TPair<UClass*, int32>& Held : STLayout::GetCarCargo(Car))
			{
				Item = Held.Key;
			}
		}
		if (!Item)
		{
			continue;
		}
		FSTCarView& Each = View.Cars.AddDefaulted_GetRef();
		Each.Item = Item;
		Each.Amount = CountInCar(Car, Item);
		Each.Capacity = static_cast<int32>(STLayout::GetCarCapacity(Car, Item));
		Each.bFluid = STLayout::GetCargoType(Car) == EFreightCargoType::FCT_Liquid;
		Each.bActive = bDocked && Here && State->DockedStation.Get() == Here->Station.Get()
			&& Here->Work.ContainsByPredicate([Car](const FSTCarWork& Work) { return Work.Car == Car; });
	}
	for (int32 Leg = 0; State->bHasJob && Leg < Job.Legs.Num(); ++Leg)
	{
		const FSTJobLeg& Each = Job.Legs[Leg];
		FSTStopView& Stop = View.Stops.AddDefaulted_GetRef();
		Stop.Station = STLayout::Name(Each.Station.Get());
		Stop.Kind = Each.GetItems(true).Num() > 0 ? 0 : Each.GetItems(false).Num() > 0 ? 1 : 2;
		for (UClass* Item : Each.GetItems(Stop.Kind == 0))
		{
			Stop.Items.Add(Item);
		}
		Stop.bCurrent = Leg == Job.Leg;
		Stop.bDocked = Stop.bCurrent && bDocked && State->DockedStation.Get() == Each.Station.Get();
	}
	View.NextSeconds = SecondsToStop(*State);
}
