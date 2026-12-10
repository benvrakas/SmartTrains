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
#include "STLoopMath.h"
#include "STStationSetup.h"
#include "STSubsystem.h"

namespace
{
	// The consumers and suppliers are worked out again at most this often. [s]
	constexpr double ModelSeconds = 30.0;
	// Below this share of its rate from its suppliers, a consumer is shown as short of supply.
	constexpr double SupplyShortShare = 0.9;
	// Passes of the plan that work out relays' run levels from what the pass before took of their output (Docs/
	// Architecture.md, "Relays"); a chain of relays deeper than this settles over the next plans.
	constexpr int32 RelayPasses = 4;
	// A station's factory is scanned again for its most rates after this long (one station per loop check), so a factory
	// built or changed in steps catches up within minutes. [s]
	constexpr double RateScanSeconds = 300.0;
	// Auto Trains travel-time questions per loop check. [calls]
	constexpr int32 AtTravelCallsPerCheck = 4;

	// Car loads per minute of a rate in the item's inventory unit per minute (litres for fluids).
	double ToCarLoads(UClass* Item, double PerMinute)
	{
		const double Capacity = Item ? STLayout::GetCarCapacity(nullptr, Item) : 0.0;
		return Capacity > 0.0 ? PerMinute / Capacity : 0.0;
	}
}

//~ The plan

