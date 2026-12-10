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
	// The service model is worked out again at most this often. [s]
	constexpr double ModelSeconds = 30.0;
	// Below this share of its rate from its suppliers, a service is shown as short of supply.
	constexpr double SupplyShortShare = 0.9;
	// Passes of the plan that work out relays' run levels from what the pass before took of their output (Docs/
	// Architecture.md, "Relays"); a chain of relays deeper than this settles over the next plans.
	constexpr int32 RelayPasses = 4;
	// A station's factory is scanned again for its most rates after this long (one station per service check), so a
	// factory built or changed in steps catches up within minutes. [s]
	constexpr double RateScanSeconds = 300.0;
	// Auto Trains travel-time questions per service check. [calls]
	constexpr int32 AtTravelCallsPerCheck = 4;

	// Car loads per minute of a rate in the item's inventory unit per minute (litres for fluids).
	double ToCarLoads(UClass* Item, double PerMinute)
	{
		const double Capacity = Item ? STLayout::GetCarCapacity(nullptr, Item) : 0.0;
		return Capacity > 0.0 ? PerMinute / Capacity : 0.0;
	}
}

//~ The plan

void ASTSubsystem::CheckServices()
{
	ReadSettings();
	mAtTravelCallsLeft = AtTravelCallsPerCheck;
	StepRateScan();
	const double Time = Now();
	if (bCheckSoon || Time - mModelAt >= ModelSeconds || mServices.Num() == 0)
	{
		mModelAt = Time;
		BuildServiceModel();
	}
	bCheckSoon = false;
	AssignTrains();
	UpdateUse();
	for (FSTTrainState& State : mTrains)
	{
		// A service written to start at the station the train just left is written again.
		if (State.bHasJob && State.Job.Kind == ESTJobKind::Loop && State.Job.Legs.IsValidIndex(State.Job.Leg) && State.HasJustLeft(State.Job.Legs[State.Job.Leg].Station))
		{
			WriteJob(State, TEXT("its next stop is the station it just left"));
		}
		UpdateTrainJob(State);
	}
	if (Time - mLastMonitorLog >= 300.0 && mTrains.ContainsByPredicate([](const FSTTrainState& State) { return State.bManaged; }))
	{
		mLastMonitorLog = Time;
		for (const FString& Line : DescribeMonitor())
		{
			UE_LOG(LogSmartTrains, Log, TEXT("MONITOR %s"), *Line);
		}
		// Every managed train that isn't simply on its service (switching, given up, without a job, a self-driving error, a
		// job running over 10 minutes): what it is doing and why, so a train that holds others up is plain in the log.
		for (const FSTTrainState& State : mTrains)
		{
			AFGTrain* Train = State.Train;
			if (!State.bManaged || !IsValid(Train))
			{
				continue;
			}
			const double Age = State.bHasJob ? Time - State.Job.StartedAt : -1.0;
			const bool bOnService = State.bHasJob && State.Job.Kind == ESTJobKind::Loop;
			if (bOnService && State.SelfDrivingError == 0 && Age < 600.0)
			{
				continue;
			}
			const AFGRailroadTimeTable* TimeTable = Train->GetTimeTable();
			const int32 Stops = TimeTable ? TimeTable->GetNumStops() : 0;
			FString Next = TEXT("none");
			if (TimeTable && Stops > 0)
			{
				TArray<FTimeTableStop> All;
				TimeTable->GetStops(All);
				const int32 Current = TimeTable->GetCurrentStop();
				if (All.IsValidIndex(Current))
				{
					Next = STLayout::Name(All[Current].Station);
				}
			}
			TArray<FString> Tried;
			for (const TWeakObjectPtr<AFGTrainStationIdentifier>& Each : State.ClearTried)
			{
				Tried.Add(STLayout::Name(Each.Get()));
			}
			UE_LOG(LogSmartTrains, Log, TEXT("MONITOR Train %s: %s%s; self-driving %s, game error %s%s, docked %s, timetable %d stops (next %s)%s%s"), *STLayout::Name(Train),
				!State.bHasJob ? *FString::Printf(TEXT("no job (%s)"), State.IdleReason.IsEmpty() ? TEXT("no reason given") : *State.IdleReason)
					: *FString::Printf(TEXT("job %d %s, %.0f s, stop %d of %d"), State.Job.Id, *State.Job.Summary, Age, State.Job.Leg + 1, State.Job.Legs.Num()),
				State.bHeld ? TEXT(", held (Hold button)") : TEXT(""), Train->IsSelfDrivingEnabled() ? TEXT("on") : TEXT("off"),
				*StaticEnum<ESelfDrivingLocomotiveError>()->GetNameStringByValue(State.SelfDrivingError),
				State.SelfDrivingError != 0 ? *FString::Printf(TEXT(" for %.0f s"), Time - State.SelfDrivingErrorSince) : TEXT(""), Train->IsDocked() ? TEXT("yes") : TEXT("no"), Stops, *Next,
				State.ClearingSince >= 0.0 ? *FString::Printf(TEXT("; clearing leftover cargo for %.0f s"), Time - State.ClearingSince) : TEXT(""),
				Tried.Num() > 0 ? *FString::Printf(TEXT("; tried %s"), *FString::Join(Tried, TEXT(", "))) : TEXT(""));
		}
	}
}

void ASTSubsystem::StepRateScan()
{
	TSet<AFGTrainStationIdentifier*> Stations;
	for (const FSTPlatformConfig& Config : mPlatforms)
	{
		const AFGBuildableRailroadStation* Building = IsValid(Config.Platform) && (Config.Role == ESTRole::Supply || Config.Role == ESTRole::Demand)
			? STLayout::FindStation(Config.Platform) : nullptr;
		if (AFGTrainStationIdentifier* Station = STLayout::GetIdentifier(Building))
		{
			Stations.Add(Station);
		}
	}
	const double Time = Now();
	AFGTrainStationIdentifier* Pick = nullptr;
	double PickAt = TNumericLimits<double>::Max();
	for (AFGTrainStationIdentifier* Station : Stations)
	{
		const FStationRates* Rates = mStationRates.Find(Station);
		const double At = mRatesDirty.Contains(Station) || !Rates ? -1.0e12 : Rates->ScannedAt;
		if (At < PickAt && (At < -1.0e11 || Time - At >= RateScanSeconds))
		{
			Pick = Station;
			PickAt = At;
		}
	}
	if (!Pick)
	{
		return;
	}
	mRatesDirty.Remove(Pick);
	const double Started = FPlatformTime::Seconds();
	const STMigration::FStationProposal Proposal = STSetup::ProposeStation(*this, Pick, nullptr, true, false);
	// Each platform keeps the machines its belts or pipes reach now, for its supply rate and its factory's use: a
	// factory rebuilt since set-up, or a platform set by hand, which set-up never traced.
	for (const STMigration::FPlatformProposal& Platform : Proposal.Platforms)
	{
		const FSTPlatformConfig* Config = Platform.Platform.IsValid() ? FindPlatformConfig(Platform.Platform.Get()) : nullptr;
		if (!Config || (Config->Role != ESTRole::Supply && Config->Role != ESTRole::Demand))
		{
			continue;
		}
		TSet<const AActor*> Now;
		for (const TWeakObjectPtr<const AActor>& Machine : Platform.Machines)
		{
			if (Machine.IsValid())
			{
				Now.Add(Machine.Get());
			}
		}
		TSet<const AActor*> Kept;
		for (const TObjectPtr<AActor>& Machine : Config->Machines)
		{
			if (IsValid(Machine))
			{
				Kept.Add(Machine.Get());
			}
		}
		if (Now.Num() != Kept.Num() || !Now.Includes(Kept) || Kept.Num() != Config->Machines.Num())
		{
			SetPlatformMachines(Platform.Platform.Get(), Platform.Machines);
		}
	}
	const STSetup::FFactory Factory = STSetup::AnalyzeFactory(*this, Proposal, true);
	FStationRates& Rates = mStationRates.FindOrAdd(Pick);
	FStationRates Before = Rates;
	Rates.In.Reset();
	Rates.Out.Reset();
	Rates.Links = STSetup::LinkFactory(*this, Proposal);
	Rates.ScannedAt = Time;
	// The scan counts fluids in m³; inventories count them in litres.
	auto InUnits = [](UClass* Item, double PerMinute) { return PerMinute * (STNames::IsFluid(Item) ? 1000.0 : 1.0); };
	TArray<FString> Parts;
	for (const TPair<TSubclassOf<UFGItemDescriptor>, double>& Each : Factory.InputRates)
	{
		Rates.In.Add(Each.Key.Get(), InUnits(Each.Key.Get(), Each.Value));
		Parts.Add(FString::Printf(TEXT("uses %s %s/min"), *STNames::Item(Each.Key.Get()), *STSetup::FormatRate(Each.Value)));
	}
	if (Factory.Product && Factory.Rate > 0.0)
	{
		Rates.Out.Add(Factory.Product.Get(), InUnits(Factory.Product.Get(), Factory.Rate));
		Parts.Add(FString::Printf(TEXT("makes %s %s/min"), *STNames::Item(Factory.Product.Get()), *STSetup::FormatRate(Factory.Rate)));
	}
	const FSTFactoryLinks& Links = Rates.Links;
	const bool bLinksChanged = Links.Inputs != Before.Links.Inputs || Links.Outputs != Before.Links.Outputs || Links.SupplyUses != Before.Links.SupplyUses
		|| Links.DemandUses != Before.Links.DemandUses || Links.bSupplySure != Before.Links.bSupplySure || Links.bDemandSure != Before.Links.bDemandSure;
	const bool bChanged = Before.In.OrderIndependentCompareEqual(Rates.In) == false || Before.Out.OrderIndependentCompareEqual(Rates.Out) == false || bLinksChanged;
	// How it takes part in the network (Docs/Architecture.md, "Relays").
	TArray<FString> Roles;
	auto UsesText = [](const TArray<FString>& Uses) { return Uses.Num() > 0 ? FString::Printf(TEXT(", uses up on site: %s"), *FString::Join(Uses, TEXT(", "))) : FString(); };
	if (Links.bSupplySure || Links.Inputs.Num() > 0 || Links.SupplyUses.Num() > 0)
	{
		Roles.Add(FString::Printf(TEXT("supply side fed by %d Demand platforms%s%s"), Links.Inputs.Num(), *UsesText(Links.SupplyUses), Links.bSupplySure ? TEXT("") : TEXT(" (not sure)")));
	}
	if (Links.bDemandSure || Links.Outputs.Num() > 0 || Links.DemandUses.Num() > 0)
	{
		Roles.Add(FString::Printf(TEXT("demand side ships to %d Supply platforms%s%s"), Links.Outputs.Num(), *UsesText(Links.DemandUses), Links.bDemandSure ? TEXT("") : TEXT(" (not sure)")));
	}
	UE_LOG(LogSmartTrains, Log, TEXT("FACTORY %s: %s (limited by %s; %.0f ms)%s%s"), *STLayout::Name(Pick), Parts.Num() > 0 ? *FString::Join(Parts, TEXT(", ")) : TEXT("no rate found"),
		Factory.Limit.IsEmpty() ? TEXT("nothing found") : *Factory.Limit, 1000.0 * (FPlatformTime::Seconds() - Started), Roles.Num() > 0 ? *(TEXT("; ") + FString::Join(Roles, TEXT("; "))) : TEXT(""),
		bChanged ? TEXT("") : TEXT(", unchanged"));
	if (bChanged)
	{
		bCheckSoon = true;
	}
}

