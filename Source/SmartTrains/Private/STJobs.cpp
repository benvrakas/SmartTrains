#include "Buildables/FGBuildableManufacturer.h"
#include "EngineUtils.h"
#include "Buildables/FGBuildableRailroadStation.h"
#include "Buildables/FGBuildableTrainPlatformCargo.h"
#include "FGFreightWagon.h"
#include "FGInventoryComponent.h"
#include "FGLocomotive.h"
#include "FGRailroadSubsystem.h"
#include "FGRailroadTimeTable.h"
#include "FGRailroadTrackConnectionComponent.h"
#include "RailroadNavigation.h"
#include "Buildables/FGBuildableRailroadTrack.h"
#include "Buildables/FGBuildableTrainPlatform.h"
#include "FGRecipe.h"
#include "FGTrain.h"
#include "FGTrainStationIdentifier.h"
#include "Resources/FGItemDescriptor.h"
#include "SmartTrains.h"
#include "STBridges.h"
#include "STLayout.h"
#include "STTravel.h"
#include "STServiceMath.h"
#include "STStationSetup.h"
#include "STSubsystem.h"

namespace
{
	// What one written stop is: station, rules and the cars that skip it.
	FString StopKey(const FTimeTableStop& Stop, const TArray<TObjectPtr<AFGRailroadVehicle>>& SkipCars)
	{
		const FTrainDockingRuleSet& Rules = Stop.DockingRuleSet;
		FString Key = FString::Printf(TEXT("%p|%d|%.1f|%d|%d|"), ToRawPtr(Stop.Station), static_cast<int32>(Rules.DockingDefinition), Rules.DockForDuration,
			Rules.IsDurationAndRule ? 1 : 0, Rules.IgnoreFullLoadUnloadIfTransferBlockedByFilters ? 1 : 0);
		for (const TSubclassOf<UFGItemDescriptor>& Item : Rules.LoadFilterDescriptors)
		{
			Key += FString::Printf(TEXT("L%p"), Item.Get());
		}
		for (const TSubclassOf<UFGItemDescriptor>& Item : Rules.UnloadFilterDescriptors)
		{
			Key += FString::Printf(TEXT("U%p"), Item.Get());
		}
		TArray<UPTRINT> Cars;
		for (const TObjectPtr<AFGRailroadVehicle>& Car : SkipCars)
		{
			Cars.Add(reinterpret_cast<UPTRINT>(Car.Get()));
		}
		Cars.Sort();
		for (const UPTRINT Car : Cars)
		{
			Key += FString::Printf(TEXT("S%llx"), static_cast<uint64>(Car));
		}
		return Key;
	}

	// Rules for a stop: only its items move, once, and the train goes on with what it has; with bWaitFull it leaves
	// only with full (loading) or empty (unloading) cars.
	FTrainDockingRuleSet MakeRules(const FSTJobLeg& Leg, bool bWaitFull)
	{
		FTrainDockingRuleSet Rules;
		// A car only moves its filtered items, so cargo kept for a later stop never counts against "fully".
		Rules.IgnoreFullLoadUnloadIfTransferBlockedByFilters = true;
		const TSubclassOf<UFGItemDescriptor> None = nullptr;
		for (UClass* Item : Leg.GetItems(true))
		{
			Rules.LoadFilterDescriptors.Add(Item);
		}
		for (UClass* Item : Leg.GetItems(false))
		{
			Rules.UnloadFilterDescriptors.Add(Item);
		}
		// An empty filter means everything to the game, so "nothing" is the none descriptor.
		if (Rules.LoadFilterDescriptors.Num() == 0)
		{
			Rules.LoadFilterDescriptors.Add(None);
		}
		if (Rules.UnloadFilterDescriptors.Num() == 0)
		{
			Rules.UnloadFilterDescriptors.Add(None);
		}
		Rules.DockForDuration = 0.f;
		const bool bWait = bWaitFull && Leg.HasWork();
		Rules.DockingDefinition = bWait ? ETrainDockingDefinition::TDD_FullyLoadUnload : ETrainDockingDefinition::TDD_LoadUnloadOnce;
		// With the wait, both the (zero) duration and the rule must hold.
		Rules.IsDurationAndRule = bWait;
		return Rules;
	}

	// One car's load or unload at a stop.
	FSTCarWork MakeWork(AFGFreightWagon* Car, UClass* Item, bool bLoad, int32 Amount, AFGBuildableTrainPlatformCargo* Platform)
	{
		FSTCarWork Work;
		Work.Car = Car;
		Work.Item = Item;
		Work.bLoad = bLoad;
		Work.PlannedAmount = Amount;
		Work.Platform = Platform;
		return Work;
	}

	// Picks the entry for the Rank-th of Count trains from Weights by largest remainder (STServiceMath::Split), in order.
	int32 PickByRank(const TArray<double>& Weights, int32 Count, int32 Rank)
	{
		const TArray<int32> Split = STServiceMath::Split(Weights, FMath::Max(Count, 1));
		int32 Seen = 0;
		for (int32 Index = 0; Index < Split.Num(); ++Index)
		{
			Seen += Split[Index];
			if (Rank < Seen)
			{
				return Index;
			}
		}
		// Fewer trains than entries, or a rank past the split: the largest weight.
		int32 Best = INDEX_NONE;
		for (int32 Index = 0; Index < Weights.Num(); ++Index)
		{
			Best = Weights[Index] > 0.0 && (Best == INDEX_NONE || Weights[Index] > Weights[Best]) ? Index : Best;
		}
		return Best;
	}
}

//~ Jobs