void ASTSubsystem::CheckLoops()
{
	ReadSettings();
	mAtTravelCallsLeft = AtTravelCallsPerCheck;
	StepRateScan();
	const double Time = Now();
	if (bCheckSoon || Time - mModelAt >= ModelSeconds || mConsumers.Num() == 0)
	{
		mModelAt = Time;
		BuildLoopModel();
	}
	bCheckSoon = false;
	AssignTrains();
	UpdateUse();
	for (FSTTrainState& State : mTrains)
	{
		// A loop written to start at the station the train just left is written again.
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
		// Every managed train that isn't simply on its loop (switching, given up, without a job, a self-driving error, a
		// job running over 10 minutes): what it is doing and why, so a train that holds others up is plain in the log.
		for (const FSTTrainState& State : mTrains)
		{
			AFGTrain* Train = State.Train;
			if (!State.bManaged || !IsValid(Train))
			{
				continue;
			}
			const double Age = State.bHasJob ? Time - State.Job.StartedAt : -1.0;
			const bool bOnLoop = State.bHasJob && State.Job.Kind == ESTJobKind::Loop;
			if (bOnLoop && State.SelfDrivingError == 0 && Age < 600.0)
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

void ASTSubsystem::BuildLoopModel()
{
	mConsumers.Reset();
	mSuppliers.Reset();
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
	// Suppliers, per station and item.
	for (TPair<AFGTrainStationIdentifier*, TArray<TPair<int32, const FSTPlatformConfig*>>>& Each : ByStation)
	{
		const FStationRates* Rates = mStationRates.Find(Each.Key);
		TSet<UClass*> Items;
		for (const TPair<int32, const FSTPlatformConfig*>& Platform : Each.Value)
		{
			for (const FSTItemRule& Rule : Platform.Value->Items)
			{
				if (Platform.Value->Role == ESTRole::Supply && Rule.Item)
				{
					Items.Add(Rule.Item.Get());
				}
			}
		}
		for (UClass* Item : Items)
		{
			FSTSupplier& Supplier = mSuppliers.AddDefaulted_GetRef();
			Supplier.Station = Each.Key;
			Supplier.Item = Item;
			const double* Scanned = Rates ? Rates->Out.Find(Item) : nullptr;
			const double PerMinute = Scanned && *Scanned > 0.0 ? *Scanned : STSetup::GetRecipeRate(MachinesOf(Each.Value, ESTRole::Supply, Item), Item, true);
			Supplier.Rate = PerMinute > 0.0 ? ToCarLoads(Item, PerMinute) : -1.0;
		}
	}
	// Consumers: each station with Demand platforms, its slots in platform order.
	for (TPair<AFGTrainStationIdentifier*, TArray<TPair<int32, const FSTPlatformConfig*>>>& Each : ByStation)
	{
		Each.Value.Sort([](const TPair<int32, const FSTPlatformConfig*>& A, const TPair<int32, const FSTPlatformConfig*>& B) { return A.Key < B.Key; });
		FSTConsumer Consumer;
		Consumer.Station = Each.Key;
		Consumer.Priority = GetStationPriority(Each.Key);
		TMap<UClass*, int32> SlotsOf;
		for (const TPair<int32, const FSTPlatformConfig*>& Platform : Each.Value)
		{
			if (Platform.Value->Role != ESTRole::Demand)
			{
				continue;
			}
			FSTLoopSlot& Slot = Consumer.Slots.AddDefaulted_GetRef();
			Slot.Index = Platform.Key;
			Slot.Platform = Platform.Value->Platform.Get();
			Slot.bFluid = STLayout::GetPlatformCargoType(Platform.Value->Platform) == EFreightCargoType::FCT_Liquid;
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
				Consumer.Slots.Pop();
			}
		}
		if (Consumer.Slots.Num() == 0)
		{
			continue;
		}
		// Rates: the station's use of each item (the scan's, else its machines' recipes) shared over the slots that take it.
		const FStationRates* Rates = mStationRates.Find(Each.Key);
		for (FSTLoopSlot& Slot : Consumer.Slots)
		{
			for (const TWeakObjectPtr<UClass>& Item : Slot.Items)
			{
				const double* Scanned = Rates ? Rates->In.Find(Item) : nullptr;
				const double AtStation = Scanned && *Scanned > 0.0 ? *Scanned : STSetup::GetRecipeRate(MachinesOf(Each.Value, ESTRole::Demand, Item.Get()), Item.Get(), false);
				const double PerMinute = AtStation / FMath::Max(1, SlotsOf.FindRef(Item.Get()));
				Slot.ItemRates.Add(ToCarLoads(Item.Get(), PerMinute));
				Slot.Rate += Slot.ItemRates.Last();
			}
			Consumer.Rate = FMath::Max(Consumer.Rate, Slot.Rate);
		}
		Consumer.bRateKnown = Consumer.Rate > 0.0;
		mConsumers.Add(MoveTemp(Consumer));
	}
	// Biggest consumers take suppliers first.
	mConsumers.Sort([](const FSTConsumer& A, const FSTConsumer& B) { return A.Rate > B.Rate; });

	// Supplier scores (Docs/Architecture.md, "Relays"): car loads trains bring a supplier's factory per car load it
	// ships, 0 when it takes nothing by train, runs anyway for a use on site, or the scan isn't sure.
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
			const FSTLoopSlot* Slot = nullptr;
			for (const FSTConsumer& Consumer : mConsumers)
			{
				Slot = Slot ? Slot : Consumer.Slots.FindByPredicate([&Input](const FSTLoopSlot& Each) { return Each.Platform == Input; });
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
		Supplier.ScoreWhy = FString::Printf(TEXT("trains bring its factory %.2f car loads for each it ships, so loops take from suppliers fed with less by train first"),
			Supplier.Score);
	}

	// Stations a train on its own timetable stops at: what it takes there isn't counted, so a relay shipping there runs
	// at its full rate.
	TSet<const AFGTrainStationIdentifier*> OwnTimetables;
	if (AFGRailroadSubsystem* Railroad = AFGRailroadSubsystem::Get(GetWorld()))
	{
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
			TArray<FTimeTableStop> Stops;
			TimeTable->GetStops(Stops);
			for (const FTimeTableStop& Stop : Stops)
			{
				OwnTimetables.Add(ToRawPtr(Stop.Station));
			}
		}
	}

	// Each consumer's sources at its run level: each slot item from the suppliers of it on the same rail network, lowest
	// score first, then nearest, within their spare rate; then its round trip and need.
	auto AllocateSources = [&]()
	{
		for (FSTSupplier& Supplier : mSuppliers)
		{
			Supplier.Taken = 0.0;
		}
		for (FSTConsumer& Consumer : mConsumers)
		{
			Consumer.Sources.Reset();
			Consumer.bPushPullOnly = false;
			AFGTrainStationIdentifier* Station = Consumer.Station.Get();
			const AFGBuildableRailroadStation* Building = Station ? Station->GetStation() : nullptr;
			TArray<FString> Missing;
			TSet<AFGTrainStationIdentifier*> Visit;
			for (int32 SlotIndex = 0; SlotIndex < Consumer.Slots.Num(); ++SlotIndex)
			{
				const FSTLoopSlot& Slot = Consumer.Slots[SlotIndex];
				for (int32 Item = 0; Item < Slot.Items.Num(); ++Item)
				{
					TArray<int32> Candidates;
					TArray<STLoopMath::FOffer> Offers;
					// Suppliers a train with one locomotive reaches; if there are none, those a push-pull train reaches.
					for (const bool bPushPull : {false, true})
					{
						for (int32 Index = 0; Index < mSuppliers.Num(); ++Index)
						{
							const FSTSupplier& Supplier = mSuppliers[Index];
							const AFGBuildableRailroadStation* From = Supplier.Station.IsValid() ? Supplier.Station->GetStation() : nullptr;
							if (Supplier.Item != Slot.Items[Item] || !From || !Building || From->GetTrackGraphID() != Building->GetTrackGraphID() || Supplier.Station == Consumer.Station)
							{
								continue;
							}
							const float Travel = EstimateTravelSeconds(Supplier.Station.Get(), Station, bPushPull);
							if (Travel < 0.f)
							{
								continue;
							}
							Candidates.Add(Index);
							Offers.Add({Travel, Supplier.Rate < 0.0 ? -1.0 : FMath::Max(0.0, Supplier.Rate - Supplier.Taken), Supplier.Score});
						}
						if (Candidates.Num() > 0)
						{
							Consumer.bPushPullOnly |= bPushPull;
							break;
						}
					}
					if (Candidates.Num() == 0)
					{
						Missing.AddUnique(STNames::Item(Slot.Items[Item].Get()));
						continue;
					}
					const TArray<double> Taken = STLoopMath::Allocate(FMath::Max(Slot.ItemRates[Item] * Consumer.RunLevel, 1e-6), Offers);
					for (int32 Offer = 0; Offer < Taken.Num(); ++Offer)
					{
						if (Taken[Offer] > 0.0)
						{
							FSTSupplier& Supplier = mSuppliers[Candidates[Offer]];
							Supplier.Taken += Taken[Offer];
							Consumer.Sources.Add({Slot.Items[Item], Candidates[Offer], Taken[Offer], SlotIndex});
							Visit.Add(Supplier.Station.Get());
						}
					}
				}
			}
			// Round trip: the shortest round from the consumer through its suppliers and back, with the stays.
			double RoundTrip = EstimateStaySeconds(Station);
			double Travel = 0.0;
			const TArray<AFGTrainStationIdentifier*> Round = OrderPickups(Station, Visit.Array(), Consumer.bPushPullOnly, &Travel);
			RoundTrip += Travel;
			for (const AFGTrainStationIdentifier* Each : Round)
			{
				RoundTrip += EstimateStaySeconds(Each);
			}
			Consumer.RoundTrip = RoundTrip;
			Consumer.Need = Consumer.Sources.Num() > 0 ? Consumer.Rate * Consumer.RunLevel * RoundTrip / 60.0 : 0.0;
			Consumer.Problem = !Consumer.bRateKnown ? FString(TEXT("no rate known: set the station up from its factory (station menu) so its machines are traced"))
				: Consumer.Sources.Num() == 0 ? FString::Printf(TEXT("no supplier of %s on its rail network"), *FString::Join(Missing, TEXT(", ")))
				: Missing.Num() > 0 ? FString::Printf(TEXT("no supplier of %s on its rail network; its loop brings the rest"), *FString::Join(Missing, TEXT(", ")))
				: Consumer.RunLevel <= 0.0 ? FString::Printf(TEXT("idle: %s"), *Consumer.RunWhy)
				: FString();
			Consumer.Cause = !Consumer.bRateKnown ? FString(TEXT("rate not known"))
				: Missing.Num() > 0 ? FString::Printf(TEXT("no %s supplier"), *FString::Join(Missing, TEXT(", ")))
				: Consumer.Sources.Num() > 0 && Consumer.RunLevel <= 0.0 ? FString(TEXT("output not needed now"))
				: FString();
			Consumer.Missing = Missing;
			Consumer.ModelProblem = Consumer.Problem;
			Consumer.ModelCause = Consumer.Cause;
		}
	};

	// Run levels from what the last pass took: a relay (its items go on only to Supply platforms, the scan is sure, no
	// train on its own timetable stops there) runs at the largest share taken of any item it ships. True if one moved.
	auto UpdateRunLevels = [&]()
	{
		bool bMoved = false;
		for (FSTConsumer& Consumer : mConsumers)
		{
			double Level = 1.0;
			FString Most;
			const FStationRates* Rates = mStationRates.Find(Consumer.Station);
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
						const FSTSupplier* Supplier = mSuppliers.FindByPredicate([&](const FSTSupplier& Each) { return Each.Station.Get() == At && Each.Item.Get() == Rule.Item.Get(); });
						const double Share = Supplier && Supplier->Rate > 0.0 ? Supplier->Taken / Supplier->Rate : 1.0;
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
			Consumer.RunWhy = Level < 1.0 && !Most.IsEmpty()
				? FString::Printf(TEXT("its factory ships what it makes only by train, and loops take %.0f %% of its %s (suppliers fed with less by train come first), so it gets %s for that share"),
					100.0 * Level, *Most, Level > 0.0 ? TEXT("trains") : TEXT("no trains"))
				: FString();
			bMoved |= FMath::Abs(Level - Consumer.RunLevel) > 0.01;
			Consumer.RunLevel = Level;
		}
		return bMoved;
	};

	// Relays (Docs/Architecture.md, "Relays"): every factory at its full rate first, then each relay at the share of its
	// output the pass before took, until those shares settle.
	for (int32 Pass = 0;; ++Pass)
	{
		AllocateSources();
		if (Pass + 1 >= RelayPasses || !UpdateRunLevels())
		{
			break;
		}
	}
	// What the suppliers can give: a supplier taken beyond its rate shares that rate out in proportion, and a consumer
	// needs only the trains that carry what it can get, so no train runs near empty for want of supply.
	for (FSTConsumer& Consumer : mConsumers)
	{
		double Wanted = 0.0;
		double Given = 0.0;
		for (const FSTLoopSource& Source : Consumer.Sources)
		{
			const FSTSupplier* Supplier = mSuppliers.IsValidIndex(Source.Supplier) ? &mSuppliers[Source.Supplier] : nullptr;
			const double Share = Supplier && Supplier->Rate >= 0.0 && Supplier->Taken > Supplier->Rate ? Supplier->Rate / Supplier->Taken : 1.0;
			Wanted += Source.Taken;
			Given += Source.Taken * Share;
		}
		Consumer.Supply = Wanted > 0.0 ? FMath::Clamp(Given / Wanted, 0.0, 1.0) : 1.0;
		Consumer.Need *= Consumer.Supply;
		if (Consumer.Supply < SupplyShortShare && Consumer.ModelProblem.IsEmpty())
		{
			Consumer.ModelProblem = FString::Printf(TEXT("its suppliers can give %.0f %% of what it uses at most (they make less, or serve other loops too), so it gets trains for that"),
				100.0 * Consumer.Supply);
			Consumer.ModelCause = FString::Printf(TEXT("supply %.0f %%"), 100.0 * Consumer.Supply);
			Consumer.Problem = Consumer.ModelProblem;
			Consumer.Cause = Consumer.ModelCause;
		}
	}
	UE_LOG(LogSmartTrains, Verbose, TEXT("LOOPS model: %d consumers, %d supplier items"), mConsumers.Num(), mSuppliers.Num());
}

TArray<AFGTrainStationIdentifier*> ASTSubsystem::OrderPickups(AFGTrainStationIdentifier* Consumer, const TArray<AFGTrainStationIdentifier*>& Pickups, bool bPushPull,
	double* OutSeconds) const
{
	TArray<AFGTrainStationIdentifier*> Stations;
	Stations.Add(Consumer);
	Stations.Append(Pickups);
	TArray<TArray<double>> Seconds;
	Seconds.SetNum(Stations.Num());
	for (int32 From = 0; From < Stations.Num(); ++From)
	{
		for (int32 To = 0; To < Stations.Num(); ++To)
		{
			Seconds[From].Add(From == To ? 0.0 : EstimateTravelSeconds(Stations[From], Stations[To], bPushPull));
		}
	}
	const TArray<int32> Order = STLoopMath::OrderRound(Seconds);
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

const FSTConsumer* ASTSubsystem::FindConsumer(const AFGTrainStationIdentifier* Station) const
{
	return Station ? mConsumers.FindByPredicate([Station](const FSTConsumer& Each) { return Each.Station.Get() == Station; }) : nullptr;
}

int32 ASTSubsystem::GetMismatch(const AFGTrain* Train, const FSTConsumer& Consumer) const
{
	const AFGTrainStationIdentifier* Identifier = Consumer.Station.Get();
	const AFGBuildableRailroadStation* Station = Identifier ? Identifier->GetStation() : nullptr;
	if (!Train || !Station)
	{
		return 0;
	}
	// Cars it carries nothing in, and how far its length (locomotives included) is from the station's: the station
	// itself holds one vehicle, each platform one more.
	const int32 IdleCars = FMath::Max(0, STLayout::GetCars(Train).Num() - Consumer.Slots.Num());
	const int32 Places = 1 + STLayout::GetPlatforms(Station).Num();
	return IdleCars + FMath::Abs(STLayout::GetVehicles(Train).Num() - Places);
}

bool ASTSubsystem::FitsConsumer(const AFGTrain* Train, const FSTConsumer& Consumer, TArray<AFGFreightWagon*>& OutCars, FString& OutWhy) const
{
	OutCars.Reset();
	const AFGTrainStationIdentifier* Station = Consumer.Station.Get();
	if (!CanServe(Train, Station))
	{
		OutWhy = TEXT("not on its rail network");
		return false;
	}
	if (Consumer.bPushPullOnly && !IsPushPull(Train))
	{
		OutWhy = TEXT("its suppliers are reached only by backing out of a station, so it needs a locomotive at each end");
		return false;
	}
	const TArray<TArray<AFGRailroadVehicle*>> Maps = GetDockMaps(Train, Station);
	if (Maps.Num() == 0)
	{
		OutWhy = TEXT("it has no locomotive to dock with");
		return false;
	}
	// The first map: the way round it was seen docking, else its lead locomotive's.
	const TArray<AFGRailroadVehicle*>& Map = Maps[0];
	for (const FSTLoopSlot& Slot : Consumer.Slots)
	{
		AFGFreightWagon* Car = Map.IsValidIndex(Slot.Index) ? Cast<AFGFreightWagon>(Map[Slot.Index]) : nullptr;
		if (!Car)
		{
			OutWhy = FString::Printf(TEXT("no freight car beside platform %d"), Slot.Index + 1);
			OutCars.Reset();
			return false;
		}
		// A freight car carries items or fluid, whichever it is given; cargo its loop doesn't carry is unloaded first
		// (HoldsOtherCargo), so what it holds now doesn't matter.
		OutCars.Add(Car);
	}
	return true;
}

void ASTSubsystem::AssignTrains()
{
	// Trains that can take a loop: managed, not held, not driven by hand.
	TArray<FSTTrainState*> Available;
	for (FSTTrainState& State : mTrains)
	{
		if (State.bManaged && IsValid(State.Train) && !State.bHeld && !(State.Train->IsPlayerDriven() && !State.Train->IsSelfDrivingEnabled()))
		{
			Available.Add(&State);
		}
	}
	// Which consumers each train fits, and how far its consist is from each one's station (GetMismatch).
	TMap<const FSTTrainState*, TArray<int32>> Fits;
	TMap<TPair<const FSTTrainState*, int32>, int32> Mismatch;
	TArray<int32> Fitting;
	Fitting.Init(0, mConsumers.Num());
	for (const FSTTrainState* State : Available)
	{
		TArray<int32>& List = Fits.Add(State);
		for (int32 Index = 0; Index < mConsumers.Num(); ++Index)
		{
			TArray<AFGFreightWagon*> Cars;
			FString Why;
			if (FitsConsumer(State->Train, mConsumers[Index], Cars, Why))
			{
				List.Add(Index);
				++Fitting[Index];
				Mismatch.Add(TPair<const FSTTrainState*, int32>(State, Index), GetMismatch(State->Train, mConsumers[Index]));
			}
		}
	}
	auto MismatchOf = [&Mismatch](const FSTTrainState* State, int32 Index) { return Mismatch.FindRef(TPair<const FSTTrainState*, int32>(State, Index)); };
	// A new split only when what it depends on changed: the consumers, their sources and priority, the trains and what
	// they fit, or a consumer's rate (what its suppliers can give of it) by more than the Mods menu's share since the
	// last split. Moving a train costs a round or more, so small changes don't move any.
	FString Inputs;
	bool bRateMoved = false;
	for (int32 Index = 0; Index < mConsumers.Num(); ++Index)
	{
		const FSTConsumer& Consumer = mConsumers[Index];
		Inputs += FString::Printf(TEXT("%p:%d:%d;"), Consumer.Station.Get(), Consumer.Sources.Num(), static_cast<int32>(Consumer.Priority));
		const double Rate = Consumer.Rate * Consumer.RunLevel * Consumer.Supply;
		const double* Last = mSplitRates.Find(Consumer.Station);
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
	// Whether a train stays with its consumer over that consumer's target: only while it carries cargo of that loop the
	// consumer can take (it would have to get rid of it first, switching patterns). Leftovers of another loop don't
	// count, nor cargo the consumer had no room for last time (FSTTrainState::bConsumerFull): before 0.62.0 any cargo
	// kept a train, so a consumer whose buffer was full kept every train it had (8 where 3 were wanted on 2026-12-03,
	// adding to the traffic that gridlocked around it).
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
				const bool bLoop = State->Job.Legs.ContainsByPredicate([&](const FSTJobLeg& Leg)
				{
					return Leg.Work.ContainsByPredicate([&](const FSTCarWork& Work) { return Work.Car == Car && Work.Item == Held.Key; });
				});
				if (bLoop)
				{
					return true;
				}
			}
		}
		return false;
	};
	// Given its consumer less than a round trip ago: it stays there, so a train isn't moved back and forth between loops
	// (before 0.68.0 one went Nitric Acid, Heavy Oil Residue, Nitric Acid in 7 min and sank its Heavy Oil Residue).
	auto Settling = [this](const FSTTrainState* State)
	{
		const FSTConsumer* Consumer = State->LoopSince > 0.0 ? FindConsumer(State->LoopConsumer.Get()) : nullptr;
		return Consumer && Now() - State->LoopSince < Consumer->RoundTrip;
	};
	// Joined by a player's Manage and still settling: on top of its consumer's target.
	auto Extra = [&Settling](const FSTTrainState* State) { return State->bJoined && Settling(State); };
	// The targets: all trains that fit some consumer, split by need over the consumers some train fits.
	TArray<double> Needs;
	TArray<uint8> Tiers;
	for (int32 Index = 0; Index < mConsumers.Num(); ++Index)
	{
		FSTConsumer& Consumer = mConsumers[Index];
		// The split's own reasons are worked out afresh each time.
		Consumer.Problem = Consumer.ModelProblem;
		Consumer.Cause = Consumer.ModelCause;
		Tiers.Add(static_cast<uint8>(Consumer.Priority));
		if (Fitting[Index] == 0 && Consumer.Problem.IsEmpty())
		{
			// The platforms it needs a freight car beside.
			TArray<FString> Platforms;
			for (const FSTLoopSlot& Slot : Consumer.Slots)
			{
				Platforms.Add(FString::FromInt(Slot.Index + 1));
			}
			Consumer.Problem = FString::Printf(TEXT("no managed train on its rail network has a freight car beside platform%s %s"), Platforms.Num() > 1 ? TEXT("s") : TEXT(""),
				*FString::Join(Platforms, TEXT(", ")));
			Consumer.Cause = TEXT("no train has cars beside its platforms");
		}
		Needs.Add(Fitting[Index] > 0 ? Consumer.Need : 0.0);
	}
	int32 Usable = 0;
	for (const FSTTrainState* State : Available)
	{
		Usable += Fits.FindRef(State).Num() > 0 ? 1 : 0;
	}
	const TArray<int32> Targets = STLoopMath::SplitByPriority(Needs, Tiers, Fitting, Usable);
	TArray<TArray<FSTTrainState*>> On;
	On.SetNum(mConsumers.Num());
	// A consumer over its target with a train that may move and fits a consumer short of its own: split again.
	{
		TArray<int32> Current;
		Current.Init(0, mConsumers.Num());
		for (const FSTTrainState* State : Available)
		{
			const int32 Index = mConsumers.IndexOfByPredicate([State](const FSTConsumer& Each) { return Each.Station.Get() == State->LoopConsumer; });
			if (Index != INDEX_NONE && !Extra(State))
			{
				++Current[Index];
			}
		}
		for (const FSTTrainState* State : Available)
		{
			const int32 Index = mConsumers.IndexOfByPredicate([State](const FSTConsumer& Each) { return Each.Station.Get() == State->LoopConsumer; });
			if (bResplit || Index == INDEX_NONE || Current[Index] <= Targets[Index] || Keeps(State) || Settling(State))
			{
				continue;
			}
			for (const int32 Other : Fits.FindRef(State))
			{
				if (Other != Index && Current[Other] < Targets[Other])
				{
					UE_LOG(LogSmartTrains, Log, TEXT("SPLIT again: %s has %d trains for a target of %d and %s may move to %s (%d of %d)"), *STLayout::Name(mConsumers[Index].Station.Get()),
						Current[Index], Targets[Index], *STLayout::Name(State->Train), *STLayout::Name(mConsumers[Other].Station.Get()), Current[Other], Targets[Other]);
					bResplit = true;
					break;
				}
			}
		}
	}
	if (!bResplit)
	{
		// Unchanged: every train keeps its consumer.
		for (FSTTrainState* State : Available)
		{
			const int32 Index = mConsumers.IndexOfByPredicate([State](const FSTConsumer& Each) { return Each.Station.Get() == State->LoopConsumer; });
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
		for (const FSTConsumer& Consumer : mConsumers)
		{
			mSplitRates.Add(Consumer.Station, Consumer.Rate * Consumer.RunLevel * Consumer.Supply);
		}
		// Each train keeps its consumer while it fits there and the consumer isn't over its target, and a train carrying
		// that loop's cargo keeps it anyway (Keeps): moved loaded, it has to get rid of that cargo first (switching
		// patterns), which costs far more than a round over target. The next split moves it once it has delivered.
		// The fullest trains keep their places first, so the emptiest move (they have least to get rid of).
		TArray<FSTTrainState*> Fullest = Available;
		TMap<const FSTTrainState*, double> Fill;
		for (const FSTTrainState* State : Fullest)
		{
			Fill.Add(State, STLayout::GetFillShare(State->Train));
		}
		Fullest.StableSort([&Fill](const FSTTrainState& A, const FSTTrainState& B) { return Fill.FindRef(&A) > Fill.FindRef(&B); });
		TArray<FSTTrainState*> Free;
		TArray<int32> ExtraOn;
		ExtraOn.Init(0, mConsumers.Num());
		for (FSTTrainState* State : Fullest)
		{
			const int32 Index = mConsumers.IndexOfByPredicate([State](const FSTConsumer& Each) { return Each.Station.Get() == State->LoopConsumer; });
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
		// Consumers short of their target take free trains that fit them, pair by pair: the train whose consist matches
		// the station best first (GetMismatch), then the consumer furthest short, then empty trains, then the nearest.
		auto Distance = [this](const FSTTrainState* State, const FSTConsumer& Consumer)
		{
			const float Travel = State->LastStation ? EstimateTravelSeconds(State->LastStation.Get(), Consumer.Station.Get(), IsPushPull(State->Train)) : -1.f;
			return Travel >= 0.f ? Travel : TNumericLimits<float>::Max() / 2.f;
		};
		for (;;)
		{
			int32 Best = INDEX_NONE;
			FSTTrainState* Pick = nullptr;
			int32 PickMismatch = 0;
			bool bPickEmpty = false;
			float PickDistance = 0.f;
			for (int32 Index = 0; Index < mConsumers.Num(); ++Index)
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
							|| (bEmpty == bPickEmpty && Distance(State, mConsumers[Index]) < PickDistance)));
					}
					if (bBetter)
					{
						Best = Index;
						Pick = State;
						PickMismatch = Off;
						bPickEmpty = bEmpty;
						PickDistance = Distance(State, mConsumers[Index]);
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
		// Trains left over (their fitting consumers are full): each goes where its consist matches best, then where it fits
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
	// The result into the trains and the consumers.
	for (FSTTrainState* State : Available)
	{
		AFGTrainStationIdentifier* Before = State->LoopConsumer.Get();
		AFGTrainStationIdentifier* After = nullptr;
		for (int32 Index = 0; Index < mConsumers.Num() && !After; ++Index)
		{
			After = On[Index].Contains(State) ? mConsumers[Index].Station.Get() : nullptr;
		}
		State->LoopConsumer = After;
		State->LoopSince = Before != After ? Now() : State->LoopSince;
		State->bJoined = State->bJoined && Before == After && Settling(State);
		State->IdleReason = After ? FString() : Fits.FindRef(State).Num() == 0 ? FString(TEXT("its cars line up with no consumer's pattern"))
			: FString(TEXT("no consumer it fits has a known need"));
		if (Before != After)
		{
			UE_LOG(LogSmartTrains, Log, TEXT("LOOP %s: %s (was %s)"), *STLayout::Name(State->Train), After ? *FString::Printf(TEXT("serves %s"), *STLayout::Name(After))
				: *FString::Printf(TEXT("no loop: %s"), *State->IdleReason), Before ? *STLayout::Name(Before) : TEXT("none"));
		}
	}
	for (int32 Index = 0; Index < mConsumers.Num(); ++Index)
	{
		FSTConsumer& Consumer = mConsumers[Index];
		Consumer.Target = Targets[Index];
		Consumer.Trains.Reset();
		for (const FSTTrainState* State : On[Index])
		{
			Consumer.Trains.Add(State->Train.Get());
		}
	}
	for (FSTConsumer& Consumer : mConsumers)
	{
		if (Consumer.Trains.Num() == 0 && Consumer.Problem.IsEmpty())
		{
			const bool bOutranked = mConsumers.ContainsByPredicate([&Consumer](const FSTConsumer& Each) { return Each.Priority > Consumer.Priority && Each.Trains.Num() > 0; });
			Consumer.Problem = bOutranked ? TEXT("unserved: higher-priority loops take the trains it fits until they have their full need")
				: TEXT("unserved: fewer trains than consumers, and its share is among the smallest");
			Consumer.Cause = bOutranked ? TEXT("higher priority loops come first") : TEXT("fewer trains than consumers");
		}
	}
	if (bResplit)
	{
		TArray<FString> Parts;
		for (const FSTConsumer& Consumer : mConsumers)
		{
			Parts.Add(FString::Printf(TEXT("%s %d (need %.2f%s)"), *STLayout::Name(Consumer.Station.Get()), Consumer.Trains.Num(), Consumer.Need,
				Consumer.Priority == ESTPriority::Medium ? TEXT("") : *FString::Printf(TEXT(", %s"), STNames::Priority(Consumer.Priority))));
		}
		UE_LOG(LogSmartTrains, Log, TEXT("SPLIT %d trains over %d consumers: %s"), Usable, mConsumers.Num(), *FString::Join(Parts, TEXT(", ")));
	}
}

void ASTSubsystem::JoinNearestLoop(FSTTrainState& State)
{
	AFGTrain* Train = State.Train;
	const AFGRailroadVehicle* Front = IsValid(Train) ? Train->GetFirstVehicle() : nullptr;
	if (!Front)
	{
		return;
	}
	// Consumers it fits with a need, by straight line; the nearest few by rail decide.
	constexpr int32 ByRail = 5;
	const FVector At = Front->GetActorLocation();
	TArray<TPair<double, int32>> Near;
	for (int32 Index = 0; Index < mConsumers.Num(); ++Index)
	{
		const FSTConsumer& Consumer = mConsumers[Index];
		const AFGBuildableRailroadStation* Building = Consumer.Station.IsValid() ? Consumer.Station->GetStation() : nullptr;
		TArray<AFGFreightWagon*> Cars;
		FString Why;
		if (Building && Consumer.Need > 0.0 && FitsConsumer(Train, Consumer, Cars, Why))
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
		if (!FindGameRoute(Train, mConsumers[Near[Rank].Value].Station->GetStation(), Tracks))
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
		UE_LOG(LogSmartTrains, Log, TEXT("LOOP %s: no consumer it fits with a need is reachable from where it stands; the next split gives it a loop"), *STLayout::Name(Train));
		return;
	}
	AFGTrainStationIdentifier* Station = mConsumers[Best].Station.Get();
	State.LoopConsumer = Station;
	State.LoopSince = Now();
	State.bJoined = true;
	UE_LOG(LogSmartTrains, Log, TEXT("LOOP %s: serves %s (joined the nearest consumer it fits, %.1f km by rail)"), *STLayout::Name(Train), *STLayout::Name(Station),
		BestLength / 100000.0);
}