void ASTSubsystem::BuildServiceModel()
{
	BuildSupplyAndDemand();
	ScoreSuppliers();
	// Relays (Docs/Architecture.md, "Relays"): every factory at its full rate first, then each relay at the share of its
	// output the pass before took, until those shares settle.
	const TSet<const AFGTrainStationIdentifier*> OwnTimetables = FindOwnTimetableStops();
	for (int32 Pass = 0;; ++Pass)
	{
		AllocateFlows();
		if (Pass + 1 >= RelayPasses || !UpdateRunLevels(OwnTimetables))
		{
			break;
		}
	}
	RaisePriorities();
	FormServices();
	UE_LOG(LogSmartTrains, Verbose, TEXT("SERVICES model: %d services, %d flows, %d supplier items"), mServices.Num(), mFlows.Num(), mSuppliers.Num());
}

void ASTSubsystem::BuildSupplyAndDemand()
{
	mSuppliers.Reset();
	mDemands.Reset();
	// Platforms by station.
	TMap<AFGTrainStationIdentifier*, TArray<TPair<int32, const FSTPlatformConfig*>>> ByStation;
	for (const FSTPlatformConfig& Config : mPlatforms)
	{
		if (!IsValid(Config.Platform) || Config.Role == ESTRole::Off)
		{
			continue;
		}
		int32 Index = INDEX_NONE;
		const AFGBuildableRailroadStation* Building = STLayout::FindStation(Config.Platform, &Index);
		if (AFGTrainStationIdentifier* Station = STLayout::GetIdentifier(Building))
		{
			ByStation.FindOrAdd(Station).Emplace(Index, &Config);
		}
	}
	// The machines behind a station's platforms of one role and item, each once (platforms may share them).
	auto MachinesOf = [](const TArray<TPair<int32, const FSTPlatformConfig*>>& Platforms, ESTRole WantRole, UClass* Item)
	{
		TSet<AActor*> Machines;
		for (const TPair<int32, const FSTPlatformConfig*>& Platform : Platforms)
		{
			if (Platform.Value->Role == WantRole && Platform.Value->FindRule(Item))
			{
				for (const TObjectPtr<AActor>& Machine : Platform.Value->Machines)
				{
					Machines.Add(Machine.Get());
				}
			}
		}
		Machines.Remove(nullptr);
		return Machines;
	};
	// Suppliers, per station, item and distribution: an item on Pull and on Push platforms gives one of each, the item's
	// rate split by their platform counts. The Push one comes first, so flows take from it before the Pull one.
	for (TPair<AFGTrainStationIdentifier*, TArray<TPair<int32, const FSTPlatformConfig*>>>& Each : ByStation)
	{
		const FStationRates* Rates = mStationRates.Find(Each.Key);
		// Per item: its Pull platforms (Key) and Push platforms (Value).
		TMap<UClass*, TPair<int32, int32>> Counts;
		for (const TPair<int32, const FSTPlatformConfig*>& Platform : Each.Value)
		{
			if (Platform.Value->Role != ESTRole::Supply)
			{
				continue;
			}
			TSet<UClass*> Items;
			for (const FSTItemRule& Rule : Platform.Value->Items)
			{
				Items.Add(Rule.Item.Get());
			}
			Items.Remove(nullptr);
			for (UClass* Item : Items)
			{
				TPair<int32, int32>& Count = Counts.FindOrAdd(Item, TPair<int32, int32>(0, 0));
				++(Platform.Value->Distribution == ESTDistribution::Push ? Count.Value : Count.Key);
			}
		}
		for (const TPair<UClass*, TPair<int32, int32>>& Item : Counts)
		{
			const double* Scanned = Rates ? Rates->Out.Find(Item.Key) : nullptr;
			const double PerMinute = Scanned && *Scanned > 0.0 ? *Scanned : STSetup::GetRecipeRate(MachinesOf(Each.Value, ESTRole::Supply, Item.Key), Item.Key, true);
			const int32 All = Item.Value.Key + Item.Value.Value;
			for (const ESTDistribution Distribution : {ESTDistribution::Push, ESTDistribution::Pull})
			{
				const int32 Platforms = Distribution == ESTDistribution::Push ? Item.Value.Value : Item.Value.Key;
				if (Platforms == 0)
				{
					continue;
				}
				FSTSupplier& Supplier = mSuppliers.AddDefaulted_GetRef();
				Supplier.Station = Each.Key;
				Supplier.Item = Item.Key;
				Supplier.Distribution = Distribution;
				Supplier.Rate = PerMinute > 0.0 ? ToCarLoads(Item.Key, PerMinute) * Platforms / All : -1.0;
			}
		}
	}
	// Demands: each station with Demand platforms, its slots in platform order.
	for (TPair<AFGTrainStationIdentifier*, TArray<TPair<int32, const FSTPlatformConfig*>>>& Each : ByStation)
	{
		Each.Value.Sort([](const TPair<int32, const FSTPlatformConfig*>& A, const TPair<int32, const FSTPlatformConfig*>& B) { return A.Key < B.Key; });
		FSTDemand Demand;
		Demand.Station = Each.Key;
		TMap<UClass*, int32> SlotsOf;
		for (const TPair<int32, const FSTPlatformConfig*>& Platform : Each.Value)
		{
			if (Platform.Value->Role != ESTRole::Demand)
			{
				continue;
			}
			FSTServiceSlot& Slot = Demand.Slots.AddDefaulted_GetRef();
			Slot.Station = Each.Key;
			Slot.Index = Platform.Key;
			Slot.Platform = Platform.Value->Platform.Get();
			Slot.bFluid = STLayout::GetPlatformCargoType(Platform.Value->Platform) == EFreightCargoType::FCT_Liquid;
			Slot.Priority = Platform.Value->Priority;
			Slot.Effective = Slot.Priority;
			for (const FSTItemRule& Rule : Platform.Value->Items)
			{
				if (Rule.Item)
				{
					Slot.Items.AddUnique(Rule.Item.Get());
					++SlotsOf.FindOrAdd(Rule.Item.Get());
				}
			}
			if (Slot.Items.Num() == 0)
			{
				Demand.Slots.Pop();
			}
		}
		if (Demand.Slots.Num() == 0)
		{
			continue;
		}
		// Rates: the station's use of each item (the scan's, else its machines' recipes) shared over the slots that take it.
		const FStationRates* Rates = mStationRates.Find(Each.Key);
		for (FSTServiceSlot& Slot : Demand.Slots)
		{
			for (const TWeakObjectPtr<UClass>& Item : Slot.Items)
			{
				const double* Scanned = Rates ? Rates->In.Find(Item) : nullptr;
				const double AtStation = Scanned && *Scanned > 0.0 ? *Scanned : STSetup::GetRecipeRate(MachinesOf(Each.Value, ESTRole::Demand, Item.Get()), Item.Get(), false);
				const double PerMinute = AtStation / FMath::Max(1, SlotsOf.FindRef(Item.Get()));
				Slot.ItemRates.Add(ToCarLoads(Item.Get(), PerMinute));
				Slot.Rate += Slot.ItemRates.Last();
			}
			Demand.Rate = FMath::Max(Demand.Rate, Slot.Rate);
		}
		Demand.bRateKnown = Demand.Rate > 0.0;
		mDemands.Add(MoveTemp(Demand));
	}
	// Biggest demands take suppliers first.
	mDemands.Sort([](const FSTDemand& A, const FSTDemand& B) { return A.Rate > B.Rate; });
}