bool ASTSubsystem::MakeServiceJob(const FSTTrainState& State, const FSTService& Service, FSTJob& OutJob, FString& OutWhy) const
{
	OutJob = FSTJob();
	AFGTrain* Train = State.Train;
	TArray<AFGFreightWagon*> Cars;
	if (!FitsService(Train, Service, Cars, OutWhy))
	{
		return false;
	}
	// This train's rank on its service picks its item of an item group and its supplier where there are several, so the
	// service's trains share them by rate.
	const int32 Count = FMath::Max(1, Service.Trains.Num());
	const int32 Rank = FMath::Max(0, Service.Trains.IndexOfByKey(Train));
	TArray<UClass*> Carried;
	for (const FSTServiceSlot& Each : Service.Slots)
	{
		const int32 ItemIndex = Each.Items.Num() == 1 ? 0 : PickByRank(Each.ItemRates, Count, Rank);
		Carried.Add(Each.Items.IsValidIndex(ItemIndex) ? Each.Items[ItemIndex].Get() : nullptr);
	}
	TArray<FSTJobLeg> Legs;
	TArray<FString> Unused;
	if (Service.IsPush())
	{
		// Push: every car loads its item at the supplier, the anchor and last stop; each consumer on the round unloads,
		// from every car, what the platform beside it takes. A consumer this round's items don't serve is left out.
		FSTJobLeg Load;
		Load.Station = Service.GetAnchor();
		for (int32 Slot = 0; Slot < Service.Slots.Num(); ++Slot)
		{
			if (Carried[Slot])
			{
				Load.Work.Add(MakeWork(Cars[Slot], Carried[Slot], true, static_cast<int32>(STLayout::GetCarCapacity(Cars[Slot], Carried[Slot])), Service.Slots[Slot].Platform.Get()));
			}
		}
		for (const TWeakObjectPtr<AFGTrainStationIdentifier>& Consumer : Service.Round)
		{
			FSTJobLeg Unload;
			Unload.Station = Consumer.Get();
			FString Conflict;
			for (const FSTCarWork& Work : GetPushUnloads(Train, Service, Cars, Consumer.Get(), Conflict))
			{
				const int32 Slot = Cars.IndexOfByKey(Work.Car.Get());
				if (Carried.IsValidIndex(Slot) && Carried[Slot] == Work.Item.Get())
				{
					Unload.Work.Add(Work);
				}
			}
			if (Unload.HasWork())
			{
				Legs.Add(MoveTemp(Unload));
			}
		}
		if (Legs.Num() == 0)
		{
			OutWhy = TEXT("no consumer on its round takes the items its cars carry");
			return false;
		}
		Legs.Add(MoveTemp(Load));
	}
	else
	{
		// Pull: every car loads its item at a supplier and unloads at the consumer, the anchor and last stop.
		TMap<AFGTrainStationIdentifier*, FSTJobLeg> Pickups;
		TArray<AFGTrainStationIdentifier*> PickupOrder;
		FSTJobLeg Delivery;
		Delivery.Station = Service.GetAnchor();
		for (int32 Slot = 0; Slot < Service.Slots.Num(); ++Slot)
		{
			const FSTServiceSlot& Each = Service.Slots[Slot];
			AFGFreightWagon* Car = Cars[Slot];
			UClass* Item = Carried[Slot];
			if (!Item)
			{
				continue;
			}
			// Its suppliers by rate taken; this train takes one, or failing that any supplier of the item it fits at.
			TArray<int32> Suppliers;
			TArray<double> Taken;
			for (const FSTServiceSource& Source : Service.Sources)
			{
				if (Source.Item.Get() == Item)
				{
					Suppliers.Add(Source.Supplier);
					Taken.Add(Source.Taken);
				}
			}
			TArray<int32> Order;
			const int32 First = PickByRank(Taken, Count, Rank);
			if (Suppliers.IsValidIndex(First))
			{
				Order.Add(Suppliers[First]);
			}
			for (const int32 Supplier : Suppliers)
			{
				Order.AddUnique(Supplier);
			}
			AFGTrainStationIdentifier* From = nullptr;
			AFGBuildableTrainPlatformCargo* FromPlatform = nullptr;
			for (const int32 Supplier : Order)
			{
				AFGTrainStationIdentifier* Station = mSuppliers.IsValidIndex(Supplier) ? mSuppliers[Supplier].Station.Get() : nullptr;
				const TArray<TArray<AFGRailroadVehicle*>> Maps = Station ? GetDockMaps(Train, Station) : TArray<TArray<AFGRailroadVehicle*>>();
				const int32 Position = Maps.Num() > 0 ? Maps[0].IndexOfByKey(Car) : INDEX_NONE;
				const TArray<AFGBuildableTrainPlatform*> Platforms = STLayout::GetPlatforms(Station ? Station->GetStation() : nullptr);
				AFGBuildableTrainPlatformCargo* Cargo = Platforms.IsValidIndex(Position) ? Cast<AFGBuildableTrainPlatformCargo>(Platforms[Position]) : nullptr;
				const FSTPlatformConfig* Config = FindPlatformConfig(Cargo);
				// A Push platform's cargo is its own push service's.
				if (Config && Config->Role == ESTRole::Supply && Config->Distribution == ESTDistribution::Pull && Config->FindRule(Item))
				{
					From = Station;
					FromPlatform = Cargo;
					break;
				}
			}
			if (!From)
			{
				Unused.Add(FString::Printf(TEXT("car %d (%s: no supplier where it stands beside a platform of it)"), STLayout::GetCars(Train).IndexOfByKey(Car) + 1, *STNames::Item(Item)));
				continue;
			}
			if (!Pickups.Contains(From))
			{
				Pickups.Add(From).Station = From;
				PickupOrder.Add(From);
			}
			const int32 Amount = static_cast<int32>(STLayout::GetCarCapacity(Car, Item));
			Pickups[From].Work.Add(MakeWork(Car, Item, true, Amount, FromPlatform));
			const TArray<AFGBuildableTrainPlatform*> Here = STLayout::GetPlatforms(Delivery.Station ? Delivery.Station->GetStation() : nullptr);
			Delivery.Work.Add(MakeWork(Car, Item, false, Amount, Here.IsValidIndex(Each.Index) ? Cast<AFGBuildableTrainPlatformCargo>(Here[Each.Index]) : nullptr));
		}
		if (PickupOrder.Num() == 0)
		{
			OutWhy = Unused.Num() > 0 ? FString::Printf(TEXT("no car can load: %s"), *FString::Join(Unused, TEXT("; "))) : FString(TEXT("no supplier for its pattern"));
			return false;
		}
		// The pickups in the order of the shortest round from the consumer and back.
		for (AFGTrainStationIdentifier* Station : OrderStops(Delivery.Station.Get(), PickupOrder, IsPushPull(Train)))
		{
			Legs.Add(Pickups[Station]);
		}
		Legs.Add(MoveTemp(Delivery));
	}
	// Every car that doesn't work at a stop skips it.
	const TArray<AFGFreightWagon*> All = STLayout::GetCars(Train);
	for (FSTJobLeg& Leg : Legs)
	{
		for (AFGFreightWagon* Car : All)
		{
			if (!Leg.Work.ContainsByPredicate([Car](const FSTCarWork& Work) { return Work.Car == Car; }))
			{
				Leg.SkipCars.Add(Car);
			}
		}
	}
	OutJob.Legs = MoveTemp(Legs);
	OutJob.Kind = ESTJobKind::Loop;
	OutJob.AnchorStation = Service.GetAnchor();
	OutJob.Loop = Service.GetKey();
	OutJob.Summary = SummarizeLegs(OutJob.Legs);
	OutWhy = Unused.Num() > 0 ? FString::Printf(TEXT("unused: %s"), *FString::Join(Unused, TEXT("; "))) : FString();
	return true;
}

