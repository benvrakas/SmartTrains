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
	// A parked train without a service moves out of a station another train needs at most this often. [s]
	constexpr double MoveOutAgainSeconds = 60.0;
	// The nearest free stations by travel time it checks the game's way to when moving out.
	constexpr int32 MoveOutCandidates = 5;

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

bool ASTSubsystem::MakeServiceJob(const FSTTrainState& State, const FSTService& Service, FSTJob& OutJob, FString& OutWhy, bool bAsEmpty) const
{
	OutJob = FSTJob();
	AFGTrain* Train = State.Train;
	TArray<AFGFreightWagon*> Cars;
	if (!FitsService(Train, Service, Cars, OutWhy))
	{
		return false;
	}
	// This train's rank on its service picks its supplier where there are several, so the service's trains share them by
	// rate.
	const int32 Count = FMath::Max(1, Service.Trains.Num());
	const int32 Rank = FMath::Max(0, Service.Trains.IndexOfByKey(Train));
	const TArray<AFGFreightWagon*> All = STLayout::GetCars(Train);
	// Its cars in slot order, each with the slots it unloads for (a shared car has several, which take the same cargo).
	TArray<AFGFreightWagon*> Used;
	TMap<AFGFreightWagon*, TArray<int32>> SlotsOf;
	for (int32 Slot = 0; Slot < Service.Slots.Num() && Slot < Cars.Num(); ++Slot)
	{
		Used.AddUnique(Cars[Slot]);
		SlotsOf.FindOrAdd(Cars[Slot]).Add(Slot);
	}
	// Its stops: a leg per station, with every car's load and unloads there.
	TMap<AFGTrainStationIdentifier*, FSTJobLeg> LegAt;
	TArray<AFGTrainStationIdentifier*> Stations;
	auto Leg = [&LegAt, &Stations](AFGTrainStationIdentifier* Station) -> FSTJobLeg&
	{
		if (FSTJobLeg* Known = LegAt.Find(Station))
		{
			return *Known;
		}
		Stations.Add(Station);
		FSTJobLeg& Added = LegAt.Add(Station);
		Added.Station = Station;
		return Added;
	};
	TArray<FString> Unused;
	// Each car's cargo, and each item's part of a full car (by the items' rates over its slots, alike when not known).
	TMap<AFGFreightWagon*, TPair<FSTCargo, TArray<double>>> CargoOf;
	// Whether Car may load at a platform set as Config: only at a Supply platform set to exactly its cargo, and not while
	// it holds an item that platform isn't set to (Docs/Architecture.md, "Transfer check").
	auto LoadsHere = [bAsEmpty](AFGFreightWagon* Car, const FSTPlatformConfig* Config, const FSTCargo& Cargo)
	{
		if (!Config || Config->Role != ESTRole::Supply || FSTCargo::Of(Config->Items) != Cargo)
		{
			return false;
		}
		if (bAsEmpty)
		{
			return true;
		}
		for (const TPair<UClass*, int32>& Held : STLayout::GetCarCargo(Car))
		{
			if (!Cargo.Contains(Held.Key))
			{
				return false;
			}
		}
		return true;
	};
	// Car's loads of its cargo at Platform, a part of a full car per item.
	auto AddLoads = [&CargoOf](FSTJobLeg& Here, AFGFreightWagon* Car, AFGBuildableTrainPlatformCargo* Platform, bool bLoad)
	{
		const TPair<FSTCargo, TArray<double>>& Mine = CargoOf[Car];
		for (int32 Item = 0; Item < Mine.Key.Items.Num(); ++Item)
		{
			UClass* Each = Mine.Key.Items[Item].Get();
			Here.Work.Add(MakeWork(Car, Each, bLoad, FMath::Max(1, FMath::RoundToInt(STLayout::GetCarCapacity(Car, Each) * Mine.Value[Item])), Platform));
		}
	};
	for (AFGFreightWagon* Car : Used)
	{
		const TArray<int32>& Mine = SlotsOf[Car];
		const FSTCargo& Cargo = Service.Slots[Mine[0]].Cargo;
		if (!Cargo.IsSet())
		{
			continue;
		}
		TArray<double> Parts;
		Parts.Init(0.0, Cargo.Items.Num());
		double Sum = 0.0;
		for (const int32 Slot : Mine)
		{
			const TArray<double>& Rates = Service.Slots[Slot].ItemRates;
			for (int32 Item = 0; Item < Parts.Num() && Item < Rates.Num(); ++Item)
			{
				Parts[Item] += FMath::Max(0.0, Rates[Item]);
				Sum += FMath::Max(0.0, Rates[Item]);
			}
		}
		for (double& Part : Parts)
		{
			Part = Sum > 0.0 ? Part / Sum : 1.0 / Parts.Num();
		}
		// Its suppliers by rate taken for its slots; this train takes one, or failing that any supplier of its cargo where
		// the car stands beside a Supply platform of it.
		TArray<int32> Suppliers;
		TArray<double> Taken;
		for (const FSTServiceSource& Source : Service.Sources)
		{
			if (Source.Cargo != Cargo || !Mine.Contains(Source.Slot))
			{
				continue;
			}
			const int32 Known = Suppliers.IndexOfByKey(Source.Supplier);
			if (Known == INDEX_NONE)
			{
				Suppliers.Add(Source.Supplier);
				Taken.Add(Source.Taken);
			}
			else
			{
				Taken[Known] += Source.Taken;
			}
		}
		TArray<int32> Order;
		const int32 Picked = PickByRank(Taken, Count, Rank);
		if (Suppliers.IsValidIndex(Picked))
		{
			Order.Add(Suppliers[Picked]);
		}
		for (const int32 Supplier : Suppliers)
		{
			Order.AddUnique(Supplier);
		}
		AFGTrainStationIdentifier* From = nullptr;
		AFGBuildableTrainPlatformCargo* FromPlatform = nullptr;
		bool bBeside = false;
		for (const int32 Supplier : Order)
		{
			AFGTrainStationIdentifier* Station = mSuppliers.IsValidIndex(Supplier) ? mSuppliers[Supplier].Station.Get() : nullptr;
			const TArray<TArray<AFGRailroadVehicle*>> Maps = Station ? GetDockMaps(Train, Station) : TArray<TArray<AFGRailroadVehicle*>>();
			const int32 Position = Maps.Num() > 0 ? Maps[0].IndexOfByKey(Car) : INDEX_NONE;
			const TArray<AFGBuildableTrainPlatform*> Platforms = STLayout::GetPlatforms(Station ? Station->GetStation() : nullptr);
			AFGBuildableTrainPlatformCargo* Platform = Platforms.IsValidIndex(Position) ? Cast<AFGBuildableTrainPlatformCargo>(Platforms[Position]) : nullptr;
			const FSTPlatformConfig* Config = FindPlatformConfig(Platform);
			if (Config && Config->Role == ESTRole::Supply && FSTCargo::Of(Config->Items) == Cargo)
			{
				bBeside = true;
				if (LoadsHere(Car, Config, Cargo))
				{
					From = Station;
					FromPlatform = Platform;
					break;
				}
			}
		}
		if (!From)
		{
			TArray<FString> Held;
			for (const TPair<UClass*, int32>& Each : STLayout::GetCarCargo(Car))
			{
				Held.Add(STNames::Item(Each.Key));
			}
			Unused.Add(bBeside ? FString::Printf(TEXT("car %d (%s: it holds %s, so it loads again once that is gone)"), All.IndexOfByKey(Car) + 1, *STNames::Cargo(Cargo),
				*FString::Join(Held, TEXT(", "))) : FString::Printf(TEXT("car %d (%s: no supplier where it stands beside a platform of it)"), All.IndexOfByKey(Car) + 1, *STNames::Cargo(Cargo)));
			continue;
		}
		// A full car loaded, and a full car planned at each of its consumers: each takes what it has room for.
		CargoOf.Add(Car, TPair<FSTCargo, TArray<double>>(Cargo, Parts));
		AddLoads(Leg(From), Car, FromPlatform, true);
		for (const int32 Slot : Mine)
		{
			if (AFGTrainStationIdentifier* Consumer = Service.Slots[Slot].Station.Get())
			{
				AddLoads(Leg(Consumer), Car, Service.Slots[Slot].Platform.Get(), false);
			}
		}
	}
	// At every stop, each car also loads its cargo where the platform beside it supplies that cargo: the supplier picked
	// for it only shares out the plan's rates, and a car skipped beside a full platform left it to back up its factory.
	for (AFGTrainStationIdentifier* Station : Stations)
	{
		const TArray<TArray<AFGRailroadVehicle*>> Maps = GetDockMaps(Train, Station);
		const TArray<AFGBuildableTrainPlatform*> Platforms = STLayout::GetPlatforms(Station->GetStation());
		FSTJobLeg& Here = LegAt[Station];
		for (const TPair<AFGFreightWagon*, TPair<FSTCargo, TArray<double>>>& Each : CargoOf)
		{
			const int32 Position = Maps.Num() > 0 ? Maps[0].IndexOfByKey(Each.Key) : INDEX_NONE;
			AFGBuildableTrainPlatformCargo* Platform = Platforms.IsValidIndex(Position) ? Cast<AFGBuildableTrainPlatformCargo>(Platforms[Position]) : nullptr;
			if (LoadsHere(Each.Key, FindPlatformConfig(Platform), Each.Value.Key)
				&& !Here.Work.ContainsByPredicate([&Each](const FSTCarWork& Work) { return Work.Car == Each.Key && Work.bLoad; }))
			{
				AddLoads(Here, Each.Key, Platform, true);
			}
		}
	}
	if (!Stations.ContainsByPredicate([&LegAt](AFGTrainStationIdentifier* Station) { return LegAt[Station].GetItems(true).Num() > 0; }))
	{
		OutWhy = Unused.Num() > 0 ? FString::Printf(TEXT("no car can load: %s"), *FString::Join(Unused, TEXT("; "))) : FString(TEXT("no supplier for its pattern"));
		return false;
	}
	// Its last stop, where it stands between rounds: its service's anchor, else (a car that can't load leaves it out) its
	// first consumer that it stops at. The others in the order of the shortest round from there.
	AFGTrainStationIdentifier* Anchor = Service.GetAnchor();
	if (!LegAt.Contains(Anchor))
	{
		const TWeakObjectPtr<AFGTrainStationIdentifier>* Consumer = Service.Pulls.FindByPredicate([&LegAt](const TWeakObjectPtr<AFGTrainStationIdentifier>& Each)
		{
			return LegAt.Contains(Each.Get());
		});
		Anchor = Consumer ? Consumer->Get() : Stations[0];
	}
	TArray<AFGTrainStationIdentifier*> Others = Stations;
	Others.Remove(Anchor);
	TArray<FSTJobLeg> Legs;
	for (AFGTrainStationIdentifier* Station : OrderStops(Anchor, Others, IsPushPull(Train)))
	{
		Legs.Add(LegAt[Station]);
	}
	Legs.Add(LegAt[Anchor]);
	// Every car that doesn't work at a stop skips it.
	for (FSTJobLeg& Each : Legs)
	{
		for (AFGFreightWagon* Car : All)
		{
			if (!Each.Work.ContainsByPredicate([Car](const FSTCarWork& Work) { return Work.Car == Car; }))
			{
				Each.SkipCars.Add(Car);
			}
		}
	}
	OutJob.Legs = MoveTemp(Legs);
	OutJob.Kind = ESTJobKind::Loop;
	OutJob.AnchorStation = Anchor;
	OutJob.Loop = Service.GetKey();
	OutJob.Summary = SummarizeLegs(OutJob.Legs);
	OutWhy = Unused.Num() > 0 ? FString::Printf(TEXT("unused: %s"), *FString::Join(Unused, TEXT("; "))) : FString();
	return true;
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
			|| Error == ESelfDrivingLocomotiveError::SDLE_StationUnreachable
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
		ST_LOG(Warning, TEXT("SERVICE %s: gives up its %s to %s after %.0f s: %s"), *STLayout::Name(Train),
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
	// A train without a service sent there to clear a station (MoveOutOfTheWay) waits there until it gets one.
	if (State.bDepot)
	{
		if (!Assigned || Assigned->Trains.Contains(Train))
		{
			CheckDepotDrive(State);
			return;
		}
		WakeFromDepot(State, TEXT("it is on another service now"));
	}
	FSTJob Service;
	FString Why;
	// A car holding cargo its pattern doesn't carry loads nothing, so a train whose every car does has no service job:
	// planned as if empty, it clears that cargo first like any train switching patterns.
	FString EmptyWhy;
	if (!Assigned || (!MakeServiceJob(State, *Assigned, Service, Why)
		&& (After == ESTJobKind::Sink || !MakeServiceJob(State, *Assigned, Service, EmptyWhy, true) || !HoldsOtherCargo(State, Service))))
	{
		const FString Reason = Assigned ? Why : State.IdleReason;
		if (State.bHasJob)
		{
			EndJob(State, *Reason);
		}
		StopAtStation(State, *Reason);
		State.IdleReason = Reason;
		MoveOutOfTheWay(State);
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
		AFGTrainStationIdentifier* Old = State.bHasJob && State.Job.Kind == ESTJobKind::Loop ? State.Job.Loop.GetFirst() : nullptr;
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
			ST_LOG(Log, TEXT("SERVICE %s: every Sink for its leftover cargo is taken; it starts its service with it and tries again after each round"),
				*STLayout::Name(Train));
		}
		else
		{
			ST_LOG(Warning, TEXT("SERVICE %s: holds cargo its new service doesn't carry and no consumer or Sink platform takes it now; it starts its service with it and tries again after each round (/st emptycars clears it)"),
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
	// The pattern its cars carry on the service: what each loads and unloads on it.
	State.CarSets.Reset();
	for (AFGFreightWagon* Car : STLayout::GetCars(Train))
	{
		FSTCarItems& Items = State.CarSets.AddDefaulted_GetRef();
		for (const FSTJobLeg& Leg : Service.Legs)
		{
			for (const FSTCarWork& Work : Leg.Work)
			{
				if (Work.Car == Car)
				{
					Items.Items.AddUnique(Work.Item);
				}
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
			ST_LOG(Log, TEXT("WOULD JOB %s"), *Line);
		}
		return;
	}
	if (State.bHasJob)
	{
		ST_LOG(Log, TEXT("JOB %d %s replaced: %s"), State.Job.Id, *STLayout::Name(State.Train), *State.Job.Summary);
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
	ST_LOG(Log, TEXT("JOB %d %s"), State.Job.Id, *Line);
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
			ST_LOG(Warning, TEXT("%s job %d: a stop's station is gone; left out"), *STLayout::Name(Train), State.Job.Id);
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
		ST_LOG(Error, TEXT("%s: no timetable could be made; job %d dropped"), *STLayout::Name(Train), State.Job.Id);
		State.bHasJob = false;
		return;
	}
	// A service goes on to a stop the train can drive to from where it stands: one the game finds a way to (not a
	// push-pull train's stop in the bay beside the one it stands in), or the station it stands in, ready to dock; and not
	// the station it just left (given just after it left its consumer still holding cargo) while another stop of its
	// round will do. The next stop of its round that is one, instead (Docs/Architecture.md, "No way back").
	if (State.Job.Kind == ESTJobKind::Loop && !(Train->IsDocked() && State.DockedStation.Get() == State.Job.Legs[State.Job.Leg].Station))
	{
		auto CanDrive = [Train](const AFGTrainStationIdentifier* Station)
		{
			return (STLayout::IsTrainAt(Train, Station) && Train->GetDockingState() == ETrainDockingState::TDS_ReadyToDock) || CanReachNow(Train, Station);
		};
		AFGTrainStationIdentifier* First = State.Job.Legs[State.Job.Leg].Station;
		const TCHAR* Reason = State.HasJustLeft(First) ? TEXT("just left") : !CanDrive(First) ? TEXT("the game finds no way from where it stands to") : nullptr;
		for (int32 Pass = 0; Reason && Pass < 2; ++Pass)
		{
			int32 Pick = INDEX_NONE;
			for (int32 Step = 1; Step < State.Job.Legs.Num() && Pick == INDEX_NONE; ++Step)
			{
				const int32 Next = (State.Job.Leg + Step) % State.Job.Legs.Num();
				const AFGTrainStationIdentifier* Station = State.Job.Legs[Next].Station;
				if (Station != First && (Pass == 1 || !State.HasJustLeft(Station)) && CanDrive(Station))
				{
					Pick = Next;
				}
			}
			if (Pick != INDEX_NONE)
			{
				ST_LOG(Log, TEXT("SERVICE %s: %s %s; job %d starts at stop %d of %d, %s%s (%s)"), *STLayout::Name(Train), Reason,
					*STLayout::Name(First), State.Job.Id, Pick + 1, State.Job.Legs.Num(), *STLayout::Name(State.Job.Legs[Pick].Station),
					Pass == 1 ? TEXT(", the station it left, as no other stop of its round can be reached") : TEXT(""), Why);
				State.Job.Leg = Pick;
				State.Job.LegStartedAt = Now();
				Reason = nullptr;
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
		// Wait for full cars: a service's stops that load wait for full cars, and its anchor for full or empty ones; not a
		// stop where a shared car unloads, which keeps the rest for its other consumers.
		const bool bShared = Leg.Work.ContainsByPredicate([&State, &Leg](const FSTCarWork& Work)
		{
			return !Work.bLoad && State.Job.Legs.ContainsByPredicate([&Work, &Leg](const FSTJobLeg& Other)
			{
				return &Other != &Leg && Other.Work.ContainsByPredicate([&Work](const FSTCarWork& Each) { return !Each.bLoad && Each.Car == Work.Car; });
			});
		});
		const bool bWaitFull = mSettings.bWaitForFullCars && State.Job.Kind == ESTJobKind::Loop && !bShared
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
		ST_LOG(Verbose, TEXT("WRITE %s job %d: timetable already has these %d stops; not rewritten (%s)"), *STLayout::Name(Train), State.Job.Id, Keys.Num(), Why);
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
			ST_LOG(Warning, TEXT("%s: Freight Car Control's ExternalSetStops failed; writing the timetable without car rules"), *STLayout::Name(Train));
		}
	}
	if (!bByFcc)
	{
		if (SkipVehicles.Num() > 0)
		{
			ST_LOG(Warning, TEXT("%s: job %d needs %d cars to skip but Freight Car Control isn't available"), *STLayout::Name(Train), State.Job.Id, SkipVehicles.Num());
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
		ST_LOG(Log, TEXT("DOCK %s at %s: docks where it stands for job %d (docking state now %d)"), *STLayout::Name(Train), *STLayout::Name(Stops[0].Station),
			State.Job.Id, static_cast<int32>(Train->GetDockingState()));
	}
	State.Phase = ESTTrainPhase::Working;
	State.LastCommandAt = Now();
	FString Listed;
	for (const FTimeTableStop& Stop : Stops)
	{
		Listed += (Listed.IsEmpty() ? TEXT("") : TEXT(", ")) + STLayout::Name(Stop.Station);
	}
	ST_LOG(Log, TEXT("WRITE %s job %d: [%s]%s, %d skipped cars (%s)"), *STLayout::Name(Train), State.Job.Id, *Listed,
		bByFcc ? TEXT(" through Freight Car Control") : TEXT(""), SkipVehicles.Num(), Why);
	STAt::TimeTableChanged(GetWorld(), Train);
	UpdateTrainName(State);
}

void ASTSubsystem::FinishJob(FSTTrainState& State)
{
	const FSTJob Done = State.Job;
	ST_LOG(Log, TEXT("JOB %d %s DONE: %s in %.0f s, moved %d"), Done.Id, *STLayout::Name(State.Train), *Done.Summary, Now() - Done.StartedAt,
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
		ST_LOG(Log, TEXT("%s: no service (%s); it stops at the next station it docks at"), *STLayout::Name(Train), Why);
	}
}

bool ASTSubsystem::MoveOutOfTheWay(FSTTrainState& State)
{
	AFGTrain* Train = State.Train;
	AFGTrainStationIdentifier* Here = State.LastStation.Get();
	if (mSettings.bObserveOnly || !IsValid(Train) || State.bHasJob || State.bHeld || State.bDepot || State.Phase != ESTTrainPhase::Parked || !Here
		|| Train->IsPlayerDriven() || !STLayout::IsTrainAt(Train, Here))
	{
		return false;
	}
	const double Time = Now();
	if (const double* Moved = mMovedOutAt.Find(Train); Moved && Time - *Moved < MoveOutAgainSeconds)
	{
		return false;
	}
	// The stations the other trains' jobs stop at (a service's every stop, the rest of a one-off job).
	TSet<const AFGTrainStationIdentifier*> Used;
	const AFGTrain* User = nullptr;
	for (const FSTTrainState& Other : mTrains)
	{
		if (!Other.bManaged || !Other.bHasJob || Other.Train == Train)
		{
			continue;
		}
		for (int32 Leg = Other.Job.Kind == ESTJobKind::Loop ? 0 : FMath::Max(0, Other.Job.Leg); Leg < Other.Job.Legs.Num(); ++Leg)
		{
			const AFGTrainStationIdentifier* Station = Other.Job.Legs[Leg].Station.Get();
			Used.Add(Station);
			User = !User && Station == Here ? Other.Train.Get() : User;
		}
	}
	if (!User)
	{
		return false;
	}
	mMovedOutAt.Add(Train, Time);
	const FString Why = FString::Printf(TEXT("stood in %s, which %s's job stops at"), *STLayout::Name(Here), *STLayout::Name(User));
	// A free depot signal first; it waits there until a service needs it (UpdateTrainJob).
	if (SendToDepotSignal(State, *Why))
	{
		State.bDepot = true;
		ST_LOG(Log, TEXT("MOVEOUT %s: %s; to a depot signal"), *STLayout::Name(Train), *Why);
		return true;
	}
	// Else the nearest station no job uses, with no train in it, that the game finds a way to.
	AFGRailroadSubsystem* Railroad = AFGRailroadSubsystem::Get(GetWorld());
	TArray<AFGTrainStationIdentifier*> Stations;
	if (Railroad)
	{
		Railroad->GetAllTrainStations(Stations);
	}
	const bool bPushPull = IsPushPull(Train);
	TArray<TPair<float, AFGTrainStationIdentifier*>> Free;
	for (AFGTrainStationIdentifier* Station : Stations)
	{
		if (!IsValid(Station) || Station == Here || Used.Contains(Station) || !CanServe(Train, Station))
		{
			continue;
		}
		const float Seconds = EstimateTravelSeconds(Here, Station, bPushPull);
		if (Seconds < 0.f)
		{
			continue;
		}
		const bool bOccupied = mTrains.ContainsByPredicate([&](const FSTTrainState& Other)
		{
			return Other.Train != Train && IsValid(Other.Train) && STLayout::IsTrainAt(Other.Train, Station);
		});
		if (!bOccupied)
		{
			Free.Emplace(Seconds, Station);
		}
	}
	Free.Sort([](const TPair<float, AFGTrainStationIdentifier*>& A, const TPair<float, AFGTrainStationIdentifier*>& B) { return A.Key < B.Key; });
	AFGTrainStationIdentifier* Target = nullptr;
	for (int32 Rank = 0; Rank < Free.Num() && Rank < MoveOutCandidates && !Target; ++Rank)
	{
		Target = CanReachNow(Train, Free[Rank].Value) ? Free[Rank].Value : nullptr;
	}
	if (!Target)
	{
		ST_LOG(Log, TEXT("MOVEOUT %s: %s, but no free depot signal and no free station it can reach; it stays"), *STLayout::Name(Train), *Why);
		return false;
	}
	// It drives there moving nothing (the none filter both ways), docks and parks (OnDocked: bStopAtStation).
	AFGRailroadTimeTable* TimeTable = Train->GetTimeTable() ? Train->GetTimeTable() : Train->NewTimeTable();
	if (!TimeTable)
	{
		return false;
	}
	FTimeTableStop Stop;
	Stop.Station = Target;
	Stop.DockingRuleSet = MakeRules(FSTJobLeg(), false);
	bool bByFcc = false;
	if (IsFccAvailable())
	{
		bByFcc = STFcc::SetStops(GetWorld(), TimeTable, {Stop}, {}, {}, TEXT("SmartTrains"));
	}
	if (!bByFcc)
	{
		TimeTable->SetStops({Stop});
	}
	TimeTable->SetCurrentStop(0);
	State.Phase = ESTTrainPhase::Idle;
	State.bStopAtStation = true;
	State.WrittenStopKeys.Reset();
	State.WrittenStations.Reset();
	Train->SetSelfDrivingEnabled(true);
	ST_LOG(Log, TEXT("MOVEOUT %s: %s; to %s, about %.0f s away, where it parks"), *STLayout::Name(Train), *Why, *STLayout::Name(Target),
		EstimateTravelSeconds(Here, Target, bPushPull));
	UpdateTrainName(State);
	return true;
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
	ST_LOG(Log, TEXT("PARK %s at %s (%s)"), *STLayout::Name(Train), *STLayout::Name(State.LastStation.Get()), Why);
	UpdateTrainName(State);
}

bool ASTSubsystem::CanServe(const AFGTrain* Train, const AFGTrainStationIdentifier* Station) const
{
	const AFGBuildableRailroadStation* Building = Station ? Station->GetStation() : nullptr;
	return Building && IsValid(Train) && Building->GetTrackGraphID() == Train->GetTrackGraphID();
}

FString ASTSubsystem::SummarizeLegs(const TArray<FSTJobLeg>& Legs)
{
	// Each car's cargo (a sushi car's items as one), then the stops.
	TMap<const AFGRailroadVehicle*, TArray<FSTItemRule>> CarItems;
	TArray<FString> Stations;
	for (const FSTJobLeg& Leg : Legs)
	{
		for (const FSTCarWork& Work : Leg.Work)
		{
			CarItems.FindOrAdd(Work.Car.Get()).AddDefaulted_GetRef().Item = Work.Item;
		}
		Stations.Add(STLayout::Name(Leg.Station.Get()));
	}
	TArray<FString> Items;
	for (const TPair<const AFGRailroadVehicle*, TArray<FSTItemRule>>& Each : CarItems)
	{
		Items.AddUnique(STNames::Cargo(FSTCargo::Of(Each.Value)));
	}
	return FString::Printf(TEXT("%s: %s"), *FString::Join(Items, TEXT(", ")), *FString::Join(Stations, TEXT(" -> ")));
}

//~ Fit model

const AFGLocomotive* ASTSubsystem::GetArrivingLocomotive(const AFGTrain* Train, const AFGTrainStationIdentifier* Station, const TArray<const AFGLocomotive*>& Locomotives) const
{
	FSTArrivalSearch* Search = mArrivalSearches.Find(Train);
	bool bSame = Search && Search->Locomotives.Num() == Locomotives.Num();
	for (int32 Index = 0; bSame && Index < Locomotives.Num(); ++Index)
	{
		bSame = Search->Locomotives[Index].Get() == Locomotives[Index];
	}
	if (!bSame)
	{
		const double Start = FPlatformTime::Seconds();
		Search = &mArrivalSearches.Add(Train);
		int32 Exits = 0;
		for (const AFGLocomotive* Locomotive : Locomotives)
		{
			const FRailroadTrackPosition& Position = Locomotive->GetTrackPosition();
			AFGBuildableRailroadTrack* Track = Position.Track.Get();
			UFGRailroadTrackConnectionComponent* Front = Track ? Track->GetConnection(Position.Forward >= 0.f ? 1 : 0) : nullptr;
			Search->Locomotives.Add(Locomotive);
			Search->Fronts.Add(Front);
			Exits += Search->Reached.Add_GetRef(FSTTravel::ReachAll(Front)).Num();
		}
		ST_LOG(Log, TEXT("Arrival search %s: %d track exits from %d locomotives, %.1f ms"), *STLayout::Name(Train), Exits, Locomotives.Num(),
			(FPlatformTime::Seconds() - Start) * 1000.0);
	}
	const int32 Docking = FSTTravel::FindDockingEnd(Search->Fronts, Search->Reached, Station);
	return Locomotives.IsValidIndex(Docking) ? Locomotives[Docking] : nullptr;
}

TArray<TArray<AFGRailroadVehicle*>> ASTSubsystem::GetDockMaps(const AFGTrain* Train, const AFGTrainStationIdentifier* Station, bool* bLearned) const
{
	TArray<TArray<AFGRailroadVehicle*>> Learned;
	TArray<const AFGLocomotive*> LearnedBy;
	const TArray<AFGRailroadVehicle*> Vehicles = STLayout::GetVehicles(Train);
	if (mDockMapIndexVersion != mDockMapsVersion || mDockMapIndexCount != mDockMaps.Num())
	{
		mDockMapIndex.Reset();
		for (int32 Index = 0; Index < mDockMaps.Num(); ++Index)
		{
			mDockMapIndex.FindOrAdd(TPair<const AFGTrain*, const AFGTrainStationIdentifier*>(mDockMaps[Index].Train.Get(), mDockMaps[Index].Station.Get())).Add(Index);
		}
		mDockMapIndexVersion = mDockMapsVersion;
		mDockMapIndexCount = mDockMaps.Num();
	}
	static const TArray<int32> None;
	const TArray<int32>* Entries = mDockMapIndex.Find(TPair<const AFGTrain*, const AFGTrainStationIdentifier*>(Train, Station));
	for (const int32 Entry : Entries ? *Entries : None)
	{
		const FSTDockMap& Seen = mDockMaps[Entry];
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
		// The way round it arrives first.
		if (Predicted.Num() == 2 && PredictedBy[1] == GetArrivingLocomotive(Train, Station, PredictedBy))
		{
			Predicted.Swap(0, 1);
		}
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