void ASTSubsystem::ScoreSuppliers()
{
	// Car loads trains bring a supplier's factory per car load it ships, 0 when it takes nothing by train, runs anyway for
	// a use on site, or the scan isn't sure.
	for (FSTSupplier& Supplier : mSuppliers)
	{
		Supplier.Score = 0.0;
		Supplier.ScoreWhy.Reset();
		const FStationRates* Rates = mStationRates.Find(Supplier.Station);
		const FSTFactoryLinks* Links = Rates ? &Rates->Links : nullptr;
		if (!Links || !Links->bSupplySure)
		{
			continue;
		}
		if (Links->Inputs.Num() == 0)
		{
			Supplier.ScoreWhy = TEXT("its factory takes nothing by train");
			continue;
		}
		if (Links->SupplyUses.Num() > 0)
		{
			Supplier.ScoreWhy = FString::Printf(TEXT("its factory runs anyway for its use on site (%s)"), *FString::Join(Links->SupplyUses, TEXT(", ")));
			continue;
		}
		double In = 0.0;
		bool bKnown = true;
		for (const TWeakObjectPtr<AFGBuildableTrainPlatformCargo>& Input : Links->Inputs)
		{
			const FSTServiceSlot* Slot = nullptr;
			for (const FSTDemand& Demand : mDemands)
			{
				Slot = Slot ? Slot : Demand.Slots.FindByPredicate([&Input](const FSTServiceSlot& Each) { return Each.Platform == Input; });
			}
			bKnown &= Slot && Slot->Rate > 0.0;
			In += Slot ? Slot->Rate : 0.0;
		}
		double Out = 0.0;
		for (const FSTSupplier& Each : mSuppliers)
		{
			if (Each.Station == Supplier.Station)
			{
				bKnown &= Each.Rate > 0.0;
				Out += FMath::Max(0.0, Each.Rate);
			}
		}
		if (!bKnown || Out <= 0.0)
		{
			Supplier.ScoreWhy = TEXT("its factory is fed by train, but how much isn't known, so it counts as fed without trains");
			continue;
		}
		Supplier.Score = FMath::RoundToDouble(In / Out * 100.0) / 100.0;
		Supplier.ScoreWhy = FString::Printf(TEXT("trains bring its factory %.2f car loads for each it ships, so services take from suppliers fed with less by train first"),
			Supplier.Score);
	}
}

TSet<const AFGTrainStationIdentifier*> ASTSubsystem::FindOwnTimetableStops() const
{
	TSet<const AFGTrainStationIdentifier*> Stops;
	AFGRailroadSubsystem* Railroad = AFGRailroadSubsystem::Get(GetWorld());
	if (!Railroad)
	{
		return Stops;
	}
	TArray<AFGTrain*> Trains;
	Railroad->GetAllTrains(Trains);
	for (const AFGTrain* Train : Trains)
	{
		const FSTTrainState* State = IsValid(Train) ? FindTrainState(Train) : nullptr;
		const AFGRailroadTimeTable* TimeTable = IsValid(Train) && !(State && State->bManaged) ? Train->GetTimeTable() : nullptr;
		if (!TimeTable)
		{
			continue;
		}
		TArray<FTimeTableStop> Each;
		TimeTable->GetStops(Each);
		for (const FTimeTableStop& Stop : Each)
		{
			Stops.Add(ToRawPtr(Stop.Station));
		}
	}
	return Stops;
}

void ASTSubsystem::AllocateFlows()
{
	mFlows.Reset();
	for (FSTSupplier& Supplier : mSuppliers)
	{
		Supplier.Taken = 0.0;
	}
	for (int32 DemandIndex = 0; DemandIndex < mDemands.Num(); ++DemandIndex)
	{
		FSTDemand& Demand = mDemands[DemandIndex];
		Demand.Missing.Reset();
		AFGTrainStationIdentifier* Station = Demand.Station.Get();
		const AFGBuildableRailroadStation* Building = Station ? Station->GetStation() : nullptr;
		for (int32 SlotIndex = 0; SlotIndex < Demand.Slots.Num(); ++SlotIndex)
		{
			const FSTServiceSlot& Slot = Demand.Slots[SlotIndex];
			for (int32 Item = 0; Item < Slot.Items.Num(); ++Item)
			{
				TArray<int32> Candidates;
				TArray<STServiceMath::FOffer> Offers;
				bool bPushPull = false;
				// Suppliers a train with one locomotive reaches; if there are none, those a push-pull train reaches.
				for (const bool bBothEnds : {false, true})
				{
					for (int32 Index = 0; Index < mSuppliers.Num(); ++Index)
					{
						const FSTSupplier& Supplier = mSuppliers[Index];
						const AFGBuildableRailroadStation* From = Supplier.Station.IsValid() ? Supplier.Station->GetStation() : nullptr;
						if (Supplier.Item != Slot.Items[Item] || !From || !Building || From->GetTrackGraphID() != Building->GetTrackGraphID() || Supplier.Station == Demand.Station)
						{
							continue;
						}
						const float Travel = EstimateTravelSeconds(Supplier.Station.Get(), Station, bBothEnds);
						if (Travel < 0.f)
						{
							continue;
						}
						Candidates.Add(Index);
						Offers.Add({Travel, Supplier.Rate < 0.0 ? -1.0 : FMath::Max(0.0, Supplier.Rate - Supplier.Taken), Supplier.Score});
					}
					if (Candidates.Num() > 0)
					{
						bPushPull = bBothEnds;
						break;
					}
				}
				if (Candidates.Num() == 0)
				{
					Demand.Missing.AddUnique(STNames::Item(Slot.Items[Item].Get()));
					continue;
				}
				const TArray<double> Taken = STServiceMath::Allocate(FMath::Max(Slot.ItemRates[Item] * Demand.RunLevel, 1e-6), Offers);
				for (int32 Offer = 0; Offer < Taken.Num(); ++Offer)
				{
					if (Taken[Offer] > 0.0)
					{
						mSuppliers[Candidates[Offer]].Taken += Taken[Offer];
						mFlows.Add({Slot.Items[Item], Candidates[Offer], DemandIndex, SlotIndex, Taken[Offer], bPushPull});
					}
				}
			}
		}
	}
}