TArray<FSTCarWork> ASTSubsystem::GetPushUnloads(const AFGTrain* Train, const FSTService& Service, const TArray<AFGFreightWagon*>& Cars, AFGTrainStationIdentifier* Consumer,
	FString& OutConflict) const
{
	OutConflict.Reset();
	TArray<FSTCarWork> Unloads;
	const TArray<TArray<AFGRailroadVehicle*>> Maps = Consumer ? GetDockMaps(Train, Consumer) : TArray<TArray<AFGRailroadVehicle*>>();
	if (Maps.Num() == 0)
	{
		return Unloads;
	}
	const TArray<AFGBuildableTrainPlatform*> Platforms = STLayout::GetPlatforms(Consumer->GetStation());
	// The slots whose cars stand beside a Demand platform there, and where.
	TArray<TPair<int32, int32>> Beside;
	for (int32 Slot = 0; Slot < Service.Slots.Num() && Slot < Cars.Num(); ++Slot)
	{
		const int32 Position = Maps[0].IndexOfByKey(Cars[Slot]);
		AFGBuildableTrainPlatformCargo* Cargo = Platforms.IsValidIndex(Position) ? Cast<AFGBuildableTrainPlatformCargo>(Platforms[Position]) : nullptr;
		const FSTPlatformConfig* Config = FindPlatformConfig(Cargo);
		if (!Config || Config->Role != ESTRole::Demand)
		{
			continue;
		}
		Beside.Emplace(Slot, Position);
		for (const TWeakObjectPtr<UClass>& Item : Service.Slots[Slot].Items)
		{
			if (Item.Get() && Config->FindRule(Item.Get()) && STLayout::ItemFitsCargoType(Item.Get(), STLayout::GetPlatformCargoType(Cargo)))
			{
				Unloads.Add(MakeWork(Cars[Slot], Item.Get(), false, static_cast<int32>(STLayout::GetCarCapacity(Cars[Slot], Item.Get())), Cargo));
			}
		}
	}
	// Without Freight Car Control no car skips the stop: the game unloads an item unloaded there from every car beside a
	// Demand platform, also into one that doesn't take it.
	if (IsFccAvailable())
	{
		return Unloads;
	}
	for (const TPair<int32, int32>& Each : Beside)
	{
		AFGFreightWagon* Car = Cars[Each.Key];
		for (const TWeakObjectPtr<UClass>& Item : Service.Slots[Each.Key].Items)
		{
			const bool bUnloadedHere = Unloads.ContainsByPredicate([&Item](const FSTCarWork& Work) { return Work.Item.Get() == Item.Get(); });
			const bool bHere = Unloads.ContainsByPredicate([&Item, Car](const FSTCarWork& Work) { return Work.Car == Car && Work.Item.Get() == Item.Get(); });
			if (bUnloadedHere && !bHere)
			{
				OutConflict = FString::Printf(TEXT("without Freight Car Control car %d would unload %s at %s into platform %d, which doesn't take it"),
					STLayout::GetCars(Train).IndexOfByKey(Car) + 1, *STNames::Item(Item.Get()), *STLayout::Name(Consumer), Each.Value + 1);
				return Unloads;
			}
		}
	}
	return Unloads;
}

bool ASTSubsystem::HoldsOtherCargo(const FSTTrainState& State, const FSTJob& Service) const
{
	for (AFGFreightWagon* Car : STLayout::GetCars(State.Train))
	{
		for (const TPair<UClass*, int32>& Held : STLayout::GetCarCargo(Car))
		{
			const bool bCarried = Service.Legs.ContainsByPredicate([&](const FSTJobLeg& Leg)
			{
				return Leg.Work.ContainsByPredicate([&](const FSTCarWork& Work) { return Work.Car == Car && Work.Item == Held.Key; });
			});
			if (!bCarried)
			{
				return true;
			}
		}
	}
	return false;
}

bool ASTSubsystem::MakeUnloadJob(const FSTTrainState& State, AFGTrainStationIdentifier* Station, ESTJobKind Kind, const FSTJob& Keep, FSTJob& OutJob) const
{
	OutJob = FSTJob();
	AFGTrain* Train = State.Train;
	if (!Station || !CanServe(Train, Station))
	{
		return false;
	}
	const TArray<TArray<AFGRailroadVehicle*>> Maps = GetDockMaps(Train, Station);
	if (Maps.Num() == 0)
	{
		return false;
	}
	const TArray<AFGBuildableTrainPlatform*> Platforms = STLayout::GetPlatforms(Station->GetStation());
	FSTJobLeg Leg;
	Leg.Station = Station;
	for (AFGFreightWagon* Car : STLayout::GetCars(Train))
	{
		const int32 Position = Maps[0].IndexOfByKey(Car);
		AFGBuildableTrainPlatformCargo* Cargo = Platforms.IsValidIndex(Position) ? Cast<AFGBuildableTrainPlatformCargo>(Platforms[Position]) : nullptr;
		const FSTPlatformConfig* Config = FindPlatformConfig(Cargo);
		if (!Config || Config->Role != (Kind == ESTJobKind::Sink ? ESTRole::Sink : ESTRole::Demand))
		{
			continue;
		}
		for (const TPair<UClass*, int32>& Held : STLayout::GetCarCargo(Car))
		{
			const bool bKept = Keep.Legs.ContainsByPredicate([&](const FSTJobLeg& Each)
			{
				return Each.Work.ContainsByPredicate([&](const FSTCarWork& Work) { return Work.Car == Car && Work.Item == Held.Key; });
			});
			// A Sink deletes the cargo (OnDocked), so any platform takes items and fluids alike.
			const bool bFits = Kind == ESTJobKind::Sink || STLayout::ItemFitsCargoType(Held.Key, STLayout::GetPlatformCargoType(Cargo));
			if (!bKept && Config->FindRule(Held.Key) && bFits)
			{
				Leg.Work.Add(MakeWork(Car, Held.Key, false, Held.Value, Cargo));
			}
		}
	}
	if (!Leg.HasWork())
	{
		return false;
	}
	for (AFGFreightWagon* Car : STLayout::GetCars(Train))
	{
		if (!Leg.Work.ContainsByPredicate([Car](const FSTCarWork& Work) { return Work.Car == Car; }))
		{
			Leg.SkipCars.Add(Car);
		}
	}
	OutJob.Legs.Add(MoveTemp(Leg));
	OutJob.Kind = Kind;
	OutJob.AnchorStation = Station;
	OutJob.Summary = FString::Printf(TEXT("%s %s"), Kind == ESTJobKind::Sink ? TEXT("to sink at") : TEXT("deliver what it holds at"), *STLayout::Name(Station));
	return true;
}