bool ASTSubsystem::UpdateRunLevels(const TSet<const AFGTrainStationIdentifier*>& OwnTimetables)
{
	// A relay (its items go on only to Supply platforms, the scan is sure, no train on its own timetable stops there) runs
	// at the largest share the flows take of any item it ships.
	bool bMoved = false;
	for (FSTDemand& Demand : mDemands)
	{
		double Level = 1.0;
		FString Most;
		const FStationRates* Rates = mStationRates.Find(Demand.Station);
		const FSTFactoryLinks* Links = Rates ? &Rates->Links : nullptr;
		if (Links && Links->bDemandSure && Links->DemandUses.Num() == 0 && Links->Outputs.Num() > 0)
		{
			Level = 0.0;
			for (const TWeakObjectPtr<AFGBuildableTrainPlatformCargo>& Output : Links->Outputs)
			{
				const FSTPlatformConfig* Config = FindPlatformConfig(Output.Get());
				const AFGTrainStationIdentifier* At = Output.IsValid() ? STLayout::GetIdentifier(STLayout::FindStation(Output.Get())) : nullptr;
				if (!Config || !At || OwnTimetables.Contains(At))
				{
					Level = 1.0;
					Most.Reset();
					break;
				}
				for (const FSTItemRule& Rule : Config->Items)
				{
					// Its Pull and Push suppliers of the item together.
					double Taken = 0.0;
					double Rate = 0.0;
					for (const FSTSupplier& Supplier : mSuppliers)
					{
						if (Supplier.Station.Get() == At && Supplier.Item.Get() == Rule.Item.Get() && Supplier.Rate > 0.0)
						{
							Taken += Supplier.Taken;
							Rate += Supplier.Rate;
						}
					}
					const double Share = Rate > 0.0 ? Taken / Rate : 1.0;
					if (Share >= Level)
					{
						Level = FMath::Min(Share, 1.0);
						Most = STNames::Item(Rule.Item.Get());
					}
				}
				if (Level >= 1.0)
				{
					break;
				}
			}
		}
		Demand.RunWhy = Level < 1.0 && !Most.IsEmpty()
			? FString::Printf(TEXT("its factory ships what it makes only by train, and services take %.0f %% of its %s (suppliers fed with less by train come first), so it gets %s for that share"),
				100.0 * Level, *Most, Level > 0.0 ? TEXT("trains") : TEXT("no trains"))
			: FString();
		bMoved |= FMath::Abs(Level - Demand.RunLevel) > 0.01;
		Demand.RunLevel = Level;
	}
	return bMoved;
}

void ASTSubsystem::RaisePriorities()
{
	TArray<FSTServiceSlot*> Slots;
	TMap<const AFGBuildableTrainPlatformCargo*, int32> IndexOf;
	for (FSTDemand& Demand : mDemands)
	{
		for (FSTServiceSlot& Slot : Demand.Slots)
		{
			IndexOf.Add(Slot.Platform.Get(), Slots.Add(&Slot));
		}
	}
	// A supplier's factory inputs feed the slots its flows go to while their demands run.
	TArray<STServiceMath::FFeed> Feeds;
	TSet<TPair<int32, int32>> Seen;
	for (const FSTFlow& Flow : mFlows)
	{
		const FSTDemand& Demand = mDemands[Flow.Demand];
		const FStationRates* Rates = Demand.RunLevel > 0.0 ? mStationRates.Find(mSuppliers[Flow.Supplier].Station) : nullptr;
		const int32* Fed = Rates ? IndexOf.Find(Demand.Slots[Flow.Slot].Platform.Get()) : nullptr;
		if (!Fed)
		{
			continue;
		}
		for (const TWeakObjectPtr<AFGBuildableTrainPlatformCargo>& Input : Rates->Links.Inputs)
		{
			const int32* Feeding = IndexOf.Find(Input.Get());
			if (Feeding && !Seen.Contains(TPair<int32, int32>(*Feeding, *Fed)))
			{
				Seen.Add(TPair<int32, int32>(*Feeding, *Fed));
				Feeds.Add({*Feeding, *Fed});
			}
		}
	}
	TArray<uint8> Levels;
	for (const FSTServiceSlot* Slot : Slots)
	{
		Levels.Add(static_cast<uint8>(Slot->Priority));
	}
	const TArray<int32> RaisedBy = STServiceMath::RaiseLevels(Levels, Feeds);
	for (int32 Index = 0; Index < Slots.Num(); ++Index)
	{
		Slots[Index]->Effective = static_cast<ESTPriority>(Levels[Index]);
		Slots[Index]->RaisedBy = RaisedBy[Index] != INDEX_NONE ? Slots[RaisedBy[Index]]->Station : TWeakObjectPtr<AFGTrainStationIdentifier>();
	}
}

void ASTSubsystem::FormServices()
{
	mServices.Reset();
	auto IsPushFlow = [this](const FSTFlow& Flow) { return mSuppliers[Flow.Supplier].Distribution == ESTDistribution::Push; };
	// Pull: each demand's flows from Pull suppliers make its service, its suppliers then it. A slot item Push suppliers
	// bring too counts at its Pull share; one only they bring is left out, and so is a slot left with no item.
	for (int32 DemandIndex = 0; DemandIndex < mDemands.Num(); ++DemandIndex)
	{
		const FSTDemand& Demand = mDemands[DemandIndex];
		FSTService Service;
		Service.Pulls.Add(Demand.Station);
		Service.Slots = Demand.Slots;
		// What its Pull (Key) and Push (Value) flows take, per slot and item.
		TMap<TPair<int32, UClass*>, TPair<double, double>> Taken;
		for (int32 FlowIndex = 0; FlowIndex < mFlows.Num(); ++FlowIndex)
		{
			const FSTFlow& Flow = mFlows[FlowIndex];
			if (Flow.Demand != DemandIndex)
			{
				continue;
			}
			TPair<double, double>& Each = Taken.FindOrAdd(TPair<int32, UClass*>(Flow.Slot, Flow.Item.Get()), TPair<double, double>(0.0, 0.0));
			(IsPushFlow(Flow) ? Each.Value : Each.Key) += Flow.Taken;
			if (!IsPushFlow(Flow))
			{
				Service.Sources.Add({Flow.Item, Flow.Supplier, Flow.Taken, Flow.Slot, FlowIndex});
				Service.bPushPullOnly |= Flow.bPushPull;
			}
		}
		TArray<int32> SlotNow;
		for (int32 SlotIndex = 0, Kept = 0; SlotIndex < Demand.Slots.Num(); ++SlotIndex)
		{
			FSTServiceSlot& Slot = Service.Slots[Kept];
			for (int32 Item = Slot.Items.Num() - 1; Item >= 0; --Item)
			{
				const TPair<double, double>* Each = Taken.Find(TPair<int32, UClass*>(SlotIndex, Slot.Items[Item].Get()));
				if (!Each || Each->Value <= 0.0)
				{
					continue;
				}
				Slot.Rate -= Slot.ItemRates[Item];
				if (Each->Key <= 0.0)
				{
					Slot.Items.RemoveAt(Item);
					Slot.ItemRates.RemoveAt(Item);
					continue;
				}
				Slot.ItemRates[Item] *= Each->Key / (Each->Key + Each->Value);
				Slot.Rate += Slot.ItemRates[Item];
			}
			SlotNow.Add(Slot.Items.Num() > 0 ? Kept++ : INDEX_NONE);
			if (Slot.Items.Num() == 0)
			{
				Service.Slots.RemoveAt(Kept);
			}
		}
		if (Service.Slots.Num() == 0)
		{
			continue;
		}
		for (FSTServiceSource& Source : Service.Sources)
		{
			Source.Slot = SlotNow[Source.Slot];
		}
		Service.bRateKnown = Demand.bRateKnown;
		Service.RunLevel = Demand.RunLevel;
		Service.RunWhy = Demand.RunWhy;
		Service.Missing = Demand.Missing;
		mServices.Add(MoveTemp(Service));
	}
	// Push: each station's flows from its Push suppliers make its push service, it then the consumers. A car per Push
	// platform shipping an item the flows take; an item's rate is what they take of it, shared over its Push platforms.
	TMap<AFGTrainStationIdentifier*, TArray<int32>> PushFlows;
	for (int32 FlowIndex = 0; FlowIndex < mFlows.Num(); ++FlowIndex)
	{
		if (IsPushFlow(mFlows[FlowIndex]))
		{
			PushFlows.FindOrAdd(mSuppliers[mFlows[FlowIndex].Supplier].Station.Get()).Add(FlowIndex);
		}
	}
	for (const TPair<AFGTrainStationIdentifier*, TArray<int32>>& Each : PushFlows)
	{
		AFGTrainStationIdentifier* Station = Each.Key;
		FSTService Service;
		Service.Pushes.Add(Station);
		TMap<UClass*, double> ItemTaken;
		TMap<UClass*, ESTPriority> ItemPriority;
		for (const int32 FlowIndex : Each.Value)
		{
			const FSTFlow& Flow = mFlows[FlowIndex];
			const FSTDemand& Demand = mDemands[Flow.Demand];
			ItemTaken.FindOrAdd(Flow.Item.Get(), 0.0) += Flow.Taken;
			ESTPriority& Priority = ItemPriority.FindOrAdd(Flow.Item.Get(), ESTPriority::Low);
			Priority = FMath::Max(Priority, Demand.Slots[Flow.Slot].Effective);
			Service.Sources.Add({Flow.Item, Flow.Supplier, Flow.Taken, INDEX_NONE, FlowIndex});
			Service.bPushPullOnly |= Flow.bPushPull;
			Service.bRateKnown |= Demand.bRateKnown;
		}
		const TArray<AFGBuildableTrainPlatform*> Platforms = STLayout::GetPlatforms(Station ? Station->GetStation() : nullptr);
		TArray<TPair<int32, const FSTPlatformConfig*>> Pushing;
		TMap<UClass*, int32> PlatformsOf;
		for (int32 Index = 0; Index < Platforms.Num(); ++Index)
		{
			const FSTPlatformConfig* Config = FindPlatformConfig(Cast<AFGBuildableTrainPlatformCargo>(Platforms[Index]));
			if (!Config || Config->Role != ESTRole::Supply || Config->Distribution != ESTDistribution::Push)
			{
				continue;
			}
			Pushing.Emplace(Index, Config);
			TSet<UClass*> Items;
			for (const FSTItemRule& Rule : Config->Items)
			{
				Items.Add(Rule.Item.Get());
			}
			for (UClass* Item : Items)
			{
				++PlatformsOf.FindOrAdd(Item, 0);
			}
		}
		for (const TPair<int32, const FSTPlatformConfig*>& Platform : Pushing)
		{
			FSTServiceSlot Slot;
			Slot.Station = Station;
			Slot.Index = Platform.Key;
			Slot.Platform = Platform.Value->Platform.Get();
			Slot.bFluid = STLayout::GetPlatformCargoType(Platform.Value->Platform) == EFreightCargoType::FCT_Liquid;
			Slot.Priority = ESTPriority::Low;
			for (const FSTItemRule& Rule : Platform.Value->Items)
			{
				UClass* Item = Rule.Item.Get();
				if (Item && ItemTaken.Contains(Item) && !Slot.Items.Contains(Item))
				{
					Slot.Items.Add(Item);
					Slot.ItemRates.Add(ItemTaken[Item] / FMath::Max(1, PlatformsOf.FindRef(Item)));
					Slot.Rate += Slot.ItemRates.Last();
					Slot.Priority = FMath::Max(Slot.Priority, ItemPriority[Item]);
				}
			}
			Slot.Effective = Slot.Priority;
			if (Slot.Items.Num() > 0)
			{
				Service.Slots.Add(MoveTemp(Slot));
			}
		}
		if (Service.Slots.Num() == 0)
		{
			continue;
		}
		for (FSTServiceSource& Source : Service.Sources)
		{
			Source.Slot = Service.Slots.IndexOfByPredicate([&Source](const FSTServiceSlot& Slot) { return Slot.Items.Contains(Source.Item); });
		}
		mServices.Add(MoveTemp(Service));
	}
	// Each service's rate, priority, round trip, need and supply share, and what is wrong with it.
	for (FSTService& Service : mServices)
	{
		// Its busiest slot's rate; its slots' highest priority.
		Service.Rate = 0.0;
		Service.Priority = ESTPriority::Low;
		for (const FSTServiceSlot& Slot : Service.Slots)
		{
			Service.Rate = FMath::Max(Service.Rate, Slot.Rate);
			Service.Priority = FMath::Max(Service.Priority, Slot.Effective);
		}
		// Round trip: the shortest round from its anchor through its other stations and back, with the stays.
		AFGTrainStationIdentifier* Station = Service.GetAnchor();
		TSet<AFGTrainStationIdentifier*> Visit;
		for (const FSTServiceSource& Source : Service.Sources)
		{
			Visit.Add(Service.IsPush() ? mDemands[mFlows[Source.Flow].Demand].Station.Get() : mSuppliers[Source.Supplier].Station.Get());
		}
		double RoundTrip = EstimateStaySeconds(Station);
		double Travel = 0.0;
		const TArray<AFGTrainStationIdentifier*> Round = OrderStops(Station, Visit.Array(), Service.bPushPullOnly, &Travel);
		RoundTrip += Travel;
		for (AFGTrainStationIdentifier* Each : Round)
		{
			RoundTrip += EstimateStaySeconds(Each);
			Service.Round.Add(Each);
		}
		Service.RoundTrip = RoundTrip;
		Service.Need = Service.Sources.Num() > 0 ? Service.Rate * Service.RunLevel * RoundTrip / 60.0 : 0.0;
		const FString Missing = FString::Join(Service.Missing, TEXT(", "));
		Service.ModelProblem = !Service.bRateKnown && Service.IsPush() ? FString(TEXT("no rate known for its consumers: set them up from their factories (station menu) so their machines are traced"))
			: !Service.bRateKnown ? FString(TEXT("no rate known: set the station up from its factory (station menu) so its machines are traced"))
			: Service.Sources.Num() == 0 ? FString::Printf(TEXT("no supplier of %s on its rail network"), *Missing)
			: Service.Missing.Num() > 0 ? FString::Printf(TEXT("no supplier of %s on its rail network; its service brings the rest"), *Missing)
			: Service.RunLevel <= 0.0 ? FString::Printf(TEXT("idle: %s"), *Service.RunWhy)
			: FString();
		Service.ModelCause = !Service.bRateKnown ? FString(TEXT("rate not known"))
			: Service.Missing.Num() > 0 ? FString::Printf(TEXT("no %s supplier"), *Missing)
			: Service.Sources.Num() > 0 && Service.RunLevel <= 0.0 ? FString(TEXT("output not needed now"))
			: FString();
		// What the suppliers can give: a supplier taken beyond its rate shares that rate out in proportion, and a service
		// needs only the trains that carry what it can get, so no train runs near empty for want of supply.
		double Wanted = 0.0;
		double Given = 0.0;
		for (const FSTServiceSource& Source : Service.Sources)
		{
			const FSTSupplier* Supplier = mSuppliers.IsValidIndex(Source.Supplier) ? &mSuppliers[Source.Supplier] : nullptr;
			const double Share = Supplier && Supplier->Rate >= 0.0 && Supplier->Taken > Supplier->Rate ? Supplier->Rate / Supplier->Taken : 1.0;
			Wanted += Source.Taken;
			Given += Source.Taken * Share;
		}
		Service.Supply = Wanted > 0.0 ? FMath::Clamp(Given / Wanted, 0.0, 1.0) : 1.0;
		Service.Need *= Service.Supply;
		if (Service.Supply < SupplyShortShare && Service.ModelProblem.IsEmpty())
		{
			Service.ModelProblem = Service.IsPush()
				? FString::Printf(TEXT("its Push platforms ship %.0f %% of what its consumers take from them at most, so it gets trains for that"), 100.0 * Service.Supply)
				: FString::Printf(TEXT("its suppliers can give %.0f %% of what it uses at most (they make less, or serve other services too), so it gets trains for that"),
					100.0 * Service.Supply);
			Service.ModelCause = FString::Printf(TEXT("supply %.0f %%"), 100.0 * Service.Supply);
		}
		Service.Problem = Service.ModelProblem;
		Service.Cause = Service.ModelCause;
	}
}

TArray<AFGTrainStationIdentifier*> ASTSubsystem::OrderStops(AFGTrainStationIdentifier* Anchor, const TArray<AFGTrainStationIdentifier*>& Stops, bool bPushPull,
	double* OutSeconds) const
{
	TArray<AFGTrainStationIdentifier*> Stations;
	Stations.Add(Anchor);
	Stations.Append(Stops);
	TArray<TArray<double>> Seconds;
	Seconds.SetNum(Stations.Num());
	for (int32 From = 0; From < Stations.Num(); ++From)
	{
		for (int32 To = 0; To < Stations.Num(); ++To)
		{
			Seconds[From].Add(From == To ? 0.0 : EstimateTravelSeconds(Stations[From], Stations[To], bPushPull));
		}
	}
	const TArray<int32> Order = STServiceMath::OrderRound(Seconds);
	TArray<AFGTrainStationIdentifier*> Ordered;
	for (const int32 Index : Order)
	{
		Ordered.Add(Stations[Index]);
	}
	if (OutSeconds)
	{
		// Legs with no known way count as none, as before.
		double Total = 0.0;
		int32 At = 0;
		for (int32 Step = 0; Step <= Order.Num(); ++Step)
		{
			const int32 Next = Step < Order.Num() ? Order[Step] : 0;
			Total += FMath::Max(0.0, Seconds[At][Next]);
			At = Next;
		}
		*OutSeconds = Total;
	}
	return Ordered;
}