bool ASTSubsystem::HasSinkStation(const FSTTrainState& State, const FSTJob& Keep) const
{
	for (const FSTPlatformConfig& Config : mPlatforms)
	{
		AFGTrainStationIdentifier* Station = IsValid(Config.Platform) && Config.Role == ESTRole::Sink ? STLayout::GetIdentifier(STLayout::FindStation(Config.Platform)) : nullptr;
		FSTJob Job;
		if (Station && MakeUnloadJob(State, Station, ESTJobKind::Sink, Keep, Job))
		{
			return true;
		}
	}
	return false;
}

AFGTrainStationIdentifier* ASTSubsystem::FindSinkStation(const FSTTrainState& State, const FSTJob& Keep) const
{
	AFGTrainStationIdentifier* Best = nullptr;
	float BestTravel = TNumericLimits<float>::Max();
	TSet<AFGTrainStationIdentifier*> Tried;
	for (const FSTPlatformConfig& Config : mPlatforms)
	{
		AFGTrainStationIdentifier* Station = IsValid(Config.Platform) && Config.Role == ESTRole::Sink ? STLayout::GetIdentifier(STLayout::FindStation(Config.Platform)) : nullptr;
		bool bTried = false;
		Tried.Add(Station, &bTried);
		if (!Station || bTried || State.ClearTried.Contains(Station) || State.HasJustLeft(Station))
		{
			continue;
		}
		FSTJob Job;
		if (!MakeUnloadJob(State, Station, ESTJobKind::Sink, Keep, Job))
		{
			continue;
		}
		// One train per Sink at a time: another heading there or docked there takes it, for as long as the Sink delay; one
		// that hasn't finished there by then (held up on the way) no longer keeps every other train from it.
		const double Hold = 60.0 * mSettings.SinkAfterMinutes;
		const bool bTaken = mTrains.ContainsByPredicate([this, &State, Station, Hold](const FSTTrainState& Other)
		{
			return &Other != &State && Other.bManaged && Other.bHasJob && Other.Job.Kind == ESTJobKind::Sink && Other.Job.AnchorStation.Get() == Station
				&& Now() - Other.Job.StartedAt < Hold;
		});
		if (bTaken)
		{
			continue;
		}
		const float Travel = State.LastStation ? EstimateTravelSeconds(State.LastStation.Get(), Station, IsPushPull(State.Train)) : 0.f;
		// Only a Sink the game can drive it to from where it is now.
		if (Travel >= 0.f && Travel < BestTravel && CanReachNow(State.Train, Station))
		{
			BestTravel = Travel;
			Best = Station;
		}
	}
	return Best;
}