const FSTService* ASTSubsystem::FindService(const FSTLoopKey& Key) const
{
	return Key.IsEmpty() ? nullptr : mServices.FindByPredicate([&Key](const FSTService& Each) { return Each.Matches(Key); });
}

FSTService* ASTSubsystem::FindService(const FSTLoopKey& Key)
{
	return const_cast<FSTService*>(static_cast<const ASTSubsystem*>(this)->FindService(Key));
}

const FSTService* ASTSubsystem::FindPullService(const AFGTrainStationIdentifier* Station) const
{
	return Station ? mServices.FindByPredicate([Station](const FSTService& Each)
	{
		return Each.Pulls.ContainsByPredicate([Station](const TWeakObjectPtr<AFGTrainStationIdentifier>& Pull) { return Pull.Get() == Station; });
	}) : nullptr;
}

const FSTService* ASTSubsystem::FindPushService(const AFGTrainStationIdentifier* Station) const
{
	return Station ? mServices.FindByPredicate([Station](const FSTService& Each)
	{
		return Each.Pushes.ContainsByPredicate([Station](const TWeakObjectPtr<AFGTrainStationIdentifier>& Push) { return Push.Get() == Station; });
	}) : nullptr;
}

const FSTDemand* ASTSubsystem::FindDemand(const AFGTrainStationIdentifier* Station) const
{
	return Station ? mDemands.FindByPredicate([Station](const FSTDemand& Each) { return Each.Station.Get() == Station; }) : nullptr;
}

double ASTSubsystem::GetTotalNeed() const
{
	double Total = 0.0;
	for (const FSTService& Service : mServices)
	{
		Total += Service.Trains.Num() > 0 || Service.Target > 0 ? Service.Need : 0.0;
	}
	return Total;
}

int32 ASTSubsystem::GetMismatch(const AFGTrain* Train, const FSTService& Service) const
{
	// The station itself holds one vehicle, each platform one more: the longest of its anchor stations (its consumers, or
	// its supplier).
	int32 Places = 0;
	for (const TArray<TWeakObjectPtr<AFGTrainStationIdentifier>>* List : {&Service.Pulls, &Service.Pushes})
	{
		for (const TWeakObjectPtr<AFGTrainStationIdentifier>& Each : *List)
		{
			const AFGBuildableRailroadStation* Station = Each.IsValid() ? Each->GetStation() : nullptr;
			Places = Station ? FMath::Max(Places, 1 + STLayout::GetPlatforms(Station).Num()) : Places;
		}
	}
	if (!Train || Places == 0)
	{
		return 0;
	}
	// Cars it carries nothing in, and how far its length (locomotives included) is from the station's.
	const int32 IdleCars = FMath::Max(0, STLayout::GetCars(Train).Num() - Service.Slots.Num());
	return IdleCars + FMath::Abs(STLayout::GetVehicles(Train).Num() - Places);
}

bool ASTSubsystem::FitsService(const AFGTrain* Train, const FSTService& Service, TArray<AFGFreightWagon*>& OutCars, FString& OutWhy, bool* bOutCarsFit) const
{
	OutCars.Reset();
	if (bOutCarsFit)
	{
		*bOutCarsFit = false;
	}
	for (const TArray<TWeakObjectPtr<AFGTrainStationIdentifier>>* List : {&Service.Pulls, &Service.Pushes})
	{
		for (const TWeakObjectPtr<AFGTrainStationIdentifier>& Anchor : *List)
		{
			if (!CanServe(Train, Anchor.Get()))
			{
				OutWhy = TEXT("not on its rail network");
				return false;
			}
		}
	}
	if (Service.bPushPullOnly && !IsPushPull(Train))
	{
		OutWhy = TEXT("its suppliers are reached only by backing out of a station, so it needs a locomotive at each end");
		return false;
	}
	// Each slot's car: from the first dock map at its station (the way round it was seen docking, else its lead
	// locomotive's).
	TMap<const AFGTrainStationIdentifier*, TArray<AFGRailroadVehicle*>> MapAt;
	for (const FSTServiceSlot& Slot : Service.Slots)
	{
		const AFGTrainStationIdentifier* Station = Slot.Station.Get();
		if (!MapAt.Contains(Station))
		{
			const TArray<TArray<AFGRailroadVehicle*>> Maps = GetDockMaps(Train, Station);
			if (Maps.Num() == 0)
			{
				OutWhy = TEXT("it has no locomotive to dock with");
				OutCars.Reset();
				return false;
			}
			MapAt.Add(Station, Maps[0]);
		}
		const TArray<AFGRailroadVehicle*>& Map = MapAt[Station];
		AFGFreightWagon* Car = Map.IsValidIndex(Slot.Index) ? Cast<AFGFreightWagon>(Map[Slot.Index]) : nullptr;
		if (!Car)
		{
			OutWhy = FString::Printf(TEXT("no freight car beside platform %d"), Slot.Index + 1);
			OutCars.Reset();
			return false;
		}
		// A freight car carries items or fluid, whichever it is given; cargo its service doesn't carry is unloaded first
		// (HoldsOtherCargo), so what it holds now doesn't matter.
		OutCars.Add(Car);
	}
	if (bOutCarsFit)
	{
		*bOutCarsFit = true;
	}
	// A push service: every consumer on its round gets something from its cars.
	for (const TWeakObjectPtr<AFGTrainStationIdentifier>& Consumer : Service.IsPush() ? Service.Round : TArray<TWeakObjectPtr<AFGTrainStationIdentifier>>())
	{
		FString Conflict;
		const bool bServed = GetPushUnloads(Train, Service, OutCars, Consumer.Get(), Conflict).Num() > 0;
		if (!bServed || !Conflict.IsEmpty())
		{
			OutWhy = bServed ? Conflict : FString::Printf(TEXT("none of its cars stands beside a Demand platform of %s that takes what the car carries"), *STLayout::Name(Consumer.Get()));
			OutCars.Reset();
			return false;
		}
	}
	return true;
}

void ASTSubsystem::AssignTrains()
{
	// Trains that can take a service: managed, not held, not driven by hand.
	TArray<FSTTrainState*> Available;
	for (FSTTrainState& State : mTrains)
	{
		if (State.bManaged && IsValid(State.Train) && !State.bHeld && !(State.Train->IsPlayerDriven() && !State.Train->IsSelfDrivingEnabled()))
		{
			Available.Add(&State);
		}
	}
	// The service each train is on now (index into mServices, INDEX_NONE for none).
	TMap<const FSTTrainState*, int32> OnNow;
	for (const FSTTrainState* State : Available)
	{
		OnNow.Add(State, mServices.IndexOfByPredicate([State](const FSTService& Each) { return Each.Matches(State->Loop); }));
	}
	auto ServiceOf = [&OnNow](const FSTTrainState* State)
	{
		const int32* Index = OnNow.Find(State);
		return Index ? *Index : INDEX_NONE;
	};
	// Which services each train fits, and how far its consist is from each one's stations (GetMismatch). A push service
	// keeps why the first train whose cars line up with its slots doesn't fit it.
	TMap<const FSTTrainState*, TArray<int32>> Fits;
	TMap<TPair<const FSTTrainState*, int32>, int32> Mismatch;
	TArray<int32> Fitting;
	Fitting.Init(0, mServices.Num());
	for (FSTService& Service : mServices)
	{
		Service.FitWhy.Reset();
	}
	for (const FSTTrainState* State : Available)
	{
		TArray<int32>& List = Fits.Add(State);
		for (int32 Index = 0; Index < mServices.Num(); ++Index)
		{
			TArray<AFGFreightWagon*> Cars;
			FString Why;
			bool bCarsFit = false;
			if (FitsService(State->Train, mServices[Index], Cars, Why, &bCarsFit))
			{
				List.Add(Index);
				++Fitting[Index];
				Mismatch.Add(TPair<const FSTTrainState*, int32>(State, Index), GetMismatch(State->Train, mServices[Index]));
			}
			else if (bCarsFit && mServices[Index].FitWhy.IsEmpty())
			{
				mServices[Index].FitWhy = FString::Printf(TEXT("%s: %s"), *STLayout::Name(State->Train), *Why);
			}
		}
	}
	auto MismatchOf = [&Mismatch](const FSTTrainState* State, int32 Index) { return Mismatch.FindRef(TPair<const FSTTrainState*, int32>(State, Index)); };
	// A new split only when what it depends on changed: the services, their sources and priority, the trains and what they
	// fit, or a service's rate (what its suppliers can give of it) by more than the Mods menu's share since the last
	// split. Moving a train costs a round or more, so small changes don't move any.
	FString Inputs;
	bool bRateMoved = false;
	for (const FSTService& Service : mServices)
	{
		const FString Id = Service.GetId();
		Inputs += FString::Printf(TEXT("%s:%d:%d;"), *Id, Service.Sources.Num(), static_cast<int32>(Service.Priority));
		const double Rate = Service.Rate * Service.RunLevel * Service.Supply;
		const double* Last = mSplitRates.Find(Id);
		bRateMoved |= !Last || FMath::Abs(Rate - *Last) > 0.01 * mSettings.ResplitPercent * FMath::Max3(Rate, *Last, 1e-3);
	}
	for (const FSTTrainState* State : Available)
	{
		Inputs += FString::Printf(TEXT("%p"), State->Train.Get());
		for (const int32 Index : Fits.FindRef(State))
		{
			Inputs += FString::Printf(TEXT(",%d"), Index);
		}
		Inputs += TEXT(";");
	}
	bool bResplit = Inputs != mSplitInputs || bRateMoved;
	// Whether a train stays on its service over that service's target: only while it carries cargo of that service the
	// consumer can take (it would have to get rid of it first, switching patterns). Leftovers of another service don't
	// count, nor cargo the consumer had no room for last time (FSTTrainState::bConsumerFull): before 0.62.0 any cargo kept
	// a train, so a consumer whose buffer was full kept every train it had (8 where 3 were wanted on 2026-12-03, adding to
	// the traffic that gridlocked around it).
	auto Keeps = [this](const FSTTrainState* State)
	{
		if (State->bHasJob && State->Job.Kind != ESTJobKind::Loop)
		{
			return true;
		}
		if (!State->bHasJob || State->bConsumerFull)
		{
			return false;
		}
		for (AFGFreightWagon* Car : STLayout::GetCars(State->Train))
		{
			for (const TPair<UClass*, int32>& Held : STLayout::GetCarCargo(Car))
			{
				const bool bService = State->Job.Legs.ContainsByPredicate([&](const FSTJobLeg& Leg)
				{
					return Leg.Work.ContainsByPredicate([&](const FSTCarWork& Work) { return Work.Car == Car && Work.Item == Held.Key; });
				});
				if (bService)
				{
					return true;
				}
			}
		}
		return false;
	};
	// Given its service less than a round trip ago: it stays there, so a train isn't moved back and forth between services
	// (before 0.68.0 one went Nitric Acid, Heavy Oil Residue, Nitric Acid in 7 min and sank its Heavy Oil Residue).
	auto Settling = [this, &ServiceOf](const FSTTrainState* State)
	{
		const int32 Index = State->ServiceSince > 0.0 ? ServiceOf(State) : INDEX_NONE;
		return mServices.IsValidIndex(Index) && Now() - State->ServiceSince < mServices[Index].RoundTrip;
	};
	// Joined by a player's Manage and still settling: on top of its service's target.
	auto Extra = [&Settling](const FSTTrainState* State) { return State->bJoined && Settling(State); };
	// The targets: all trains that fit some service, split by need over the services some train fits.
	TArray<double> Needs;
	TArray<uint8> Tiers;
	for (int32 Index = 0; Index < mServices.Num(); ++Index)
	{
		FSTService& Service = mServices[Index];
		// The split's own reasons are worked out afresh each time.
		Service.Problem = Service.ModelProblem;
		Service.Cause = Service.ModelCause;
		Tiers.Add(static_cast<uint8>(Service.Priority));
		if (Fitting[Index] == 0 && Service.Problem.IsEmpty() && !Service.FitWhy.IsEmpty())
		{
			Service.Problem = FString::Printf(TEXT("no managed train serves every consumer on its round (%s)"), *Service.FitWhy);
			Service.Cause = TEXT("no train serves all its consumers");
		}
		if (Fitting[Index] == 0 && Service.Problem.IsEmpty())
		{
			// The platforms it needs a freight car beside.
			TArray<FString> Platforms;
			for (const FSTServiceSlot& Slot : Service.Slots)
			{
				Platforms.Add(FString::FromInt(Slot.Index + 1));
			}
			Service.Problem = FString::Printf(TEXT("no managed train on its rail network has a freight car beside platform%s %s"), Platforms.Num() > 1 ? TEXT("s") : TEXT(""),
				*FString::Join(Platforms, TEXT(", ")));
			Service.Cause = TEXT("no train has cars beside its platforms");
		}
		Needs.Add(Fitting[Index] > 0 ? Service.Need : 0.0);
	}
	int32 Usable = 0;
	for (const FSTTrainState* State : Available)
	{
		Usable += Fits.FindRef(State).Num() > 0 ? 1 : 0;
	}
	const TArray<int32> Targets = STServiceMath::SplitByPriority(Needs, Tiers, Fitting, Usable);
	TArray<TArray<FSTTrainState*>> On;
	On.SetNum(mServices.Num());
	// A service over its target with a train that may move and fits a service short of its own: split again.
	{
		TArray<int32> Current;
		Current.Init(0, mServices.Num());
		for (const FSTTrainState* State : Available)
		{
			const int32 Index = ServiceOf(State);
			if (Index != INDEX_NONE && !Extra(State))
			{
				++Current[Index];
			}
		}
		for (const FSTTrainState* State : Available)
		{
			const int32 Index = ServiceOf(State);
			if (bResplit || Index == INDEX_NONE || Current[Index] <= Targets[Index] || Keeps(State) || Settling(State))
			{
				continue;
			}
			for (const int32 Other : Fits.FindRef(State))
			{
				if (Other != Index && Current[Other] < Targets[Other])
				{
					UE_LOG(LogSmartTrains, Log, TEXT("SPLIT again: %s has %d trains for a target of %d and %s may move to %s (%d of %d)"), *mServices[Index].GetName(),
						Current[Index], Targets[Index], *STLayout::Name(State->Train), *mServices[Other].GetName(), Current[Other], Targets[Other]);
					bResplit = true;
					break;
				}
			}
		}
	}
	if (!bResplit)
	{
		// Unchanged: every train keeps its service.
		for (FSTTrainState* State : Available)
		{
			const int32 Index = ServiceOf(State);
			if (On.IsValidIndex(Index))
			{
				On[Index].Add(State);
			}
		}
	}
	else
	{
		mSplitInputs = Inputs;
		mSplitRates.Reset();
		for (const FSTService& Service : mServices)
		{
			mSplitRates.Add(Service.GetId(), Service.Rate * Service.RunLevel * Service.Supply);
		}
		// Each train keeps its service while it fits there and the service isn't over its target, and a train carrying that
		// service's cargo keeps it anyway (Keeps): moved loaded, it has to get rid of that cargo first (switching patterns),
		// which costs far more than a round over target. The next split moves it once it has delivered. The fullest
		// trains keep their places first, so the emptiest move (they have least to get rid of).
		TArray<FSTTrainState*> Fullest = Available;
		TMap<const FSTTrainState*, double> Fill;
		for (const FSTTrainState* State : Fullest)
		{
			Fill.Add(State, STLayout::GetFillShare(State->Train));
		}
		Fullest.StableSort([&Fill](const FSTTrainState& A, const FSTTrainState& B) { return Fill.FindRef(&A) > Fill.FindRef(&B); });
		TArray<FSTTrainState*> Free;
		TArray<int32> ExtraOn;
		ExtraOn.Init(0, mServices.Num());
		for (FSTTrainState* State : Fullest)
		{
			const int32 Index = ServiceOf(State);
			if (On.IsValidIndex(Index) && Fits.FindRef(State).Contains(Index) && (On[Index].Num() - ExtraOn[Index] < Targets[Index] || Keeps(State) || Settling(State)))
			{
				On[Index].Add(State);
				ExtraOn[Index] += Extra(State) ? 1 : 0;
			}
			else
			{
				Free.Add(State);
			}
		}
		// Services short of their target take free trains that fit them, pair by pair: the train whose consist matches the
		// stations best first (GetMismatch), then the service furthest short, then empty trains, then the nearest.
		auto Distance = [this](const FSTTrainState* State, const FSTService& Service)
		{
			const float Travel = State->LastStation ? EstimateTravelSeconds(State->LastStation.Get(), Service.GetAnchor(), IsPushPull(State->Train)) : -1.f;
			return Travel >= 0.f ? Travel : TNumericLimits<float>::Max() / 2.f;
		};
		for (;;)
		{
			int32 Best = INDEX_NONE;
			FSTTrainState* Pick = nullptr;
			int32 PickMismatch = 0;
			bool bPickEmpty = false;
			float PickDistance = 0.f;
			for (int32 Index = 0; Index < mServices.Num(); ++Index)
			{
				const int32 Short = Targets[Index] - On[Index].Num();
				if (Short <= 0)
				{
					continue;
				}
				for (FSTTrainState* State : Free)
				{
					if (!Fits.FindRef(State).Contains(Index))
					{
						continue;
					}
					const int32 Off = MismatchOf(State, Index);
					const bool bEmpty = GetCargo(State->Train).Num() == 0;
					const int32 BestShort = Best != INDEX_NONE ? Targets[Best] - On[Best].Num() : 0;
					bool bBetter = !Pick || Off < PickMismatch;
					if (Pick && Off == PickMismatch)
					{
						bBetter = Short > BestShort || (Short == BestShort && ((bEmpty && !bPickEmpty)
							|| (bEmpty == bPickEmpty && Distance(State, mServices[Index]) < PickDistance)));
					}
					if (bBetter)
					{
						Best = Index;
						Pick = State;
						PickMismatch = Off;
						bPickEmpty = bEmpty;
						PickDistance = Distance(State, mServices[Index]);
					}
				}
			}
			if (!Pick)
			{
				break;
			}
			On[Best].Add(Pick);
			Free.Remove(Pick);
		}
		// Trains left over (the services they fit are full): each goes where its consist matches best, then where it fits
		// that is furthest below its share.
		for (FSTTrainState* State : Free)
		{
			int32 Best = INDEX_NONE;
			for (const int32 Index : Fits.FindRef(State))
			{
				if (Needs[Index] <= 0.0)
				{
					continue;
				}
				const double Ratio = Needs[Index] / (On[Index].Num() + 1.0);
				const int32 Off = MismatchOf(State, Index);
				const int32 BestOff = Best != INDEX_NONE ? MismatchOf(State, Best) : 0;
				if (Best == INDEX_NONE || Off < BestOff || (Off == BestOff && Ratio > Needs[Best] / (On[Best].Num() + 1.0)))
				{
					Best = Index;
				}
			}
			if (Best != INDEX_NONE)
			{
				On[Best].Add(State);
			}
		}
	}
	// The result into the trains and the services.
	for (FSTTrainState* State : Available)
	{
		int32 After = INDEX_NONE;
		for (int32 Index = 0; Index < mServices.Num() && After == INDEX_NONE; ++Index)
		{
			After = On[Index].Contains(State) ? Index : INDEX_NONE;
		}
		const FSTLoopKey Before = State->Loop;
		const bool bMoved = After == INDEX_NONE ? !Before.IsEmpty() : !mServices[After].Matches(Before);
		State->Loop = After != INDEX_NONE ? mServices[After].GetKey() : FSTLoopKey();
		State->ServiceSince = bMoved ? Now() : State->ServiceSince;
		State->bJoined = State->bJoined && !bMoved && Settling(State);
		State->IdleReason = After != INDEX_NONE ? FString() : Fits.FindRef(State).Num() == 0 ? FString(TEXT("its cars line up with no consumer's pattern"))
			: FString(TEXT("no consumer it fits has a known need"));
		if (bMoved)
		{
			UE_LOG(LogSmartTrains, Log, TEXT("SERVICE %s: %s (was %s)"), *STLayout::Name(State->Train), After != INDEX_NONE ? *FString::Printf(TEXT("serves %s"), *mServices[After].GetName())
				: *FString::Printf(TEXT("no service: %s"), *State->IdleReason), Before.IsEmpty() ? TEXT("none") : *Before.GetName());
		}
	}
	for (int32 Index = 0; Index < mServices.Num(); ++Index)
	{
		FSTService& Service = mServices[Index];
		Service.Target = Targets[Index];
		Service.Trains.Reset();
		for (const FSTTrainState* State : On[Index])
		{
			Service.Trains.Add(State->Train.Get());
		}
	}
	for (FSTService& Service : mServices)
	{
		if (Service.Trains.Num() == 0 && Service.Problem.IsEmpty())
		{
			const bool bOutranked = mServices.ContainsByPredicate([&Service](const FSTService& Each) { return Each.Priority > Service.Priority && Each.Trains.Num() > 0; });
			Service.Problem = bOutranked ? TEXT("unserved: higher-priority services take the trains it fits until they have their full need")
				: TEXT("unserved: fewer trains than consumers, and its share is among the smallest");
			Service.Cause = bOutranked ? TEXT("higher priority services come first") : TEXT("fewer trains than consumers");
		}
	}
	if (bResplit)
	{
		TArray<FString> Parts;
		for (const FSTService& Service : mServices)
		{
			const bool bRaised = !Service.DescribeRaise().IsEmpty();
			Parts.Add(FString::Printf(TEXT("%s %d (need %.2f%s)"), *Service.GetName(), Service.Trains.Num(), Service.Need,
				Service.Priority == ESTPriority::Medium && !bRaised ? TEXT("") : *FString::Printf(TEXT(", %s%s"), STNames::Priority(Service.Priority), bRaised ? TEXT(" (raised)") : TEXT(""))));
		}
		UE_LOG(LogSmartTrains, Log, TEXT("SPLIT %d trains over %d consumers: %s"), Usable, mServices.Num(), *FString::Join(Parts, TEXT(", ")));
	}
}