void ASTSubsystem::UpdateTrainJob(FSTTrainState& State, ESTJobKind After)
{
	AFGTrain* Train = State.Train;
	if (!State.bManaged || !IsValid(Train) || State.bHeld || (Train->IsPlayerDriven() && !Train->IsSelfDrivingEnabled()))
	{
		return;
	}
	// Switching patterns: a delivery or Sink trip under way runs to its end, where FinishJob picks what comes next:
	// re-picked on every check, the nearest consumer changed as the train moved and its timetable with it
	// (Docs/Architecture.md, "Switching patterns"). Unless it can't finish: no way there from its last station or for the
	// game from where it is, it just left that station, the game can't drive it there (a self-driving error lasting a
	// minute), or it has run longer than the Sink delay. Then that
	// station counts as tried and the next is picked as when a delivery ends (on 2026-12-03 one such delivery stood 15 h
	// and held up 46 trains). Only errors about the way to the station count: a long wait at a signal is traffic (Auto
	// Trains holding it), and no power is the network's, not the station's.
	if (State.bHasJob && State.Job.Kind != ESTJobKind::Loop)
	{
		AFGTrainStationIdentifier* Target = State.Job.AnchorStation.Get();
		const float Travel = State.LastStation && Target ? EstimateTravelSeconds(State.LastStation.Get(), Target, IsPushPull(Train)) : 0.f;
		const bool bNoWay = Travel < 0.f || !CanReachNow(Train, Target);
		const ESelfDrivingLocomotiveError Error = static_cast<ESelfDrivingLocomotiveError>(State.SelfDrivingError);
		const bool bWayError = Error == ESelfDrivingLocomotiveError::SDLE_NoPath || Error == ESelfDrivingLocomotiveError::SDLE_InvalidNextStop
			|| Error == ESelfDrivingLocomotiveError::SDLE_InvalidLocomotivePlacement;
		const bool bCantDrive = bWayError && Now() - State.SelfDrivingErrorSince >= 60.0;
		const double Age = Now() - State.Job.StartedAt;
		const bool bTooLong = Age >= 60.0 * mSettings.SinkAfterMinutes;
		const bool bBehind = State.HasJustLeft(Target);
		if (!bNoWay && !bBehind && !bCantDrive && !bTooLong)
		{
			return;
		}
		const FString Reason = bNoWay ? FString(TEXT("no way there from where it is"))
			: bBehind ? FString(TEXT("it just left that station"))
			: bCantDrive ? FString::Printf(TEXT("the game can't drive it there (%s)"), *StaticEnum<ESelfDrivingLocomotiveError>()->GetNameStringByValue(State.SelfDrivingError))
			: FString(TEXT("it took longer than the Sink delay"));
		UE_LOG(LogSmartTrains, Warning, TEXT("SERVICE %s: gives up its %s to %s after %.0f s: %s"), *STLayout::Name(Train),
			State.Job.Kind == ESTJobKind::Sink ? TEXT("Sink trip") : TEXT("delivery"), *STLayout::Name(Target), Age, *Reason);
		if (Target)
		{
			State.ClearTried.Add(Target);
		}
		EndJob(State, *FString::Printf(TEXT("given up: %s"), *Reason));
		After = ESTJobKind::Deliver;
	}
	const FSTService* Assigned = FindService(State.Loop);
	// At a depot signal while its service is still its own; given another service (or none), back on the line first.
	if (State.bDepot)
	{
		if (Assigned && Assigned->Trains.Contains(Train))
		{
			CheckDepotDrive(State);
			return;
		}
		WakeFromDepot(State, Assigned ? TEXT("it serves another consumer now") : TEXT("its consumer has no service any more"));
	}
	FSTJob Service;
	FString Why;
	if (!Assigned || !MakeServiceJob(State, *Assigned, Service, Why))
	{
		const FString Reason = Assigned ? Why : State.IdleReason;
		if (State.bHasJob)
		{
			EndJob(State, *Reason);
		}
		StopAtStation(State, *Reason);
		State.IdleReason = Reason;
		return;
	}
	// The same service as it runs: nothing to do.
	auto SameLegs = [](const FSTJob& A, const FSTJob& B)
	{
		if (A.Legs.Num() != B.Legs.Num())
		{
			return false;
		}
		for (int32 Leg = 0; Leg < A.Legs.Num(); ++Leg)
		{
			const FSTJobLeg& X = A.Legs[Leg];
			const FSTJobLeg& Y = B.Legs[Leg];
			// A stop made at another station on one line is still the service's stop (Docs/Architecture.md, "One line").
			if (X.GetPlannedStation() != Y.Station || X.Work.Num() != Y.Work.Num() || X.SkipCars != Y.SkipCars)
			{
				return false;
			}
			for (int32 Work = 0; Work < X.Work.Num(); ++Work)
			{
				if (X.Work[Work].Car != Y.Work[Work].Car || X.Work[Work].Item != Y.Work[Work].Item || X.Work[Work].bLoad != Y.Work[Work].bLoad)
				{
					return false;
				}
			}
		}
		return true;
	};
	if (State.bHasJob && State.Job.Kind == ESTJobKind::Loop && SameLegs(State.Job, Service))
	{
		return;
	}
	// Cargo its new service doesn't carry in that car goes first (Docs/Architecture.md, "Switching patterns"): it unloads
	// at consumers that take it, its old one first, and only after the Sink delay (or when no consumer takes it) at a Sink
	// no other train is heading to. It never queues for a Sink.
	if (After != ESTJobKind::Sink && HoldsOtherCargo(State, Service))
	{
		if (State.ClearingSince < 0.0)
		{
			State.ClearingSince = Now();
			State.ClearTried.Reset();
		}
		AFGTrainStationIdentifier* Old = State.bHasJob && State.Job.Kind == ESTJobKind::Loop ? State.Job.AnchorStation.Get() : nullptr;
		if (After == ESTJobKind::Deliver && State.Job.AnchorStation)
		{
			State.ClearTried.Add(State.Job.AnchorStation.Get());
		}
		FSTJob Unload;
		// A consumer that takes some of it and that it hasn't tried yet: its old consumer, else the nearest other. Whether
		// one has room shows only once there, so each gets one try; then the Sink.
		if (!Old || State.ClearTried.Contains(Old) || State.HasJustLeft(Old) || !MakeUnloadJob(State, Old, ESTJobKind::Deliver, Service, Unload) || !CanReachNow(Train, Old))
		{
			float Best = TNumericLimits<float>::Max();
			for (const FSTDemand& Each : mDemands)
			{
				FSTJob Job;
				const float Travel = State.LastStation ? EstimateTravelSeconds(State.LastStation.Get(), Each.Station.Get(), IsPushPull(Train)) : 0.f;
				if (!State.ClearTried.Contains(Each.Station) && !State.HasJustLeft(Each.Station.Get()) && Travel >= 0.f && Travel < Best
					&& MakeUnloadJob(State, Each.Station.Get(), ESTJobKind::Deliver, Service, Job) && CanReachNow(Train, Each.Station.Get()))
				{
					Best = Travel;
					Unload = MoveTemp(Job);
				}
			}
		}
		const double Clearing = Now() - State.ClearingSince;
		const bool bSinkDue = Unload.Legs.Num() == 0 || Clearing >= 60.0 * mSettings.SinkAfterMinutes;
		FSTJob ToSink;
		AFGTrainStationIdentifier* Sink = bSinkDue ? FindSinkStation(State, Service) : nullptr;
		if (Sink && MakeUnloadJob(State, Sink, ESTJobKind::Sink, Service, ToSink))
		{
			ToSink.Id = mNextJobId++;
			ToSink.StartedAt = Now();
			ToSink.LegStartedAt = ToSink.StartedAt;
			CommitJob(State, MoveTemp(ToSink), FString::Printf(TEXT("%s: switching patterns to %s; after %.0f min, what no consumer took goes to a sink (%s)"),
				*STLayout::Name(Train), *Assigned->GetName(), Clearing / 60.0, *ToSink.Summary));
			return;
		}
		if (Unload.Legs.Num() > 0)
		{
			Unload.Id = mNextJobId++;
			Unload.StartedAt = Now();
			Unload.LegStartedAt = Unload.StartedAt;
			CommitJob(State, MoveTemp(Unload), FString::Printf(TEXT("%s: switching patterns to %s; %s first%s"), *STLayout::Name(Train),
				*Assigned->GetName(), *Unload.Summary, bSinkDue ? TEXT(" (every Sink taken)") : TEXT("")));
			return;
		}
		if (HasSinkStation(State, Service))
		{
			// Every Sink it fits is taken and no consumer takes its cargo: it starts its service with it and tries again
			// after each round, so it never stands on the line waiting.
			UE_LOG(LogSmartTrains, Log, TEXT("SERVICE %s: every Sink for its leftover cargo is taken; it starts its service with it and tries again after each round"),
				*STLayout::Name(Train));
		}
		else
		{
			UE_LOG(LogSmartTrains, Warning, TEXT("SERVICE %s: holds cargo its new service doesn't carry and no consumer or Sink platform takes it now; it starts its service with it and tries again after each round (/st emptycars clears it)"),
				*STLayout::Name(Train));
		}
	}
	else
	{
		State.ClearingSince = -1.0;
		State.ClearTried.Reset();
	}
	// Where it starts: holding its service's cargo (back from a depot signal full, or loaded when the service was given),
	// at the first stop that unloads some of it; else at the first stop that loads.
	{
		const int32 Unload = Service.Legs.IndexOfByPredicate([](const FSTJobLeg& Leg)
		{
			return Leg.Work.ContainsByPredicate([](const FSTCarWork& Work) { return !Work.bLoad && CountInCar(Work.Car, Work.Item) > 0; });
		});
		Service.Leg = FMath::Max(0, Unload != INDEX_NONE ? Unload : Service.GetFirstLeg(true));
	}
	// The pattern its cars carry on the service: what they load or unload at its anchor, the last stop.
	State.CarSets.Reset();
	for (AFGFreightWagon* Car : STLayout::GetCars(Train))
	{
		FSTCarItems& Items = State.CarSets.AddDefaulted_GetRef();
		for (const FSTCarWork& Work : Service.Legs.Last().Work)
		{
			if (Work.Car == Car)
			{
				Items.Items.AddUnique(Work.Item);
			}
		}
	}
	Service.Id = mNextJobId++;
	Service.StartedAt = Now();
	Service.LegStartedAt = Service.StartedAt;
	State.IdleReason = Why;
	CommitJob(State, MoveTemp(Service), FString::Printf(TEXT("%s: service %s%s"), *STLayout::Name(Train), *Service.Summary, Why.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" (%s)"), *Why)));
}

void ASTSubsystem::CommitJob(FSTTrainState& State, FSTJob&& Job, const FString& Line)
{
	if (mSettings.bObserveOnly)
	{
		FString& Last = mObserved.FindOrAdd(State.Train.Get());
		if (Last != Job.Summary)
		{
			Last = Job.Summary;
			UE_LOG(LogSmartTrains, Log, TEXT("WOULD JOB %s"), *Line);
		}
		return;
	}
	if (State.bHasJob)
	{
		UE_LOG(LogSmartTrains, Log, TEXT("JOB %d %s replaced: %s"), State.Job.Id, *STLayout::Name(State.Train), *State.Job.Summary);
	}
	// Docked at a stop of the new job: that stop is the one it is at, so the job goes on from the next.
	if (State.Train->IsDocked() && State.DockedStation.IsValid())
	{
		const int32 Here = Job.Legs.IndexOfByPredicate([&State](const FSTJobLeg& Leg) { return Leg.Station == State.DockedStation.Get(); });
		if (Here != INDEX_NONE)
		{
			Job.Leg = Here;
		}
	}
	State.Job = MoveTemp(Job);
	State.bHasJob = true;
	State.bStopAtStation = false;
	UE_LOG(LogSmartTrains, Log, TEXT("JOB %d %s"), State.Job.Id, *Line);
	WriteJob(State, TEXT("new job"));
}