void ASTSubsystem::JoinNearestService(FSTTrainState& State)
{
	AFGTrain* Train = State.Train;
	const AFGRailroadVehicle* Front = IsValid(Train) ? Train->GetFirstVehicle() : nullptr;
	if (!Front)
	{
		return;
	}
	// Services it fits with a need, by straight line to their consumer; the nearest few by rail decide.
	constexpr int32 ByRail = 5;
	const FVector At = Front->GetActorLocation();
	TArray<TPair<double, int32>> Near;
	for (int32 Index = 0; Index < mServices.Num(); ++Index)
	{
		const FSTService& Service = mServices[Index];
		const AFGTrainStationIdentifier* Anchor = Service.GetAnchor();
		const AFGBuildableRailroadStation* Building = Anchor ? Anchor->GetStation() : nullptr;
		TArray<AFGFreightWagon*> Cars;
		FString Why;
		if (Building && Service.Need > 0.0 && FitsService(Train, Service, Cars, Why))
		{
			Near.Add({FVector::Dist(At, Building->GetActorLocation()), Index});
		}
	}
	Near.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& B) { return A.Key < B.Key; });
	int32 Best = INDEX_NONE;
	double BestLength = TNumericLimits<double>::Max();
	for (int32 Rank = 0; Rank < Near.Num() && Rank < ByRail; ++Rank)
	{
		TArray<const AFGBuildableRailroadTrack*> Tracks;
		if (!FindGameRoute(Train, mServices[Near[Rank].Value].GetAnchor()->GetStation(), Tracks))
		{
			continue;
		}
		double Length = 0.0;
		for (const AFGBuildableRailroadTrack* Track : Tracks)
		{
			Length += Track->GetLength();
		}
		if (Length < BestLength)
		{
			BestLength = Length;
			Best = Near[Rank].Value;
		}
	}
	if (Best == INDEX_NONE)
	{
		UE_LOG(LogSmartTrains, Log, TEXT("SERVICE %s: no consumer it fits with a need is reachable from where it stands; the next split gives it a service"), *STLayout::Name(Train));
		return;
	}
	State.Loop = mServices[Best].GetKey();
	State.ServiceSince = Now();
	State.bJoined = true;
	UE_LOG(LogSmartTrains, Log, TEXT("SERVICE %s: serves %s (joined the nearest consumer it fits, %.1f km by rail)"), *STLayout::Name(Train), *mServices[Best].GetName(),
		BestLength / 100000.0);
}