void ASTSubsystem::WriteJob(FSTTrainState& State, const TCHAR* Why)
{
	AFGTrain* Train = State.Train;
	if (!IsValid(Train) || mSettings.bObserveOnly || !State.bHasJob || State.Job.Legs.Num() == 0)
	{
		return;
	}
	// Stops whose station was dismantled are left out; with none left the job ends.
	for (int32 Leg = State.Job.Legs.Num() - 1; Leg >= 0; --Leg)
	{
		if (!IsValid(State.Job.Legs[Leg].Station) || !State.Job.Legs[Leg].Station->GetStation())
		{
			UE_LOG(LogSmartTrains, Warning, TEXT("%s job %d: a stop's station is gone; left out"), *STLayout::Name(Train), State.Job.Id);
			State.Job.Legs.RemoveAt(Leg);
			State.Job.Leg = Leg < State.Job.Leg ? State.Job.Leg - 1 : State.Job.Leg;
		}
	}
	if (State.Job.Legs.Num() == 0)
	{
		State.bHasJob = false;
		State.Phase = ESTTrainPhase::Idle;
		State.WrittenStations.Reset();
		bCheckSoon = true;
		return;
	}
	State.Job.Leg = FMath::Clamp(State.Job.Leg, 0, State.Job.Legs.Num() - 1);
	AFGRailroadTimeTable* TimeTable = Train->GetTimeTable();
	if (!TimeTable)
	{
		TimeTable = Train->NewTimeTable();
	}
	if (!TimeTable)
	{
		UE_LOG(LogSmartTrains, Error, TEXT("%s: no timetable could be made; job %d dropped"), *STLayout::Name(Train), State.Job.Id);
		State.bHasJob = false;
		return;
	}
	// A service whose current stop is the station the train just left (given just after it left its consumer still holding
	// cargo, it starts at that consumer) starts at the next stop at another station instead.
	if (State.Job.Kind == ESTJobKind::Loop && State.HasJustLeft(State.Job.Legs[State.Job.Leg].Station))
	{
		AFGTrainStationIdentifier* Behind = State.Job.Legs[State.Job.Leg].Station;
		for (int32 Step = 1; Step < State.Job.Legs.Num(); ++Step)
		{
			const int32 Next = (State.Job.Leg + Step) % State.Job.Legs.Num();
			if (State.Job.Legs[Next].Station != Behind)
			{
				UE_LOG(LogSmartTrains, Log, TEXT("SERVICE %s: just left %s; job %d starts at stop %d of %d, %s (%s)"),
					*STLayout::Name(Train), *STLayout::Name(Behind), State.Job.Id, Next + 1, State.Job.Legs.Num(), *STLayout::Name(State.Job.Legs[Next].Station), Why);
				State.Job.Leg = Next;
				State.Job.LegStartedAt = Now();
				break;
			}
		}
	}
	// The stops from the one it drives to next. Docked at its current leg, that is the following one: the game moved its
	// timetable on when it docked (Docs/Architecture.md, "Timetables"). A service writes all its stops, which the
	// timetable repeats; other jobs only the ones left.
	const bool bDockedHere = Train->IsDocked() && State.DockedStation.Get() == State.Job.Legs[State.Job.Leg].Station;
	const int32 Count = State.Job.Legs.Num();
	const int32 Start = bDockedHere ? State.Job.Leg + 1 : State.Job.Leg;
	TArray<int32> Order;
	if (State.Job.Kind == ESTJobKind::Loop)
	{
		for (int32 Offset = 0; Offset < Count; ++Offset)
		{
			Order.Add((Start + Offset) % Count);
		}
	}
	else
	{
		for (int32 Index = Start; Index < Count; ++Index)
		{
			Order.Add(Index);
		}
	}
	if (Order.Num() == 0)
	{
		// Docked at the last stop of a one-off job: nothing left to write; it ends when it leaves.
		return;
	}
	TArray<FTimeTableStop> Stops;
	TArray<int32> SkipStops;
	TArray<AFGRailroadVehicle*> SkipVehicles;
	TArray<FString> Keys;
	for (const int32 Index : Order)
	{
		const FSTJobLeg& Leg = State.Job.Legs[Index];
		FTimeTableStop& Stop = Stops.AddDefaulted_GetRef();
		Stop.Station = Leg.Station;
		// Wait for full cars: a service's stops that load wait for full cars, and its anchor for full or empty ones; a push
		// service's consumers don't, as a car may serve several.
		const bool bWaitFull = mSettings.bWaitForFullCars && State.Job.Kind == ESTJobKind::Loop
			&& (Index == Count - 1 || Leg.Work.ContainsByPredicate([](const FSTCarWork& Work) { return Work.bLoad; }));
		Stop.DockingRuleSet = MakeRules(Leg, bWaitFull);
		for (AFGRailroadVehicle* Car : Leg.SkipCars)
		{
			SkipStops.Add(Stops.Num() - 1);
			SkipVehicles.Add(Car);
		}
		Keys.Add(StopKey(Stop, Leg.SkipCars));
	}
	// The same stops it already drives: rewriting would only make the game (and Auto Trains) plan its route again.
	if (Train->IsSelfDrivingEnabled() && State.WrittenStopKeys == Keys && TimeTable->GetNumStops() == Keys.Num())
	{
		UE_LOG(LogSmartTrains, Verbose, TEXT("WRITE %s job %d: timetable already has these %d stops; not rewritten (%s)"), *STLayout::Name(Train), State.Job.Id, Keys.Num(), Why);
		State.Phase = ESTTrainPhase::Working;
		UpdateTrainName(State);
		return;
	}
	State.WrittenStations.Reset();
	for (const FTimeTableStop& Stop : Stops)
	{
		State.WrittenStations.Add(Stop.Station);
	}
	State.WrittenStopKeys = Keys;
	bool bByFcc = false;
	if (IsFccAvailable())
	{
		bByFcc = STFcc::SetStops(GetWorld(), TimeTable, Stops, SkipStops, SkipVehicles, TEXT("SmartTrains"));
		if (!bByFcc)
		{
			UE_LOG(LogSmartTrains, Warning, TEXT("%s: Freight Car Control's ExternalSetStops failed; writing the timetable without car rules"), *STLayout::Name(Train));
		}
	}
	if (!bByFcc)
	{
		if (SkipVehicles.Num() > 0)
		{
			UE_LOG(LogSmartTrains, Warning, TEXT("%s: job %d needs %d cars to skip but Freight Car Control isn't available"), *STLayout::Name(Train), State.Job.Id, SkipVehicles.Num());
		}
		TimeTable->SetStops(Stops);
	}
	TimeTable->SetCurrentStop(0);
	if (!Train->IsSelfDrivingEnabled() && !State.bHeld && !State.bLineWait)
	{
		Train->SetSelfDrivingEnabled(true);
	}
	// Standing in its first stop's station, ready to dock: it docks where it stands (the game doesn't dock a train already
	// standing in the station it drives to; Docs/Architecture.md, "Docking in place").
	if (!Train->IsDocked() && Train->GetDockingState() == ETrainDockingState::TDS_ReadyToDock && STLayout::IsTrainAt(Train, Stops[0].Station))
	{
		Train->Dock();
		UE_LOG(LogSmartTrains, Log, TEXT("DOCK %s at %s: docks where it stands for job %d (docking state now %d)"), *STLayout::Name(Train), *STLayout::Name(Stops[0].Station),
			State.Job.Id, static_cast<int32>(Train->GetDockingState()));
	}
	State.Phase = ESTTrainPhase::Working;
	State.LastCommandAt = Now();
	FString Listed;
	for (const FTimeTableStop& Stop : Stops)
	{
		Listed += (Listed.IsEmpty() ? TEXT("") : TEXT(", ")) + STLayout::Name(Stop.Station);
	}
	UE_LOG(LogSmartTrains, Log, TEXT("WRITE %s job %d: [%s]%s, %d skipped cars (%s)"), *STLayout::Name(Train), State.Job.Id, *Listed,
		bByFcc ? TEXT(" through Freight Car Control") : TEXT(""), SkipVehicles.Num(), Why);
	STAt::TimeTableChanged(GetWorld(), Train);
	UpdateTrainName(State);
}

void ASTSubsystem::FinishJob(FSTTrainState& State)
{
	const FSTJob Done = State.Job;
	UE_LOG(LogSmartTrains, Log, TEXT("JOB %d %s DONE: %s in %.0f s, moved %d"), Done.Id, *STLayout::Name(State.Train), *Done.Summary, Now() - Done.StartedAt,
		Done.Legs.Num() > 0 ? Done.Legs.Last().GetMoved(false) : 0);
	State.bHasJob = false;
	State.Phase = ESTTrainPhase::Idle;
	UpdateTrainJob(State, Done.Kind);
}

void ASTSubsystem::StopAtStation(FSTTrainState& State, const TCHAR* Why)
{
	AFGTrain* Train = State.Train;
	if (!IsValid(Train) || State.Phase == ESTTrainPhase::Parked)
	{
		return;
	}
	// Docked, or with no station to drive to: it stops here. Otherwise it drives on and stops when it docks (OnDocked),
	// never out on the line, where it would stand in other trains' way.
	const AFGRailroadTimeTable* TimeTable = Train->GetTimeTable();
	if (Train->IsDocked() || !TimeTable || TimeTable->GetNumStops() == 0)
	{
		Park(State, Why);
		return;
	}
	if (!State.bStopAtStation)
	{
		State.bStopAtStation = true;
		UE_LOG(LogSmartTrains, Log, TEXT("%s: no service (%s); it stops at the next station it docks at"), *STLayout::Name(Train), Why);
	}
}

void ASTSubsystem::Park(FSTTrainState& State, const TCHAR* Why)
{
	AFGTrain* Train = State.Train;
	if (!IsValid(Train) || mSettings.bObserveOnly)
	{
		return;
	}
	State.Phase = ESTTrainPhase::Parked;
	State.bHasJob = false;
	if (Train->IsSelfDrivingEnabled())
	{
		Train->SetSelfDrivingEnabled(false);
	}
	UE_LOG(LogSmartTrains, Log, TEXT("PARK %s at %s (%s)"), *STLayout::Name(Train), *STLayout::Name(State.LastStation.Get()), Why);
	UpdateTrainName(State);
}

bool ASTSubsystem::CanServe(const AFGTrain* Train, const AFGTrainStationIdentifier* Station) const
{
	const AFGBuildableRailroadStation* Building = Station ? Station->GetStation() : nullptr;
	return Building && IsValid(Train) && Building->GetTrackGraphID() == Train->GetTrackGraphID();
}

FString ASTSubsystem::SummarizeLegs(const TArray<FSTJobLeg>& Legs)
{
	TArray<FString> Items;
	TArray<FString> Stations;
	for (const FSTJobLeg& Leg : Legs)
	{
		for (const FSTCarWork& Work : Leg.Work)
		{
			Items.AddUnique(STNames::Item(Work.Item));
		}
		Stations.Add(STLayout::Name(Leg.Station.Get()));
	}
	return FString::Printf(TEXT("%s: %s"), *FString::Join(Items, TEXT(", ")), *FString::Join(Stations, TEXT(" -> ")));
}

//~ Fit model

TArray<TArray<AFGRailroadVehicle*>> ASTSubsystem::GetDockMaps(const AFGTrain* Train, const AFGTrainStationIdentifier* Station, bool* bLearned) const
{
	TArray<TArray<AFGRailroadVehicle*>> Learned;
	TArray<const AFGLocomotive*> LearnedBy;
	const TArray<AFGRailroadVehicle*> Vehicles = STLayout::GetVehicles(Train);
	for (const FSTDockMap& Seen : mDockMaps)
	{
		if (Seen.Train != Train || Seen.Station != Station)
		{
			continue;
		}
		// A seen map is only used while the train is made of the same vehicles in the same order.
		bool bValid = true;
		if (Seen.Consist.Num() > 0)
		{
			bValid = Seen.Consist.Num() == Vehicles.Num();
			for (int32 Index = 0; bValid && Index < Vehicles.Num(); ++Index)
			{
				bValid = Seen.Consist[Index] == Vehicles[Index];
			}
		}
		TArray<AFGRailroadVehicle*> Map;
		for (const TObjectPtr<AFGRailroadVehicle>& Vehicle : Seen.Vehicles)
		{
			bValid &= !Vehicle || Vehicles.Contains(Vehicle.Get());
			Map.Add(Vehicle);
		}
		if (bValid)
		{
			Learned.Add(MoveTemp(Map));
			LearnedBy.Add(Seen.Locomotive.Get());
		}
	}
	if (bLearned)
	{
		*bLearned = Learned.Num() > 0;
	}
	TArray<TArray<AFGRailroadVehicle*>> Predicted;
	TArray<const AFGLocomotive*> PredictedBy;
	const AFGBuildableRailroadStation* Building = Station ? Station->GetStation() : nullptr;
	const int32 PlatformCount = STLayout::GetPlatforms(Building).Num();
	for (AFGLocomotive* Locomotive : STLayout::GetPossibleDockingLocomotives(Train))
	{
		TArray<AFGRailroadVehicle*> Behind = STLayout::GetVehiclesBehind(Locomotive);
		Behind.SetNum(FMath::Min(Behind.Num(), PlatformCount));
		if (!Predicted.Contains(Behind))
		{
			Predicted.Add(MoveTemp(Behind));
			PredictedBy.Add(Locomotive);
		}
	}
	if (Learned.Num() == 0)
	{
		return Predicted;
	}
	// Maps that know their docking locomotive: each replaces the prediction for that locomotive; the other ways round
	// stay predicted until seen.
	if (!LearnedBy.Contains(nullptr))
	{
		TArray<TArray<AFGRailroadVehicle*>> Maps = Learned;
		for (int32 Index = 0; Index < Predicted.Num(); ++Index)
		{
			if (!LearnedBy.Contains(PredictedBy[Index]))
			{
				Maps.Add(Predicted[Index]);
			}
		}
		return Maps;
	}
	// A learned map stands for the way round it was seen; the other ways round stay predicted until seen. If a learned
	// map matches no prediction, the predictions are wrong for this station and only what was seen is used.
	auto SameWayRound = [](const TArray<AFGRailroadVehicle*>& A, const TArray<AFGRailroadVehicle*>& B)
	{
		for (int32 Index = 0; Index < A.Num(); ++Index)
		{
			if (A[Index])
			{
				return B.IsValidIndex(Index) && B[Index] == A[Index];
			}
		}
		return false;
	};
	TArray<TArray<AFGRailroadVehicle*>> Maps = Learned;
	bool bAllMatch = true;
	for (const TArray<AFGRailroadVehicle*>& Seen : Learned)
	{
		bAllMatch &= Predicted.ContainsByPredicate([&](const TArray<AFGRailroadVehicle*>& Each) { return SameWayRound(Seen, Each); });
	}
	if (bAllMatch)
	{
		for (const TArray<AFGRailroadVehicle*>& Each : Predicted)
		{
			if (!Learned.ContainsByPredicate([&](const TArray<AFGRailroadVehicle*>& Seen) { return SameWayRound(Seen, Each); }))
			{
				Maps.Add(Each);
			}
		}
	}
	return Maps;
}
