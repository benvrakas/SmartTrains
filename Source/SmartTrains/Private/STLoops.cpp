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
	// True if Station is the one the train last left and it hasn't docked anywhere since: a job starting there turns it
	// round (Docs/Architecture.md, "No way back").
	bool IsJustLeft(const FSTTrainState& State, const AFGTrainStationIdentifier* Station)
	{
		const AFGTrain* Train = State.Train;
		return Station && IsValid(Train) && State.LastStation == Station && !Train->IsDocked();
	}

	// How often the loops are checked; the consumers and suppliers are worked out again at most this often. [s]
	constexpr float LoopSeconds = 5.f;
	constexpr double ModelSeconds = 30.0;
	// Below this share of its rate from its suppliers, a consumer is shown as short of supply.
	constexpr double SupplyShortShare = 0.9;
	// Passes of the plan that work out relays' run levels from what the pass before took of their output (Docs/
	// Architecture.md, "Relays"); a chain of relays deeper than this settles over the next plans.
	constexpr int32 RelayPasses = 4;
	// Monitor: an item whose suppliers make less than this share of what is used is short; below the second share it
	// needs a look; above the third its output is mostly unused.
	constexpr double ItemShortShare = 0.99;
	constexpr double ItemStarvedShare = 0.75;
	constexpr double ItemSurplusShare = 1.25;
	// Monitor sort value of a cell with no number.
	constexpr float NoValue = -FLT_MAX;
	// A station's factory is scanned again for its most rates after this long (one station per loop check), so a factory
	// built or changed in steps catches up within minutes. [s]
	constexpr double RateScanSeconds = 300.0;
	// Auto Trains travel-time questions per loop check. [calls]
	constexpr int32 AtTravelCallsPerCheck = 4;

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

	// What Machines' recipes make (bProducts) or use of Item per minute at their clock speed. [/min]
	double GetRecipeRate(const TSet<AActor*>& Machines, UClass* Item, bool bProducts)
	{
		double PerMinute = 0.0;
		for (const AActor* Machine : Machines)
		{
			const AFGBuildableManufacturer* Manufacturer = Cast<AFGBuildableManufacturer>(Machine);
			const TSubclassOf<UFGRecipe> Recipe = Manufacturer ? Manufacturer->GetCurrentRecipe() : nullptr;
			const float Duration = Recipe ? UFGRecipe::GetManufacturingDuration(Recipe) : 0.f;
			if (Duration <= 0.f)
			{
				continue;
			}
			const float Clock = Manufacturer->GetCurrentPotential() > 0.f ? Manufacturer->GetCurrentPotential() : 1.f;
			// Production boost (somersloops) multiplies what a cycle makes, not what it uses.
			const float Boost = bProducts && Manufacturer->GetCurrentProductionBoost() > 0.f ? Manufacturer->GetCurrentProductionBoost() : 1.f;
			const TArray<FItemAmount> Amounts = bProducts ? UFGRecipe::GetProducts(Recipe)
				: UFGRecipe::GetIngredients(const_cast<AFGBuildableManufacturer*>(Manufacturer), Recipe);
			for (const FItemAmount& Amount : Amounts)
			{
				PerMinute += Amount.ItemClass == Item ? 60.0 * Amount.Amount * Clock * Boost / Duration : 0.0;
			}
		}
		return PerMinute;
	}

	// Car loads per minute of a rate in the item's inventory unit per minute (litres for fluids).
	double ToCarLoads(UClass* Item, double PerMinute)
	{
		const double Capacity = Item ? STLayout::GetCarCapacity(nullptr, Item) : 0.0;
		return Capacity > 0.0 ? PerMinute / Capacity : 0.0;
	}

	// The item's inventory unit per minute (litres for fluids) of a rate in car loads per minute.
	double FromCarLoads(UClass* Item, double CarLoads)
	{
		return Item ? CarLoads * STLayout::GetCarCapacity(nullptr, Item) : 0.0;
	}

	// A rate for the monitor in the item's unit: "1,200/min" or "45.0 m3/min".
	FString PerMinuteText(UClass* Item, double PerMinute)
	{
		if (STNames::IsFluid(Item))
		{
			return FString::Printf(TEXT("%.1f m3/min"), PerMinute / 1000.0);
		}
		return FText::AsNumber(FMath::RoundToInt(PerMinute)).ToString() + TEXT("/min");
	}

	// One rate per another as the monitor shows it: "1.25x", or "-" without the second.
	FString RatioText(double Ratio)
	{
		return Ratio < 0.0 ? FString(TEXT("-")) : FString::Printf(TEXT("%.2fx"), Ratio);
	}

	// Freight cars of Train, front to back.
	TArray<AFGFreightWagon*> GetCars(const AFGTrain* Train)
	{
		TArray<AFGFreightWagon*> Cars;
		for (AFGRailroadVehicle* Vehicle : STLayout::GetVehicles(Train))
		{
			if (AFGFreightWagon* Car = Cast<AFGFreightWagon>(Vehicle))
			{
				Cars.Add(Car);
			}
		}
		return Cars;
	}

	// The items held in Car, by class.
	TMap<UClass*, int32> GetCarCargo(const AFGFreightWagon* Car)
	{
		TMap<UClass*, int32> Held;
		const UFGInventoryComponent* Inventory = Car ? Car->GetFreightInventory() : nullptr;
		if (!Inventory)
		{
			return Held;
		}
		TArray<FInventoryStack> Stacks;
		Inventory->GetInventoryStacks(Stacks);
		for (const FInventoryStack& Stack : Stacks)
		{
			if (Stack.HasItems() && Stack.Item.GetItemClass())
			{
				Held.FindOrAdd(Stack.Item.GetItemClass()) += Stack.NumItems;
			}
		}
		return Held;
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

	// Picks the entry for the Rank-th of Count trains from Weights by largest remainder (STLoopMath::Split), in order.
	int32 PickByRank(const TArray<double>& Weights, int32 Count, int32 Rank)
	{
		const TArray<int32> Split = STLoopMath::Split(Weights, FMath::Max(Count, 1));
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
		if (State.bHasJob && State.Job.Kind == ESTJobKind::Loop && State.Job.Legs.IsValidIndex(State.Job.Leg) && IsJustLeft(State, State.Job.Legs[State.Job.Leg].Station))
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
			const double PerMinute = Scanned && *Scanned > 0.0 ? *Scanned : GetRecipeRate(MachinesOf(Each.Value, ESTRole::Supply, Item), Item, true);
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
				const double AtStation = Scanned && *Scanned > 0.0 ? *Scanned : GetRecipeRate(MachinesOf(Each.Value, ESTRole::Demand, Item.Get()), Item.Get(), false);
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
	const int32 IdleCars = FMath::Max(0, GetCars(Train).Num() - Consumer.Slots.Num());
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
		for (AFGFreightWagon* Car : GetCars(State->Train))
		{
			for (const TPair<UClass*, int32>& Held : GetCarCargo(Car))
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
	// Share of its cars' room its cargo fills, 0..1.
	auto FillOf = [this](const FSTTrainState* State)
	{
		double Sum = 0.0;
		int32 Cars = 0;
		for (AFGFreightWagon* Car : GetCars(State->Train))
		{
			++Cars;
			for (const TPair<UClass*, int32>& Held : GetCarCargo(Car))
			{
				const double Capacity = STLayout::GetCarCapacity(Car, Held.Key);
				Sum += Capacity > 0.0 ? Held.Value / Capacity : 0.0;
			}
		}
		return Cars > 0 ? Sum / Cars : 0.0;
	};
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
			Fill.Add(State, FillOf(State));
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

//~ Jobs

bool ASTSubsystem::MakeLoopJob(const FSTTrainState& State, const FSTConsumer& Consumer, FSTJob& OutJob, FString& OutWhy) const
{
	OutJob = FSTJob();
	AFGTrain* Train = State.Train;
	TArray<AFGFreightWagon*> Cars;
	if (!FitsConsumer(Train, Consumer, Cars, OutWhy))
	{
		return false;
	}
	// This train's rank on its loop picks its item of an item group and its supplier where there are several, so the
	// loop's trains share them by rate.
	const int32 Count = FMath::Max(1, Consumer.Trains.Num());
	const int32 Rank = FMath::Max(0, Consumer.Trains.IndexOfByKey(Train));
	TMap<AFGTrainStationIdentifier*, FSTJobLeg> Pickups;
	TArray<AFGTrainStationIdentifier*> PickupOrder;
	FSTJobLeg Delivery;
	Delivery.Station = Consumer.Station.Get();
	TArray<FString> Unused;
	for (int32 Slot = 0; Slot < Consumer.Slots.Num(); ++Slot)
	{
		const FSTLoopSlot& Each = Consumer.Slots[Slot];
		AFGFreightWagon* Car = Cars[Slot];
		const int32 ItemIndex = Each.Items.Num() == 1 ? 0 : PickByRank(Each.ItemRates, Count, Rank);
		UClass* Item = Each.Items.IsValidIndex(ItemIndex) ? Each.Items[ItemIndex].Get() : nullptr;
		if (!Item)
		{
			continue;
		}
		// Its suppliers by rate taken; this train takes one, or failing that any supplier of the item it fits at.
		TArray<int32> Suppliers;
		TArray<double> Taken;
		for (const FSTLoopSource& Source : Consumer.Sources)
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
			if (Config && Config->Role == ESTRole::Supply && Config->FindRule(Item))
			{
				From = Station;
				FromPlatform = Cargo;
				break;
			}
		}
		if (!From)
		{
			Unused.Add(FString::Printf(TEXT("car %d (%s: no supplier where it stands beside a platform of it)"), GetCars(Train).IndexOfByKey(Car) + 1, *STNames::Item(Item)));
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
	const TArray<AFGTrainStationIdentifier*> Ordered = OrderPickups(Delivery.Station.Get(), PickupOrder, IsPushPull(Train));
	// Every car that doesn't work at a stop skips it.
	const TArray<AFGFreightWagon*> All = GetCars(Train);
	auto Skips = [&All](FSTJobLeg& Leg)
	{
		for (AFGFreightWagon* Car : All)
		{
			if (!Leg.Work.ContainsByPredicate([Car](const FSTCarWork& Work) { return Work.Car == Car; }))
			{
				Leg.SkipCars.Add(Car);
			}
		}
	};
	for (AFGTrainStationIdentifier* Station : Ordered)
	{
		FSTJobLeg Leg = Pickups[Station];
		Skips(Leg);
		OutJob.Legs.Add(MoveTemp(Leg));
	}
	Skips(Delivery);
	OutJob.Legs.Add(MoveTemp(Delivery));
	OutJob.Kind = ESTJobKind::Loop;
	OutJob.AnchorStation = Consumer.Station.Get();
	OutJob.Summary = SummarizeLegs(OutJob.Legs);
	OutWhy = Unused.Num() > 0 ? FString::Printf(TEXT("unused: %s"), *FString::Join(Unused, TEXT("; "))) : FString();
	return true;
}

//~ Leaving the consumer (Docs/Architecture.md, "Leaving the consumer")

namespace
{
	// A round is worth driving once its suppliers hold this share of a full round's load for the train.
	constexpr double SupplyShare = 0.5;
	// How often a train waiting at its consumer is looked at again. [s]
	constexpr double ConsumerCheckSeconds = 2.0;
	// A train set to dock again where it stands that isn't docked after this long goes on. [s]
	constexpr double ConsumerRedockSeconds = 10.0;
	// A train's game route is searched again after this long, and at most this many searches run per monitor pass.
	constexpr double GameRouteSeconds = 60.0;
	constexpr int32 GameRouteSearchesPerPass = 4;
	// How far past each car's ends a switch counts as under the train. [cm]
	constexpr float BodyClearance = 1000.f;
	// Step of the walk along each car's track. [cm]
	constexpr float BodyStep = 100.f;

	// What Platform holds of Item (a fluid in inventory units).
	int64 CountOnPlatform(const AFGBuildableTrainPlatformCargo* Platform, TSubclassOf<UFGItemDescriptor> Item)
	{
		const UFGInventoryComponent* Inventory = Platform ? Platform->GetInventory() : nullptr;
		return Inventory && Item ? Inventory->GetNumItems(Item) : 0;
	}

	// Station's own track and its platforms' tracks.
	TSet<const AFGBuildableRailroadTrack*> GetStationTracks(const AFGTrainStationIdentifier* Station)
	{
		TSet<const AFGBuildableRailroadTrack*> Tracks;
		const AFGBuildableRailroadStation* Building = Station ? Station->GetStation() : nullptr;
		if (!Building)
		{
			return Tracks;
		}
		Tracks.Add(Building->GetTrackPosition().Track.Get());
		for (const AFGBuildableTrainPlatform* Platform : STLayout::GetPlatforms(Building))
		{
			Tracks.Add(Platform ? Platform->GetTrackPosition().Track.Get() : nullptr);
		}
		Tracks.Remove(nullptr);
		return Tracks;
	}

	// Adds every track that meets at Connection's switch.
	void AddJoint(TSet<const AFGBuildableRailroadTrack*>& Tracks, const UFGRailroadTrackConnectionComponent* Connection)
	{
		if (!Connection)
		{
			return;
		}
		Tracks.Add(Connection->GetTrack());
		for (const UFGRailroadTrackConnectionComponent* Other : Connection->GetConnections())
		{
			if (!Other)
			{
				continue;
			}
			Tracks.Add(Other->GetTrack());
			for (const UFGRailroadTrackConnectionComponent* Branch : Other->GetConnections())
			{
				Tracks.Add(Branch ? Branch->GetTrack() : nullptr);
			}
		}
	}

	// Adds the joint between From and To, or both ends of both when they don't meet directly.
	void AddCrossing(TSet<const AFGBuildableRailroadTrack*>& Tracks, const AFGBuildableRailroadTrack* From, const AFGBuildableRailroadTrack* To)
	{
		for (int32 End = 0; End < 2; ++End)
		{
			const UFGRailroadTrackConnectionComponent* Connection = From->GetConnection(End);
			for (const UFGRailroadTrackConnectionComponent* Other : Connection ? Connection->GetConnections() : TArray<UFGRailroadTrackConnectionComponent*>())
			{
				if (Other && Other->GetTrack() == To)
				{
					AddJoint(Tracks, Connection);
					return;
				}
			}
		}
		for (int32 End = 0; End < 2; ++End)
		{
			AddJoint(Tracks, From->GetConnection(End));
			AddJoint(Tracks, To->GetConnection(End));
		}
	}

	// Every track under Train's cars or within BodyClearance of them, and every track meeting at a switch there.
	TSet<const AFGBuildableRailroadTrack*> GetBodyTracks(const AFGTrain* Train)
	{
		TSet<const AFGBuildableRailroadTrack*> Tracks;
		for (const AFGRailroadVehicle* Vehicle : STLayout::GetVehicles(Train))
		{
			if (!Vehicle || !Vehicle->GetTrackPosition().Track.IsValid())
			{
				continue;
			}
			Tracks.Add(Vehicle->GetTrackPosition().Track.Get());
			const float Reach = Vehicle->GetLength() * 0.5f + BodyClearance;
			for (const float Direction : { 1.f, -1.f })
			{
				FRailroadTrackPosition Position = Vehicle->GetTrackPosition();
				for (float Walked = 0.f; Walked < Reach; Walked += BodyStep)
				{
					const AFGBuildableRailroadTrack* Before = Position.Track.Get();
					float Moved = 0.f;
					const bool bWhole = AFGRailroadSubsystem::MoveTrackPosition(Position, Direction * FMath::Min(BodyStep, Reach - Walked), Moved);
					const AFGBuildableRailroadTrack* After = Position.Track.Get();
					if (!After)
					{
						break;
					}
					if (After != Before && Before)
					{
						AddCrossing(Tracks, Before, After);
					}
					if (!bWhole)
					{
						break;
					}
				}
			}
		}
		Tracks.Remove(nullptr);
		return Tracks;
	}
}

void ASTSubsystem::GetRoundSupply(const FSTTrainState& State, int64& OutHave, int64& OutWant, int64& OutPlanned, const TSet<UClass*>* Items) const
{
	OutHave = 0;
	OutWant = 0;
	OutPlanned = 0;
	// What other trains heading for a supplier (or docked there) will take first, by platform and item. Trains waiting at
	// their consumers aren't heading anywhere yet.
	TMap<TPair<const AFGBuildableTrainPlatformCargo*, UClass*>, int64> Claimed;
	for (const FSTTrainState& Other : mTrains)
	{
		if (&Other == &State || !Other.bManaged || !Other.bHasJob || Other.bConsumerWait || !Other.Job.Legs.IsValidIndex(Other.Job.Leg))
		{
			continue;
		}
		for (const FSTCarWork& Work : Other.Job.Legs[Other.Job.Leg].Work)
		{
			if (Work.bLoad && Work.Platform)
			{
				Claimed.FindOrAdd(TPair<const AFGBuildableTrainPlatformCargo*, UClass*>(Work.Platform, Work.Item.Get())) += FMath::Max(Work.PlannedAmount - CountInCar(Work.Car, Work.Item), 0);
			}
		}
	}
	// When it would reach each stop of its round leaving its consumer now: travel and stays before it. [s]
	const int32 LegCount = State.Job.Legs.Num();
	TArray<double> Arrive;
	Arrive.SetNumZeroed(LegCount);
	if (LegCount > 0)
	{
		const AFGTrainStationIdentifier* At = State.Job.Legs.Last().Station;
		double Seconds = 0.0;
		bool bKnown = true;
		for (int32 Index = 0; Index < LegCount - 1 && bKnown; ++Index)
		{
			const float Travel = EstimateTravelSeconds(At, State.Job.Legs[Index].Station, IsPushPull(State.Train));
			bKnown = Travel >= 0.f;
			Seconds += bKnown ? Travel : 0.0;
			Arrive[Index] = bKnown ? Seconds : 0.0;
			Seconds += EstimateStaySeconds(State.Job.Legs[Index].Station);
			At = State.Job.Legs[Index].Station;
		}
	}
	TMap<TPair<const AFGBuildableTrainPlatformCargo*, UClass*>, int64> Left;
	for (int32 LegIndex = 0; LegIndex < LegCount; ++LegIndex)
	{
		for (const FSTCarWork& Work : State.Job.Legs[LegIndex].Work)
		{
			if (!Work.bLoad || (Items && !Items->Contains(Work.Item.Get())))
			{
				continue;
			}
			OutPlanned += Work.PlannedAmount;
			const int64 Want = FMath::Max(Work.PlannedAmount - CountInCar(Work.Car, Work.Item), 0);
			OutWant += Want;
			// Which platform it loads from isn't known yet: counted as there, so it goes as before.
			if (!Work.Platform)
			{
				OutHave += Want;
				continue;
			}
			const TPair<const AFGBuildableTrainPlatformCargo*, UClass*> Key(Work.Platform, Work.Item.Get());
			if (!Left.Contains(Key))
			{
				// What the platform holds when it gets there: what it holds now and what its machines make until then.
				const UFGInventoryComponent* Inventory = Work.Platform->GetInventory();
				const double Capacity = Inventory ? STLayout::GetCapacity(Inventory, Work.Item) : 0.0;
				const double There = FMath::Min(static_cast<double>(CountOnPlatform(Work.Platform, Work.Item)) + GetSupplyRateNow(Work.Platform, Work.Item.Get()) * Arrive[LegIndex],
					FMath::Max(Capacity, static_cast<double>(CountOnPlatform(Work.Platform, Work.Item))));
				Left.Add(Key, FMath::Max(static_cast<int64>(There) - Claimed.FindRef(Key), static_cast<int64>(0)));
			}
			int64& Free = Left[Key];
			const int64 Taken = FMath::Min(Free, Want);
			OutHave += Taken;
			Free -= Taken;
		}
	}
}

double ASTSubsystem::GetSupplyRateNow(const AFGBuildableTrainPlatformCargo* Platform, UClass* Item) const
{
	const FSTPlatformConfig* Config = FindPlatformConfig(Platform);
	if (!Config || !Item)
	{
		return 0.0;
	}
	const AFGBuildableRailroadStation* Station = STLayout::FindStation(Platform);
	double PerMinute = 0.0;
	for (const TObjectPtr<AActor>& Each : Config->Machines)
	{
		const AFGBuildableManufacturer* Machine = Cast<AFGBuildableManufacturer>(Each.Get());
		if (!Machine)
		{
			continue;
		}
		int32 Shared = 0;
		for (const FSTPlatformConfig& Other : mPlatforms)
		{
			Shared += Other.Role == ESTRole::Supply && Other.FindRule(Item) && Other.Machines.Contains(Each) && STLayout::FindStation(Other.Platform.Get()) == Station ? 1 : 0;
		}
		TSet<AActor*> One;
		One.Add(Each.Get());
		PerMinute += GetRecipeRate(One, Item, true) * FMath::Clamp(Machine->GetProductivity(), 0.f, 1.f) / FMath::Max(Shared, 1);
	}
	return PerMinute / 60.0;
}

TSet<UClass*> ASTSubsystem::FindShortItems(const FSTTrainState& State, FString& OutWhy) const
{
	OutWhy.Reset();
	TSet<UClass*> Items;
	if (!State.bHasJob || State.Job.Legs.Num() == 0)
	{
		return Items;
	}
	const FSTConsumer* Pattern = FindConsumer(State.Job.AnchorStation.Get());
	const double Back = Pattern ? Pattern->RoundTrip : 0.0;
	TArray<FString> Short;
	for (const FSTCarWork& Work : State.Job.Legs.Last().Work)
	{
		const AFGBuildableTrainPlatformCargo* Platform = Work.Platform;
		if (Work.bLoad || !Platform || !Platform->GetInventory() || !Work.Item || Items.Contains(Work.Item.Get()) || CountInCar(Work.Car, Work.Item) > 0)
		{
			continue;
		}
		const double OnPlatform = CountOnPlatform(Platform, Work.Item);
		const double PerSecond = GetConsumerRate(State, Platform, Work.Item.Get());
		if (STLoopMath::IsRunningShort(OnPlatform, PerSecond, Back))
		{
			Items.Add(Work.Item.Get());
			Short.Add(FString::Printf(TEXT("%s (platform %.0f, %s, back in %.0f s)"), *STNames::Item(Work.Item), OnPlatform,
				PerSecond < 0.0 ? TEXT("rate not known") : *FString::Printf(TEXT("%.2f/s"), PerSecond), Back));
		}
	}
	OutWhy = FString::Join(Short, TEXT(", "));
	return Items;
}

double ASTSubsystem::GetConsumerRate(const FSTTrainState& State, const AFGBuildableTrainPlatformCargo* Platform, UClass* Item) const
{
	const FSTConsumer* Pattern = FindConsumer(State.Job.AnchorStation.Get());
	if (!Pattern || !Platform || !Item)
	{
		return -1.0;
	}
	for (const FSTLoopSlot& Slot : Pattern->Slots)
	{
		const int32 Index = Slot.Platform.Get() == Platform ? Slot.Items.IndexOfByKey(TWeakObjectPtr<UClass>(Item)) : INDEX_NONE;
		if (Index != INDEX_NONE && Slot.ItemRates.IsValidIndex(Index) && Slot.ItemRates[Index] > 0.0)
		{
			return Slot.ItemRates[Index] * STLayout::GetCarCapacity(nullptr, Item) / 60.0;
		}
	}
	return -1.0;
}

bool ASTSubsystem::FindGameRoute(const AFGTrain* Train, const AFGBuildableRailroadStation* Station, TArray<const AFGBuildableRailroadTrack*>& OutTracks,
	const AFGLocomotive** OutFrom)
{
	OutTracks.Reset();
	if (!IsValid(Train) || !IsValid(Station))
	{
		return false;
	}
	float Best = TNumericLimits<float>::Max();
	for (AFGRailroadSubsystem::TTrainIterator It(Train->GetFirstVehicle()); It; ++It)
	{
		AFGLocomotive* Locomotive = Cast<AFGLocomotive>(*It);
		if (!Locomotive)
		{
			continue;
		}
		FRailroadGraphAStarFilter Filter;
		Filter.AcceptsPartialSolution = false;
		const FRailroadPathFindingResult Found = FRailroadNavigation::FindPathSync(Locomotive, const_cast<AFGBuildableRailroadStation*>(Station), Filter);
		if (Found.Result != ERailroadPathFindingResult::RPFR_Success || !Found.Path.IsValid() || Found.Path->PathPoints.Num() == 0)
		{
			continue;
		}
		TArray<const AFGBuildableRailroadTrack*> Tracks;
		float Length = 0.f;
		for (const FRailroadPathPoint& Point : Found.Path->PathPoints)
		{
			const UFGRailroadTrackConnectionComponent* Connection = Point.TrackConnection.Get();
			const AFGBuildableRailroadTrack* Track = Connection ? Connection->GetTrack() : nullptr;
			if (Track && (Tracks.Num() == 0 || Tracks.Last() != Track))
			{
				Tracks.Add(Track);
				Length += Track->GetLength();
			}
		}
		if (Tracks.Num() > 0 && Length < Best)
		{
			Best = Length;
			OutTracks = MoveTemp(Tracks);
			if (OutFrom)
			{
				*OutFrom = Locomotive;
			}
		}
	}
	return OutTracks.Num() > 0;
}

bool ASTSubsystem::CanReachNow(const AFGTrain* Train, const AFGTrainStationIdentifier* Station)
{
	TArray<const AFGBuildableRailroadTrack*> Tracks;
	return Station && FindGameRoute(Train, Station->GetStation(), Tracks);
}

AFGTrain* ASTSubsystem::FindTrainNeeding(const AFGTrainStationIdentifier* Station, const AFGTrain* Docked)
{
	TSet<const AFGBuildableRailroadTrack*> NeededTracks = GetStationTracks(Station);
	NeededTracks.Append(GetBodyTracks(Docked));
	if (NeededTracks.Num() == 0)
	{
		return nullptr;
	}
	// A train waiting on one line for this station to be free, its own stop.
	for (const FSTTrainState& Other : mTrains)
	{
		if (Other.bLineWait && Other.Train != Docked && IsValid(Other.Train) && Other.LineWaitFor.Num() > 0 && Other.LineWaitFor[0].Get() == Station)
		{
			return Other.Train;
		}
	}
	const double Time = Now();
	// A new monitor pass: a new search budget, and routes of trains gone forgotten.
	if (mRouteSearchesAt != Time)
	{
		mRouteSearchesAt = Time;
		mRouteSearchesLeft = GameRouteSearchesPerPass;
		for (auto Route = mGameRoutes.CreateIterator(); Route; ++Route)
		{
			if (!Route.Key().IsValid())
			{
				Route.RemoveCurrent();
			}
		}
	}
	for (TActorIterator<AFGTrain> It(GetWorld()); It; ++It)
	{
		AFGTrain* Each = *It;
		if (!IsValid(Each) || Each == Docked || !Each->IsSelfDrivingEnabled())
		{
			continue;
		}
		const FSTTrainState* Other = FindTrainState(Each);
		if (Other && Other->bConsumerWait)
		{
			continue;
		}
		const AFGRailroadTimeTable* TimeTable = Each->GetTimeTable();
		const AFGTrainStationIdentifier* Next = TimeTable && TimeTable->IsValidStop(TimeTable->GetCurrentStop()) ? TimeTable->GetStop(TimeTable->GetCurrentStop()).Station.Get() : nullptr;
		if (Next == Station)
		{
			return Each;
		}
		if (!Next || !Next->GetStation())
		{
			continue;
		}
		// Its route to its next stop as the game finds it with no other train on the network, from where it is now: the
		// route it is on, not one Auto Trains or the signals have it wait on or go round by.
		FSTGameRoute& Route = mGameRoutes.FindOrAdd(Each);
		const AFGLocomotive* From = Route.From.Get();
		const AFGBuildableRailroadTrack* Here = From ? From->GetTrackPosition().Track.Get() : nullptr;
		int32 Start = Here ? Route.Tracks.IndexOfByPredicate([Here](const TWeakObjectPtr<const AFGBuildableRailroadTrack>& Track) { return Track.Get() == Here; }) : INDEX_NONE;
		if (Route.To.Get() != Next || Start == INDEX_NONE || Time - Route.At > GameRouteSeconds)
		{
			if (mRouteSearchesLeft <= 0)
			{
				continue;
			}
			--mRouteSearchesLeft;
			TArray<const AFGBuildableRailroadTrack*> Tracks;
			const AFGLocomotive* Found = nullptr;
			FindGameRoute(Each, Next->GetStation(), Tracks, &Found);
			Route.To = const_cast<AFGTrainStationIdentifier*>(Next);
			Route.From = Found;
			Route.Tracks.Reset();
			for (const AFGBuildableRailroadTrack* Track : Tracks)
			{
				Route.Tracks.Add(Track);
			}
			Route.At = Time;
			Start = 0;
		}
		for (int32 Index = Start; Index < Route.Tracks.Num(); ++Index)
		{
			if (NeededTracks.Contains(Route.Tracks[Index].Get()))
			{
				return Each;
			}
		}
	}
	return nullptr;
}

void ASTSubsystem::BeginConsumerWait(FSTTrainState& State, AFGTrainStationIdentifier* Station)
{
	AFGTrain* Train = State.Train;
	if (!State.bManaged || mSettings.bObserveOnly || mSettings.bWaitForFullCars || State.bHeld || State.bDepot || !State.bHasJob || State.Job.Kind != ESTJobKind::Loop
		|| State.Job.Legs.Num() < 2 || State.Job.Leg != State.Job.Legs.Num() - 1 || !Station || State.Job.Legs.Last().Station != Station || !IsValid(Train)
		|| !Train->IsSelfDrivingEnabled())
	{
		return;
	}
	State.bConsumerWait = true;
	State.bConsumerStanding = false;
	State.ConsumerWaitStation = Station;
	State.ConsumerNextStop = INDEX_NONE;
	State.ConsumerWaitSince = Now();
	State.ConsumerCheckedAt = Now();
	State.bConsumerWaitLogged = false;
	State.ConsumerRedockAt = 0.0;
}

void ASTSubsystem::NoteDockingComplete(AFGTrain* Train)
{
	FSTTrainState* State = Train ? FindTrainState(Train) : nullptr;
	if (!State)
	{
		return;
	}
	if (State->bConsumerWait)
	{
		CheckConsumerWait(*State, true);
	}
	// Going on: to a station on one line with this one only once it is free (Docs/Architecture.md, "One line").
	if (!State->bConsumerWait && State->bHasJob && State->Job.Kind == ESTJobKind::Loop && State->Job.Legs.IsValidIndex(State->Job.Leg)
		&& State->DockedStation.IsValid() && State->Job.Legs[State->Job.Leg].Station == State->DockedStation.Get())
	{
		BeginLineWaitIfTaken(*State, State->DockedStation.Get(), (State->Job.Leg + 1) % State->Job.Legs.Num());
	}
}

bool ASTSubsystem::HasConsumerRoom(const FSTTrainState& State, FString& OutWhy) const
{
	OutWhy.Reset();
	if (!State.bHasJob || State.Job.Legs.Num() == 0)
	{
		return false;
	}
	for (const FSTCarWork& Work : State.Job.Legs.Last().Work)
	{
		const AFGBuildableTrainPlatformCargo* Platform = Work.Platform;
		const UFGInventoryComponent* Inventory = Platform ? Platform->GetInventory() : nullptr;
		const int32 Held = Work.bLoad || !Inventory || !Work.Item || Platform->GetIsInLoadMode() ? 0 : CountInCar(Work.Car, Work.Item);
		if (Held <= 0)
		{
			continue;
		}
		const double Room = STLayout::GetCapacity(Inventory, Work.Item) - static_cast<double>(CountOnPlatform(Platform, Work.Item));
		const double Half = STLayout::GetCarCapacity(Cast<AFGFreightWagon>(Work.Car.Get()), Work.Item) * 0.5;
		if (Room > 0.0 && Room >= FMath::Min(static_cast<double>(Held), Half))
		{
			OutWhy = FString::Printf(TEXT("%s has room for %.0f of the %d %s its car holds"), *GetNameSafe(Platform), Room, Held, *STNames::Item(Work.Item));
			return true;
		}
	}
	return false;
}

void ASTSubsystem::CheckConsumerWait(FSTTrainState& State, bool bDockOver)
{
	const double Time = Now();
	if (!bDockOver && Time - State.ConsumerCheckedAt < ConsumerCheckSeconds)
	{
		return;
	}
	State.ConsumerCheckedAt = Time;
	AFGTrain* Train = State.Train;
	AFGTrainStationIdentifier* Station = State.ConsumerWaitStation;
	if (!IsValid(Train) || !Station)
	{
		EndConsumerWait(State, TEXT("the train or its station is gone"), false);
		return;
	}
	// A player in the driver's seat with autopilot off: the wait holds while the train is in the station, and is looked
	// at again once they get out. Driving it out ends it.
	if (Train->IsPlayerDriven() && !Train->IsSelfDrivingEnabled())
	{
		if (!STLayout::IsTrainAt(Train, Station))
		{
			EndConsumerWait(State, TEXT("a player drove it out of the station"), false);
		}
		return;
	}
	// Set to dock again where it stands: its autopilot is on until that dock is over.
	const bool bRedocking = State.ConsumerRedockAt > 0.0;
	if (bRedocking && !bDockOver)
	{
		if (Train->IsDocked() || Time - State.ConsumerRedockAt < ConsumerRedockSeconds)
		{
			return;
		}
		EndConsumerWait(State, FString::Printf(TEXT("it didn't dock again where it stands within %.0f s (docking state %d)"), ConsumerRedockSeconds,
			static_cast<int32>(Train->GetDockingState())), true);
		return;
	}
	State.ConsumerRedockAt = 0.0;
	if (State.bConsumerStanding && Train->IsSelfDrivingEnabled() && !bRedocking)
	{
		EndConsumerWait(State, TEXT("a player switched its autopilot on"), false);
		return;
	}
	if (State.bHeld)
	{
		EndConsumerWait(State, TEXT("it was held"), true);
		return;
	}
	if (!State.bHasJob || State.Job.Kind != ESTJobKind::Loop || State.Job.Legs.Num() < 2 || State.Job.Legs.Last().Station != Station)
	{
		EndConsumerWait(State, TEXT("its loop changed"), true);
		return;
	}
	// While docked, the dock runs its course; the train is looked at when it ends (NoteDockingComplete).
	if (!bDockOver && Train->IsDocked())
	{
		return;
	}
	if (!bDockOver && !State.bConsumerStanding)
	{
		EndConsumerWait(State, TEXT("its dock is over"), false);
		return;
	}
	const AFGTrain* Needing = FindTrainNeeding(Station, Train);
	FString Room;
	const bool bRoom = !Needing && HasConsumerRoom(State, Room);
	FString Short;
	const TSet<UClass*> ShortItems = Needing ? TSet<UClass*>() : FindShortItems(State, Short);
	int64 Have = 0;
	int64 Want = 0;
	int64 Planned = 0;
	if (!Needing && !bRoom)
	{
		GetRoundSupply(State, Have, Want, Planned);
	}
	int64 ShortHave = 0;
	int64 ShortWant = 0;
	int64 ShortPlanned = 0;
	if (ShortItems.Num() > 0)
	{
		GetRoundSupply(State, ShortHave, ShortWant, ShortPlanned, &ShortItems);
	}
	const FString Supply = FString::Printf(TEXT("its suppliers will hold %lld for it by the time it gets there, it has room for %lld, a full load is %lld"), Have, Want, Planned);
	const FString Shortage = FString::Printf(TEXT("the consumer runs short of %s; its suppliers hold %lld of a full load of %lld of it"), *Short, ShortHave, ShortPlanned);
	switch (STLoopMath::DecideConsumerExit(Needing != nullptr, bRoom, Have, Planned, ShortItems.Num() > 0, ShortHave, ShortPlanned, SupplyShare))
	{
	case STLoopMath::EConsumerExit::Needed:
		EndConsumerWait(State, FString::Printf(TEXT("%s needs the station"), *STLayout::Name(Needing)), true);
		return;
	case STLoopMath::EConsumerExit::Short:
		EndConsumerWait(State, Shortage, true);
		return;
	case STLoopMath::EConsumerExit::Supply:
		EndConsumerWait(State, Supply, true);
		return;
	case STLoopMath::EConsumerExit::Stay:
		break;
	}
	// Why it waits, for readouts.
	if (bRoom)
	{
		State.ConsumerWaitWhy = TEXT("its factory has room again, so it docks again to unload");
	}
	else
	{
		State.ConsumerWaitWhy = FString::Printf(TEXT("%s; it goes when its suppliers will have %.0f %% of a load for it by the time it gets there (now %.0f %%), or when another train needs the station"),
			Want < Planned ? TEXT("its factory has no room for what it holds") : TEXT("empty"), SupplyShare * 100.0, Planned > 0 ? 100.0 * Have / Planned : 0.0);
	}
	// It stays: standing with its autopilot off, so the train and the platforms stay open to players.
	if (!State.bConsumerStanding || Train->IsSelfDrivingEnabled())
	{
		const AFGRailroadTimeTable* TimeTable = Train->GetTimeTable();
		State.bConsumerStanding = true;
		State.ConsumerNextStop = TimeTable ? TimeTable->GetCurrentStop() : INDEX_NONE;
		Train->SetSelfDrivingEnabled(false);
	}
	if (!State.bConsumerWaitLogged)
	{
		State.bConsumerWaitLogged = true;
		UE_LOG(LogSmartTrains, Log, TEXT("CONSUMER %s waits at %s, standing with its autopilot off: %s, %s%s; it goes at %.0f %% of a load, or when another train needs the station"),
			*STLayout::Name(Train), *STLayout::Name(Station), bRoom ? *Room : Want < Planned ? TEXT("the consumer has no room for what it holds") : TEXT("unloaded"),
			*Supply, ShortItems.Num() > 0 ? *(TEXT("; ") + Shortage) : TEXT(""), SupplyShare * 100.0);
	}
	// Room for its cargo: it docks again where it stands and unloads once more; a train that can't goes on with it.
	// Not as its dock ends: the station frees itself only after that.
	if (bRoom && !bDockOver && !Train->IsDocked())
	{
		FString Why;
		if (DockAgain(State, Station, Why))
		{
			State.ConsumerRedockAt = Time;
			UE_LOG(LogSmartTrains, Log, TEXT("CONSUMER %s docks again at %s: %s"), *STLayout::Name(Train), *STLayout::Name(Station), *Room);
		}
		else
		{
			EndConsumerWait(State, FString::Printf(TEXT("%s, but it can't dock again where it stands: %s"), *Room, *Why), true);
		}
	}
}

bool ASTSubsystem::DockAgain(FSTTrainState& State, AFGTrainStationIdentifier* Station, FString& OutWhy)
{
	AFGTrain* Train = State.Train;
	AFGRailroadTimeTable* TimeTable = Train->GetTimeTable();
	AFGBuildableRailroadStation* Building = Station->GetStation();
	if (!TimeTable || TimeTable->GetNumStops() == 0 || !Building)
	{
		OutWhy = TEXT("no timetable or station");
		return false;
	}
	// Its stop at the consumer: the one before the stop it goes on to, else any stop there.
	const int32 Count = TimeTable->GetNumStops();
	int32 Stop = TimeTable->IsValidStop(State.ConsumerNextStop) ? (State.ConsumerNextStop + Count - 1) % Count : INDEX_NONE;
	for (int32 Index = 0; Index < Count && (Stop == INDEX_NONE || TimeTable->GetStop(Stop).Station.Get() != Station); ++Index)
	{
		Stop = Index;
	}
	if (TimeTable->GetStop(Stop).Station.Get() != Station)
	{
		OutWhy = TEXT("its timetable has no stop there");
		return false;
	}
	// The locomotive standing at the station's stop point, facing its connection, leads (as when it arrived).
	AFGLocomotive* Lead = nullptr;
	UFGRailroadTrackConnectionComponent* Ahead = nullptr;
	FString Seen;
	for (AFGLocomotive* Locomotive : STLayout::GetPossibleDockingLocomotives(Train))
	{
		const FRailroadTrackPosition& Position = Locomotive->GetTrackPosition();
		UFGRailroadTrackConnectionComponent* Connection = Position.GetForwardConnection();
		const float Off = FMath::Abs(Position.GetReverseOffset() - TrainConstants::DOCK_STOP_OFFSET);
		Seen += FString::Printf(TEXT("%s%s %.0f cm from the stop point%s"), Seen.IsEmpty() ? TEXT("") : TEXT("; "), *GetNameSafe(Locomotive), Off,
			Connection && Connection->GetStation() == Building ? TEXT("") : TEXT(", not facing the station"));
		if (!Lead && Connection && Connection->GetStation() == Building && Off < TrainConstants::DOCK_DISTANCE)
		{
			Lead = Locomotive;
			Ahead = Connection;
		}
	}
	if (!Lead)
	{
		OutWhy = Seen.IsEmpty() ? FString(TEXT("no locomotive leads")) : Seen;
		return false;
	}
	TimeTable->SetCurrentStop(Stop);
	if (!FSTPlatformAccess::DockWhereItStands(Train, Lead, Ahead, Building))
	{
		OutWhy = TEXT("the game refused the path");
		return false;
	}
	return true;
}

//~ Skipping a pickup (Docs/Architecture.md, "Skipping a pickup")

bool ASTSubsystem::IsPickupCovered(const FSTTrainState& State, const FSTCarWork& Load, double Seconds, FString& OutWhy) const
{
	OutWhy.Reset();
	const FSTJobLeg& Consumer = State.Job.Legs.Last();
	const FSTCarWork* Unload = Consumer.Work.FindByPredicate([&Load](const FSTCarWork& Work) { return !Work.bLoad && Work.Car == Load.Car && Work.Item == Load.Item; });
	const AFGBuildableTrainPlatformCargo* Platform = Unload ? Unload->Platform.Get() : nullptr;
	const UFGInventoryComponent* Inventory = Platform ? Platform->GetInventory() : nullptr;
	if (!Inventory || !Load.Item)
	{
		return false;
	}
	const int32 Held = CountInCar(Load.Car, Load.Item);
	if (mSettings.bWaitForFullCars)
	{
		// Waiting for full cars, only a full car passes its pickup.
		const double Full = STLayout::GetCarCapacity(Cast<AFGFreightWagon>(Load.Car.Get()), Load.Item);
		OutWhy = FString::Printf(TEXT("holds %d of a full %.0f"), Held, Full);
		return Full > 0.0 && Held >= Full;
	}
	// The factory's top rate from this platform; not known, the platform may be empty by then.
	const double PerSecond = GetConsumerRate(State, Platform, Load.Item.Get());
	const double Capacity = STLayout::GetCapacity(Inventory, Load.Item);
	const double OnPlatform = Inventory->GetNumItems(Load.Item);
	const double Need = PerSecond < 0.0 ? Capacity : FMath::Min(Capacity, FMath::Max(0.0, Capacity - OnPlatform) + PerSecond * Seconds);
	OutWhy = FString::Printf(TEXT("holds %d %s, needs %.0f (platform %.0f of %.0f, %s for %.0f s)"), Held, *STNames::Item(Load.Item), Need, OnPlatform, Capacity,
		PerSecond < 0.0 ? TEXT("rate not known") : *FString::Printf(TEXT("%.2f/s"), PerSecond), Seconds);
	return STLoopMath::IsPickupCovered(Held, Capacity, OnPlatform, PerSecond, Seconds);
}

void ASTSubsystem::SkipCoveredPickups(FSTTrainState& State, const AFGTrainStationIdentifier* From)
{
	AFGTrain* Train = State.Train;
	AFGRailroadTimeTable* TimeTable = IsValid(Train) ? Train->GetTimeTable() : nullptr;
	if (!TimeTable || !State.bManaged || mSettings.bObserveOnly || State.bHeld || State.bDepot || !State.bHasJob || State.Job.Kind != ESTJobKind::Loop
		|| State.Job.Legs.Num() < 2 || !From)
	{
		return;
	}
	const int32 Last = State.Job.Legs.Num() - 1;
	const AFGTrainStationIdentifier* Left = From;
	bool bSkipped = false;
	while (State.Job.Leg < Last)
	{
		const FSTJobLeg& Leg = State.Job.Legs[State.Job.Leg];
		// Never back to the station it just left: a train leaving its consumer full would dock there again at once.
		if (State.Job.Legs[State.Job.Leg + 1].Station == Left)
		{
			break;
		}
		// The timetable must be heading for this stop, or passing it would put the two out of step.
		const int32 Current = TimeTable->GetCurrentStop();
		if (!TimeTable->IsValidStop(Current) || TimeTable->GetStop(Current).Station.Get() != Leg.Station || !Leg.Work.ContainsByPredicate([](const FSTCarWork& Work) { return Work.bLoad; }))
		{
			break;
		}
		// When it reaches its consumer without this stop: the legs after it, with their stays.
		double Seconds = 0.0;
		const AFGTrainStationIdentifier* At = From;
		bool bKnown = true;
		for (int32 Next = State.Job.Leg + 1; Next <= Last && bKnown; ++Next)
		{
			const float Travel = EstimateTravelSeconds(At, State.Job.Legs[Next].Station, IsPushPull(Train));
			bKnown = Travel >= 0.f;
			Seconds += Travel + (Next < Last ? EstimateStaySeconds(State.Job.Legs[Next].Station) : 0.f);
			At = State.Job.Legs[Next].Station;
		}
		if (!bKnown)
		{
			break;
		}
		TArray<FString> Covered;
		bool bAll = true;
		for (const FSTCarWork& Work : Leg.Work)
		{
			FString Why;
			if (Work.bLoad)
			{
				bAll = bAll && IsPickupCovered(State, Work, Seconds, Why);
				Covered.Add(Why);
			}
		}
		if (!bAll)
		{
			break;
		}
		UE_LOG(LogSmartTrains, Log, TEXT("SKIP %s passes %s, stop %d of %d: at its consumer in %.0f s, %s"), *STLayout::Name(Train), *STLayout::Name(Leg.Station),
			State.Job.Leg + 1, State.Job.Legs.Num(), Seconds, *FString::Join(Covered, TEXT("; ")));
		From = Leg.Station;
		TimeTable->SetCurrentStop((Current + 1) % TimeTable->GetNumStops());
		++State.Job.Leg;
		bSkipped = true;
	}
	if (bSkipped)
	{
		State.Job.LegStartedAt = Now();
		STAt::TimeTableChanged(GetWorld(), Train);
		UpdateTrainName(State);
	}
}

void ASTSubsystem::EndConsumerWait(FSTTrainState& State, const FString& Why, bool bDrive)
{
	AFGTrain* Train = State.Train;
	AFGTrainStationIdentifier* Station = State.ConsumerWaitStation;
	const bool bStood = State.bConsumerStanding;
	const int32 NextStop = State.ConsumerNextStop;
	State.bConsumerWait = false;
	State.bConsumerStanding = false;
	State.ConsumerWaitStation = nullptr;
	State.ConsumerNextStop = INDEX_NONE;
	State.ConsumerRedockAt = 0.0;
	const double Waited = Now() - State.ConsumerWaitSince;
	// A train that only unloaded goes unremarked; a wait is logged with how it ended.
	if (State.bConsumerWaitLogged)
	{
		UE_LOG(LogSmartTrains, Log, TEXT("CONSUMER %s goes on from %s after %.0f s: %s"), *STLayout::Name(Train), *STLayout::Name(Station), Waited, *Why);
	}
	else
	{
		UE_LOG(LogSmartTrains, Verbose, TEXT("CONSUMER %s goes on from %s after %.0f s: %s"), *STLayout::Name(Train), *STLayout::Name(Station), Waited, *Why);
	}
	if (!bStood || !IsValid(Train))
	{
		return;
	}
	// Its stop at the consumer ends now: the timetable goes on to the stop after it, and the leg is finished as on leaving.
	AFGRailroadTimeTable* TimeTable = Train->GetTimeTable();
	if (TimeTable && TimeTable->IsValidStop(NextStop))
	{
		TimeTable->SetCurrentStop(NextStop);
	}
	if (!Train->IsDocked())
	{
		State.bWasDocked = false;
		OnUndocked(State, Station, Now() - State.DockedAt);
	}
	if (bDrive && !State.bHeld && !State.bDepot && State.Phase != ESTTrainPhase::Parked && !Train->IsPlayerDriven() && !Train->IsSelfDrivingEnabled()
		&& !BeginLineWaitIfTaken(State, Station, State.Job.Leg))
	{
		Train->SetSelfDrivingEnabled(true);
	}
}

//~ One line (Docs/Architecture.md, "One line")

namespace
{
	// A pair's one-line check is worked out again after this long. [s]
	constexpr double LineCheckSeconds = 600.0;
	// Another station doing the same work counts only if it is no further than this many times its own, plus LineSlackSeconds.
	constexpr float LineFarther = 2.f;
	constexpr float LineSlackSeconds = 60.f;
	// A wait this long is logged as a warning, once. [s]
	constexpr double LineWarnSeconds = 600.0;

	// The station the leg is the loop's stop at: its planned one while it goes to another.
	AFGTrainStationIdentifier* PlannedOf(const FSTJobLeg& Leg)
	{
		return Leg.PlannedStation ? Leg.PlannedStation.Get() : Leg.Station.Get();
	}
}

bool ASTSubsystem::IsOneLine(const AFGTrain* Train, const AFGTrainStationIdentifier* From, const AFGTrainStationIdentifier* To)
{
	if (!From || !To || From == To)
	{
		return false;
	}
	const bool bPushPull = IsPushPull(Train);
	const FString Key = FString::Printf(TEXT("%p>%p:%d"), From, To, bPushPull ? 1 : 0);
	const double Time = Now();
	if (const FLineCheck* Known = mLineChecks.Find(Key); Known && Time - Known->At < LineCheckSeconds)
	{
		return Known->bOneLine;
	}
	TArray<const void*> There;
	TArray<const void*> Back;
	for (const AFGBuildableRailroadTrack* Track : FSTTravel::FindWay(From, To, bPushPull))
	{
		There.Add(Track);
	}
	for (const AFGBuildableRailroadTrack* Track : FSTTravel::FindWay(To, From, bPushPull))
	{
		Back.Add(Track);
	}
	TSet<const void*> Own;
	for (const AFGTrainStationIdentifier* Station : { From, To })
	{
		for (const AFGBuildableRailroadTrack* Track : GetStationTracks(Station))
		{
			Own.Add(Track);
		}
	}
	FLineCheck& Check = mLineChecks.FindOrAdd(Key);
	const bool bWas = Check.At > 0.0 && Check.bOneLine;
	Check.bOneLine = STLoopMath::IsOneLine(There, Back, Own);
	Check.At = Time;
	if (Check.bOneLine && !bWas)
	{
		UE_LOG(LogSmartTrains, Log, TEXT("LINE %s and %s are on one line (%d tracks between, no place to pass)%s"), *STLayout::Name(From), *STLayout::Name(To),
			There.Num(), bPushPull ? TEXT(" for push-pull trains") : TEXT(""));
	}
	return Check.bOneLine;
}

bool ASTSubsystem::IsStationFree(const AFGTrainStationIdentifier* Station, const AFGTrain* Self, FString* OutWho) const
{
	const TSet<const AFGBuildableRailroadTrack*> Tracks = GetStationTracks(Station);
	for (TActorIterator<AFGTrain> It(GetWorld()); It; ++It)
	{
		const AFGTrain* Each = *It;
		if (!IsValid(Each) || Each == Self)
		{
			continue;
		}
		for (const AFGRailroadVehicle* Vehicle : STLayout::GetVehicles(Each))
		{
			if (Vehicle && Tracks.Contains(Vehicle->GetTrackPosition().Track.Get()))
			{
				if (OutWho)
				{
					*OutWho = FString::Printf(TEXT("%s stands in it"), *STLayout::Name(Each));
				}
				return false;
			}
		}
		const AFGRailroadTimeTable* TimeTable = Each->GetTimeTable();
		const bool bHeading = Each->IsSelfDrivingEnabled() && !Each->IsDocked() && TimeTable && TimeTable->IsValidStop(TimeTable->GetCurrentStop())
			&& TimeTable->GetStop(TimeTable->GetCurrentStop()).Station.Get() == Station;
		if (bHeading)
		{
			if (OutWho)
			{
				*OutWho = FString::Printf(TEXT("%s is on its way there"), *STLayout::Name(Each));
			}
			return false;
		}
	}
	return true;
}

bool ASTSubsystem::MakeSameWork(const AFGTrain* Train, const FSTJobLeg& Leg, AFGTrainStationIdentifier* Station, FSTJobLeg& OutLeg) const
{
	OutLeg = Leg;
	OutLeg.Station = Station;
	if (!Station || !CanServe(Train, Station) || Leg.Work.Num() == 0)
	{
		return false;
	}
	const TArray<TArray<AFGRailroadVehicle*>> Maps = GetDockMaps(Train, Station);
	if (Maps.Num() == 0)
	{
		return false;
	}
	const TArray<AFGBuildableTrainPlatform*> Platforms = STLayout::GetPlatforms(Station->GetStation());
	for (FSTCarWork& Work : OutLeg.Work)
	{
		const int32 Position = Maps[0].IndexOfByKey(Work.Car.Get());
		AFGBuildableTrainPlatformCargo* Cargo = Platforms.IsValidIndex(Position) ? Cast<AFGBuildableTrainPlatformCargo>(Platforms[Position]) : nullptr;
		const FSTPlatformConfig* Config = FindPlatformConfig(Cargo);
		if (!Config || Config->Role != (Work.bLoad ? ESTRole::Supply : ESTRole::Demand) || !Config->FindRule(Work.Item.Get()))
		{
			return false;
		}
		Work.Platform = Cargo;
	}
	return true;
}

TArray<AFGTrainStationIdentifier*> ASTSubsystem::GetLineStops(const FSTTrainState& State, const AFGTrainStationIdentifier* From, int32 Leg)
{
	TArray<AFGTrainStationIdentifier*> Stops;
	const AFGTrain* Train = State.Train;
	if (!State.bHasJob || !State.Job.Legs.IsValidIndex(Leg) || !From)
	{
		return Stops;
	}
	const FSTJobLeg& Planned = State.Job.Legs[Leg];
	AFGTrainStationIdentifier* Own = PlannedOf(Planned);
	if (!IsOneLine(Train, From, Own))
	{
		return Stops;
	}
	Stops.Add(Own);
	// Others doing the same work: pickups among the suppliers, a delivery among the consumers.
	TArray<AFGTrainStationIdentifier*> Others;
	const bool bLoads = Planned.Work.ContainsByPredicate([](const FSTCarWork& Work) { return Work.bLoad; });
	const bool bUnloads = Planned.Work.ContainsByPredicate([](const FSTCarWork& Work) { return !Work.bLoad; });
	if (bLoads)
	{
		for (const FSTSupplier& Supplier : mSuppliers)
		{
			Others.AddUnique(Supplier.Station.Get());
		}
	}
	if (bUnloads)
	{
		for (const FSTConsumer& Consumer : mConsumers)
		{
			Others.AddUnique(Consumer.Station.Get());
		}
	}
	const bool bPushPull = IsPushPull(Train);
	const float OwnTravel = EstimateTravelSeconds(From, Own, bPushPull);
	TArray<TPair<float, AFGTrainStationIdentifier*>> Found;
	for (AFGTrainStationIdentifier* Other : Others)
	{
		FSTJobLeg Same;
		const float Travel = Other ? EstimateTravelSeconds(From, Other, bPushPull) : -1.f;
		if (!Other || Other == Own || Other == From || Travel < 0.f || (OwnTravel >= 0.f && Travel > OwnTravel * LineFarther + LineSlackSeconds)
			|| !MakeSameWork(Train, Planned, Other, Same) || !IsOneLine(Train, From, Other))
		{
			continue;
		}
		Found.Add(TPair<float, AFGTrainStationIdentifier*>(Travel, Other));
	}
	Found.StableSort([](const TPair<float, AFGTrainStationIdentifier*>& A, const TPair<float, AFGTrainStationIdentifier*>& B) { return A.Key < B.Key; });
	for (const TPair<float, AFGTrainStationIdentifier*>& Each : Found)
	{
		Stops.Add(Each.Value);
	}
	return Stops;
}

AFGTrainStationIdentifier* ASTSubsystem::PickLineStop(const FSTTrainState& State, const TArray<AFGTrainStationIdentifier*>& Stops, FString& OutWhy) const
{
	TArray<bool> Free;
	TArray<bool> WantedEarlier;
	TArray<FString> Taken;
	const double Since = State.bLineWait ? State.LineWaitSince : Now();
	for (AFGTrainStationIdentifier* Stop : Stops)
	{
		FString Who;
		Free.Add(IsStationFree(Stop, State.Train, &Who));
		// Trains waiting longer for it go first.
		const FSTTrainState* Earlier = mTrains.FindByPredicate([&](const FSTTrainState& Other)
		{
			return &Other != &State && Other.bLineWait && IsValid(Other.Train) && Other.LineWaitSince < Since
				&& Other.LineWaitFor.ContainsByPredicate([Stop](const TWeakObjectPtr<AFGTrainStationIdentifier>& Each) { return Each.Get() == Stop; });
		});
		WantedEarlier.Add(Earlier != nullptr);
		if (!Free.Last())
		{
			Taken.Add(FString::Printf(TEXT("%s (%s)"), *STLayout::Name(Stop), *Who));
		}
		else if (Earlier)
		{
			Taken.Add(FString::Printf(TEXT("%s (%s waits for it longer)"), *STLayout::Name(Stop), *STLayout::Name(Earlier->Train)));
		}
	}
	OutWhy = FString::Join(Taken, TEXT(", "));
	const int32 Pick = STLoopMath::PickFreeStop(Free, WantedEarlier);
	return Stops.IsValidIndex(Pick) ? Stops[Pick] : nullptr;
}

bool ASTSubsystem::BeginLineWaitIfTaken(FSTTrainState& State, AFGTrainStationIdentifier* From, int32 Leg)
{
	AFGTrain* Train = State.Train;
	if (!State.bManaged || mSettings.bObserveOnly || State.bHeld || State.bDepot || State.bLineWait || !State.bHasJob || State.Job.Kind != ESTJobKind::Loop
		|| !State.Job.Legs.IsValidIndex(Leg) || !From || !IsValid(Train) || Train->IsPlayerDriven())
	{
		return false;
	}
	const TArray<AFGTrainStationIdentifier*> Stops = GetLineStops(State, From, Leg);
	if (Stops.Num() == 0)
	{
		return false;
	}
	FString Why;
	AFGTrainStationIdentifier* Pick = PickLineStop(State, Stops, Why);
	if (Pick && Pick == State.Job.Legs[Leg].Station)
	{
		return false;
	}
	State.bLineWait = true;
	State.LineWaitSince = Now();
	State.LineWaitFor.Reset();
	for (AFGTrainStationIdentifier* Stop : Stops)
	{
		State.LineWaitFor.Add(Stop);
	}
	State.bLineWaitLogged = false;
	State.bLineWaitWarned = false;
	if (Train->IsSelfDrivingEnabled())
	{
		Train->SetSelfDrivingEnabled(false);
	}
	UE_LOG(LogSmartTrains, Verbose, TEXT("LINE %s stops in %s before going on to %s: %s"), *STLayout::Name(Train), *STLayout::Name(From),
		Pick ? *FString::Printf(TEXT("%s instead"), *STLayout::Name(Pick)) : TEXT("a free station"), Why.IsEmpty() ? TEXT("its stop is another's") : *Why);
	UpdateTrainName(State);
	return true;
}

void ASTSubsystem::CheckLineWait(FSTTrainState& State)
{
	AFGTrain* Train = State.Train;
	if (!IsValid(Train))
	{
		State.bLineWait = false;
		State.LineWaitFor.Reset();
		return;
	}
	// A player in the driver's seat: the wait holds while the train is in the station it left; driving it out ends it.
	if (Train->IsPlayerDriven() && !Train->IsSelfDrivingEnabled())
	{
		if (!STLayout::IsTrainAt(Train, State.LastStation.Get()))
		{
			EndLineWait(State, TEXT("a player drove it out of the station"), false);
		}
		return;
	}
	if (Train->IsSelfDrivingEnabled())
	{
		EndLineWait(State, TEXT("a player switched its autopilot on"), false);
		return;
	}
	if (State.bHeld || State.bDepot || State.Phase == ESTTrainPhase::Parked || !State.bHasJob)
	{
		EndLineWait(State, TEXT("it was held, parked or has no job"), false);
		return;
	}
	if (State.Job.Kind != ESTJobKind::Loop)
	{
		EndLineWait(State, TEXT("its job is no loop now"), true);
		return;
	}
	// Its dock is over but not yet counted (the job moves on to the next leg when it is).
	if (Train->IsDocked() || State.bWasDocked)
	{
		return;
	}
	AFGTrainStationIdentifier* From = State.LastStation.Get();
	if (!From || !STLayout::IsTrainAt(Train, From))
	{
		EndLineWait(State, TEXT("it doesn't stand in the station it left"), true);
		return;
	}
	const int32 Leg = State.Job.Leg;
	const TArray<AFGTrainStationIdentifier*> Stops = GetLineStops(State, From, Leg);
	if (Stops.Num() == 0)
	{
		EndLineWait(State, TEXT("its next stop isn't on one line with this station now"), true);
		return;
	}
	State.LineWaitFor.Reset();
	for (AFGTrainStationIdentifier* Stop : Stops)
	{
		State.LineWaitFor.Add(Stop);
	}
	FString Why;
	AFGTrainStationIdentifier* Pick = PickLineStop(State, Stops, Why);
	const double Waited = Now() - State.LineWaitSince;
	if (!Pick)
	{
		if (!State.bLineWaitLogged)
		{
			State.bLineWaitLogged = true;
			UE_LOG(LogSmartTrains, Log, TEXT("LINE %s waits in %s, standing with its autopilot off, until a station for its next stop is free on the one line: %s"),
				*STLayout::Name(Train), *STLayout::Name(From), *Why);
		}
		if (!State.bLineWaitWarned && Waited >= LineWarnSeconds)
		{
			State.bLineWaitWarned = true;
			UE_LOG(LogSmartTrains, Warning, TEXT("LINE %s has waited %.0f s in %s for %s. If every station on this line holds a train that waits for another of them, the line has as many trains as stations: it needs at least one station more than the trains running on it."),
				*STLayout::Name(Train), Waited, *STLayout::Name(From), *Why);
		}
		return;
	}
	FSTJobLeg& Current = State.Job.Legs[Leg];
	if (Pick != Current.Station)
	{
		FSTJobLeg Same;
		if (!MakeSameWork(Train, Current, Pick, Same))
		{
			EndLineWait(State, FString::Printf(TEXT("%s can't do its stop's work after all"), *STLayout::Name(Pick)), true);
			return;
		}
		AFGTrainStationIdentifier* Own = PlannedOf(Current);
		Same.PlannedStation = Pick == Own ? nullptr : Own;
		UE_LOG(LogSmartTrains, Log, TEXT("LINE %s goes to %s for stop %d of job %d%s"), *STLayout::Name(Train), *STLayout::Name(Pick), Leg + 1, State.Job.Id,
			Pick == Own ? TEXT(", its own station again") : *FString::Printf(TEXT(" instead of %s (%s)"), *STLayout::Name(Own), *Why));
		Current = MoveTemp(Same);
		State.Job.Summary = SummarizeLegs(State.Job.Legs);
		WriteJob(State, TEXT("a free station on one line"));
	}
	EndLineWait(State, FString::Printf(TEXT("%s is free"), *STLayout::Name(Pick)), true);
}

void ASTSubsystem::EndLineWait(FSTTrainState& State, const FString& Why, bool bDrive)
{
	if (!State.bLineWait)
	{
		return;
	}
	AFGTrain* Train = State.Train;
	State.bLineWait = false;
	State.LineWaitFor.Reset();
	const double Waited = Now() - State.LineWaitSince;
	if (State.bLineWaitLogged)
	{
		UE_LOG(LogSmartTrains, Log, TEXT("LINE %s goes on from %s after %.0f s: %s"), *STLayout::Name(Train), *STLayout::Name(State.LastStation.Get()), Waited, *Why);
	}
	else
	{
		UE_LOG(LogSmartTrains, Verbose, TEXT("LINE %s goes on from %s after %.0f s: %s"), *STLayout::Name(Train), *STLayout::Name(State.LastStation.Get()), Waited, *Why);
	}
	if (bDrive && IsValid(Train) && State.bHasJob && !State.bHeld && !State.bDepot && State.Phase != ESTTrainPhase::Parked && !Train->IsPlayerDriven() && !Train->IsSelfDrivingEnabled())
	{
		Train->SetSelfDrivingEnabled(true);
	}
	UpdateTrainName(State);
}

bool ASTSubsystem::HoldsOtherCargo(const FSTTrainState& State, const FSTJob& Loop) const
{
	for (AFGFreightWagon* Car : GetCars(State.Train))
	{
		for (const TPair<UClass*, int32>& Held : GetCarCargo(Car))
		{
			const bool bCarried = Loop.Legs.ContainsByPredicate([&](const FSTJobLeg& Leg)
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
	for (AFGFreightWagon* Car : GetCars(Train))
	{
		const int32 Position = Maps[0].IndexOfByKey(Car);
		AFGBuildableTrainPlatformCargo* Cargo = Platforms.IsValidIndex(Position) ? Cast<AFGBuildableTrainPlatformCargo>(Platforms[Position]) : nullptr;
		const FSTPlatformConfig* Config = FindPlatformConfig(Cargo);
		if (!Config || Config->Role != (Kind == ESTJobKind::Sink ? ESTRole::Sink : ESTRole::Demand))
		{
			continue;
		}
		for (const TPair<UClass*, int32>& Held : GetCarCargo(Car))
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
	for (AFGFreightWagon* Car : GetCars(Train))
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
		if (!Station || bTried || State.ClearTried.Contains(Station) || IsJustLeft(State, Station))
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
		const bool bBehind = IsJustLeft(State, Target);
		if (!bNoWay && !bBehind && !bCantDrive && !bTooLong)
		{
			return;
		}
		const FString Reason = bNoWay ? FString(TEXT("no way there from where it is"))
			: bBehind ? FString(TEXT("it just left that station"))
			: bCantDrive ? FString::Printf(TEXT("the game can't drive it there (%s)"), *StaticEnum<ESelfDrivingLocomotiveError>()->GetNameStringByValue(State.SelfDrivingError))
			: FString(TEXT("it took longer than the Sink delay"));
		UE_LOG(LogSmartTrains, Warning, TEXT("LOOP %s: gives up its %s to %s after %.0f s: %s"), *STLayout::Name(Train),
			State.Job.Kind == ESTJobKind::Sink ? TEXT("Sink trip") : TEXT("delivery"), *STLayout::Name(Target), Age, *Reason);
		if (Target)
		{
			State.ClearTried.Add(Target);
		}
		EndJob(State, *FString::Printf(TEXT("given up: %s"), *Reason));
		After = ESTJobKind::Deliver;
	}
	const FSTConsumer* Consumer = FindConsumer(State.LoopConsumer.Get());
	// At a depot signal while its consumer is still its own; given another consumer (or none), back on the line first.
	if (State.bDepot)
	{
		if (Consumer && Consumer->Trains.Contains(Train))
		{
			CheckDepotDrive(State);
			return;
		}
		WakeFromDepot(State, Consumer ? TEXT("it serves another consumer now") : TEXT("its consumer has no loop any more"));
	}
	FSTJob Loop;
	FString Why;
	if (!Consumer || !MakeLoopJob(State, *Consumer, Loop, Why))
	{
		const FString Reason = Consumer ? Why : State.IdleReason;
		if (State.bHasJob)
		{
			EndJob(State, *Reason);
		}
		StopAtStation(State, *Reason);
		State.IdleReason = Reason;
		return;
	}
	// The same loop as it runs: nothing to do.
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
			// A stop made at another station on one line is still the loop's stop (Docs/Architecture.md, "One line").
			if (PlannedOf(X) != Y.Station || X.Work.Num() != Y.Work.Num() || X.SkipCars != Y.SkipCars)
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
	if (State.bHasJob && State.Job.Kind == ESTJobKind::Loop && SameLegs(State.Job, Loop))
	{
		return;
	}
	// Cargo its new loop doesn't carry in that car goes first (Docs/Architecture.md, "Switching patterns"): it unloads at
	// consumers that take it, its old one first, and only after the Sink delay (or when no consumer takes it) at a Sink
	// no other train is heading to. It never queues for a Sink.
	if (After != ESTJobKind::Sink && HoldsOtherCargo(State, Loop))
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
		if (!Old || State.ClearTried.Contains(Old) || IsJustLeft(State, Old) || !MakeUnloadJob(State, Old, ESTJobKind::Deliver, Loop, Unload) || !CanReachNow(Train, Old))
		{
			float Best = TNumericLimits<float>::Max();
			for (const FSTConsumer& Each : mConsumers)
			{
				FSTJob Job;
				const float Travel = State.LastStation ? EstimateTravelSeconds(State.LastStation.Get(), Each.Station.Get(), IsPushPull(Train)) : 0.f;
				if (!State.ClearTried.Contains(Each.Station) && !IsJustLeft(State, Each.Station.Get()) && Travel >= 0.f && Travel < Best
					&& MakeUnloadJob(State, Each.Station.Get(), ESTJobKind::Deliver, Loop, Job) && CanReachNow(Train, Each.Station.Get()))
				{
					Best = Travel;
					Unload = MoveTemp(Job);
				}
			}
		}
		const double Clearing = Now() - State.ClearingSince;
		const bool bSinkDue = Unload.Legs.Num() == 0 || Clearing >= 60.0 * mSettings.SinkAfterMinutes;
		FSTJob ToSink;
		AFGTrainStationIdentifier* Sink = bSinkDue ? FindSinkStation(State, Loop) : nullptr;
		if (Sink && MakeUnloadJob(State, Sink, ESTJobKind::Sink, Loop, ToSink))
		{
			ToSink.Id = mNextJobId++;
			ToSink.StartedAt = Now();
			ToSink.LegStartedAt = ToSink.StartedAt;
			CommitJob(State, MoveTemp(ToSink), FString::Printf(TEXT("%s: switching patterns to %s; after %.0f min, what no consumer took goes to a sink (%s)"),
				*STLayout::Name(Train), *STLayout::Name(Consumer->Station.Get()), Clearing / 60.0, *ToSink.Summary));
			return;
		}
		if (Unload.Legs.Num() > 0)
		{
			Unload.Id = mNextJobId++;
			Unload.StartedAt = Now();
			Unload.LegStartedAt = Unload.StartedAt;
			CommitJob(State, MoveTemp(Unload), FString::Printf(TEXT("%s: switching patterns to %s; %s first%s"), *STLayout::Name(Train),
				*STLayout::Name(Consumer->Station.Get()), *Unload.Summary, bSinkDue ? TEXT(" (every Sink taken)") : TEXT("")));
			return;
		}
		if (HasSinkStation(State, Loop))
		{
			// Every Sink it fits is taken and no consumer takes its cargo: it starts its loop with it and tries again
			// after each round, so it never stands on the line waiting.
			UE_LOG(LogSmartTrains, Log, TEXT("LOOP %s: every Sink for its leftover cargo is taken; it starts its loop with it and tries again after each round"),
				*STLayout::Name(Train));
		}
		else
		{
			UE_LOG(LogSmartTrains, Warning, TEXT("LOOP %s: holds cargo its new loop doesn't carry and no consumer or Sink platform takes it now; it starts its loop with it and tries again after each round (/st emptycars clears it)"),
				*STLayout::Name(Train));
		}
	}
	else
	{
		State.ClearingSince = -1.0;
		State.ClearTried.Reset();
	}
	// Holding its loop's cargo (back from a depot signal full, or loaded when the loop was given): its consumer comes
	// first.
	if (Loop.Legs.Num() > 1)
	{
		const FSTJobLeg& Delivery = Loop.Legs.Last();
		const bool bLoaded = Delivery.Work.ContainsByPredicate([](const FSTCarWork& Work) { return !Work.bLoad && CountInCar(Work.Car, Work.Item) > 0; });
		if (bLoaded)
		{
			Loop.Leg = Loop.Legs.Num() - 1;
		}
	}
	// The pattern its cars carry on the loop.
	State.CarSets.Reset();
	for (AFGFreightWagon* Car : GetCars(Train))
	{
		FSTCarItems& Items = State.CarSets.AddDefaulted_GetRef();
		for (const FSTCarWork& Work : Loop.Legs.Last().Work)
		{
			if (Work.Car == Car)
			{
				Items.Items.AddUnique(Work.Item);
			}
		}
	}
	Loop.Id = mNextJobId++;
	Loop.StartedAt = Now();
	Loop.LegStartedAt = Loop.StartedAt;
	State.IdleReason = Why;
	CommitJob(State, MoveTemp(Loop), FString::Printf(TEXT("%s: loop %s%s"), *STLayout::Name(Train), *Loop.Summary, Why.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" (%s)"), *Why)));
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
	// A loop whose current stop is the station the train just left (given just after it left its consumer still holding
	// cargo, it starts at that consumer) starts at the next stop at another station instead.
	if (State.Job.Kind == ESTJobKind::Loop && IsJustLeft(State, State.Job.Legs[State.Job.Leg].Station))
	{
		AFGTrainStationIdentifier* Behind = State.Job.Legs[State.Job.Leg].Station;
		for (int32 Step = 1; Step < State.Job.Legs.Num(); ++Step)
		{
			const int32 Next = (State.Job.Leg + Step) % State.Job.Legs.Num();
			if (State.Job.Legs[Next].Station != Behind)
			{
				UE_LOG(LogSmartTrains, Log, TEXT("LOOP %s: just left %s; job %d starts at stop %d of %d, %s (%s)"),
					*STLayout::Name(Train), *STLayout::Name(Behind), State.Job.Id, Next + 1, State.Job.Legs.Num(), *STLayout::Name(State.Job.Legs[Next].Station), Why);
				State.Job.Leg = Next;
				State.Job.LegStartedAt = Now();
				break;
			}
		}
	}
	// The stops from the one it drives to next. Docked at its current leg, that is the following one: the game moved its
	// timetable on when it docked (Docs/Architecture.md, "Timetables"). A loop writes all its stops, which the timetable
	// repeats; other jobs only the ones left.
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
		Stop.DockingRuleSet = MakeRules(Leg, mSettings.bWaitForFullCars && State.Job.Kind == ESTJobKind::Loop);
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
		UE_LOG(LogSmartTrains, Log, TEXT("%s: no loop (%s); it stops at the next station it docks at"), *STLayout::Name(Train), Why);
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

//~ Readouts of the plan

FString ASTSubsystem::DescribeWork(const FSTTrainState& State) const
{
	if (!State.bManaged)
	{
		return FString();
	}
	if (State.bHeld)
	{
		return TEXT("held");
	}
	if (State.bDepot)
	{
		const FSTConsumer* Consumer = FindConsumer(State.LoopConsumer.Get());
		return FString::Printf(TEXT("%s: %s uses %.0f %% of its machines now"), State.Phase == ESTTrainPhase::Parked ? TEXT("waiting full at a depot signal")
			: mDepotTrips.Contains(State.Train) ? TEXT("on its way to a depot signal, full") : TEXT("spare, filling up at its suppliers before it parks"),
			Consumer ? *STLayout::Name(Consumer->Station.Get()) : TEXT("its consumer"), Consumer ? 100.0 * Consumer->Use : 0.0);
	}
	if (!State.bHasJob)
	{
		return FString::Printf(TEXT("no loop: %s"), State.IdleReason.IsEmpty() ? TEXT("not planned yet") : *State.IdleReason);
	}
	if (State.bConsumerWait && State.bConsumerStanding)
	{
		return FString::Printf(TEXT("waits at %s: %s"), *STLayout::Name(State.ConsumerWaitStation.Get()), State.ConsumerWaitWhy.IsEmpty() ? TEXT("deciding") : *State.ConsumerWaitWhy);
	}
	if (State.bLineWait)
	{
		TArray<FString> Stations;
		for (const TWeakObjectPtr<AFGTrainStationIdentifier>& Each : State.LineWaitFor)
		{
			Stations.Add(STLayout::Name(Each.Get()));
		}
		return FString::Printf(TEXT("waits for a free station on a one-track line: %s"), Stations.Num() > 0 ? *FString::Join(Stations, TEXT(" or ")) : TEXT("its next stop"));
	}
	const FSTJob& Job = State.Job;
	const FSTJobLeg* Leg = Job.Legs.IsValidIndex(Job.Leg) ? &Job.Legs[Job.Leg] : nullptr;
	FString Where;
	if (Leg)
	{
		Where = FString::Printf(TEXT(", to %s"), *STLayout::Name(Leg->Station));
	}
	switch (Job.Kind)
	{
	case ESTJobKind::Deliver:
		return FString::Printf(TEXT("switching patterns: delivering what it holds at %s"), *STLayout::Name(Job.AnchorStation.Get()));
	case ESTJobKind::Sink:
		return FString::Printf(TEXT("switching patterns: unloading what no consumer took at %s"), *STLayout::Name(Job.AnchorStation.Get()));
	default:
		return FString::Printf(TEXT("loop for %s (round %d, stop %d of %d%s)"), *STLayout::Name(Job.AnchorStation.Get()), Job.Rounds + 1, Job.Leg + 1, Job.Legs.Num(), *Where);
	}
}

FSTMonitorView ASTSubsystem::MakeMonitorView() const
{
	FSTMonitorView View;
	int32 Managed = 0;
	int32 Looping = 0;
	int32 Switching = 0;
	int32 Idle = 0;
	for (const FSTTrainState& State : mTrains)
	{
		if (!State.bManaged || !IsValid(State.Train))
		{
			continue;
		}
		++Managed;
		Looping += State.bHasJob && State.Job.Kind == ESTJobKind::Loop ? 1 : 0;
		Switching += State.bHasJob && State.Job.Kind != ESTJobKind::Loop ? 1 : 0;
		Idle += State.bHasJob ? 0 : 1;
		FSTMonitorRow& Row = View.Trains.AddDefaulted_GetRef();
		Row.Title = STLayout::Name(State.Train);
		Row.Verdict = State.bHeld ? TEXT("Held") : State.bConsumerWait && State.bConsumerStanding ? TEXT("Waiting at its consumer") : State.bLineWait ? TEXT("Waiting for a free station") : State.bDepot ? (mDepotTrips.Contains(State.Train) ? TEXT("At a depot") : TEXT("Filling to park")) : !State.bHasJob ? TEXT("No loop") : State.Job.Kind == ESTJobKind::Loop ? TEXT("On its loop") : TEXT("Switching");
		Row.Severity = !State.bHasJob && !State.bHeld ? 1 : 0;
		Row.Columns.Add(State.LoopConsumer ? STLayout::Name(State.LoopConsumer.Get()) : FString(TEXT("-")));
		Row.Details.Add(DescribeWork(State));
	}
	View.Trains.Sort([](const FSTMonitorRow& A, const FSTMonitorRow& B) { return A.Severity != B.Severity ? A.Severity > B.Severity : A.Title < B.Title; });
	int32 Unserved = 0;
	double TotalNeed = 0.0;
	for (const FSTConsumer& Consumer : mConsumers)
	{
		TotalNeed += Consumer.Trains.Num() > 0 || Consumer.Target > 0 ? Consumer.Need : 0.0;
	}
	// Share of a supplier's takings it can give: below 1 when loops take more than it makes.
	auto GiveShare = [this](int32 Supplier)
	{
		const FSTSupplier* Each = mSuppliers.IsValidIndex(Supplier) ? &mSuppliers[Supplier] : nullptr;
		return Each && Each->Rate >= 0.0 && Each->Taken > Each->Rate ? Each->Rate / Each->Taken : 1.0;
	};
	// The whole network per item (Docs/Architecture.md, "Monitor"): what suppliers make, what consumers use at their
	// run level and what they can get. [car loads/min]
	struct FItemTotals
	{
		double Made = 0.0;
		double Used = 0.0;
		double Given = 0.0;
		int32 Suppliers = 0;
		int32 Unknown = 0;
		int32 Consumers = 0;
		int32 Short = 0;
		TArray<FString> SupplierLines;
		TArray<FString> ConsumerLines;
		TArray<FString> Holds;
	};
	TMap<UClass*, FItemTotals> Totals;
	double AllUsed = 0.0;
	double AllGiven = 0.0;
	double TrainsNeeded = 0.0;
	int32 RatesUnknown = 0;
	for (const FSTConsumer& Consumer : mConsumers)
	{
		FSTMonitorRow& Row = View.Consumers.AddDefaulted_GetRef();
		Row.Title = STLayout::Name(Consumer.Station.Get());
		TArray<FString> Pattern;
		for (const FSTLoopSlot& Slot : Consumer.Slots)
		{
			TArray<FString> Names;
			for (const TWeakObjectPtr<UClass>& Item : Slot.Items)
			{
				Names.Add(STNames::Item(Item.Get()));
			}
			Pattern.Add(FString::Printf(TEXT("P%d %s"), Slot.Index + 1, *FString::Join(Names, TEXT(" + "))));
		}
		const bool bServed = Consumer.Trains.Num() > 0;
		// A relay whose output no loop needs now: no trains is right.
		const bool bIdle = !bServed && Consumer.RunLevel <= 0.0 && Consumer.Sources.Num() > 0;
		Unserved += bServed || bIdle ? 0 : 1;
		Row.Verdict = FString(bServed ? TEXT("Served") : bIdle ? TEXT("Idle") : TEXT("Unserved"))
			+ (Consumer.Priority == ESTPriority::Medium ? FString() : FString::Printf(TEXT(" · %s priority"), STNames::Priority(Consumer.Priority)))
			+ (Consumer.Cause.IsEmpty() ? FString() : TEXT(" · ") + Consumer.Cause);
		Row.Severity = bIdle ? 0 : bServed ? (Consumer.Problem.IsEmpty() ? 0 : 1) : 2;
		Row.Columns.Add(FString::Printf(TEXT("%.2f"), Consumer.Rate));
		Row.Columns.Add(FString::Printf(TEXT("%.1f min"), Consumer.RoundTrip / 60.0));
		const bool bCounted = bServed || Consumer.Target > 0;
		Row.Columns.Add(bCounted && TotalNeed > 0.0 && Consumer.Need > 0.0 ? FString::Printf(TEXT("%.0f%%"), 100.0 * Consumer.Need / TotalNeed) : FString(TEXT("-")));
		Row.Columns.Add(FString::Printf(TEXT("%d"), Consumer.Trains.Num()));
		// What its machines use at its run level against what its suppliers can give, per item and in all.
		TMap<UClass*, TPair<double, double>> UseOf;
		for (const FSTLoopSlot& Slot : Consumer.Slots)
		{
			for (int32 Item = 0; Item < Slot.Items.Num(); ++Item)
			{
				UseOf.FindOrAdd(Slot.Items[Item].Get()).Key += Slot.ItemRates.IsValidIndex(Item) ? Slot.ItemRates[Item] * Consumer.RunLevel : 0.0;
			}
		}
		for (const FSTLoopSource& Source : Consumer.Sources)
		{
			UseOf.FindOrAdd(Source.Item.Get()).Value += Source.Taken * GiveShare(Source.Supplier);
		}
		double Wants = 0.0;
		double Gets = 0.0;
		const FStationRates* Rates = mStationRates.Find(Consumer.Station);
		for (const TPair<UClass*, TPair<double, double>>& Each : UseOf)
		{
			Wants += Each.Value.Key;
			Gets += FMath::Min(Each.Value.Value, Each.Value.Key);
			FItemTotals& ItemTotal = Totals.FindOrAdd(Each.Key);
			ItemTotal.Used += Each.Value.Key;
			ItemTotal.Given += FMath::Min(Each.Value.Value, Each.Value.Key);
			++ItemTotal.Consumers;
			const bool bShort = Each.Value.Value < Each.Value.Key * ItemShortShare;
			ItemTotal.Short += bShort ? 1 : 0;
			ItemTotal.ConsumerLines.Add(Consumer.RunLevel <= 0.0 ? FString::Printf(TEXT("%s: idle (its output isn't needed now)"), *Row.Title)
				: FString::Printf(TEXT("%s: uses %s, can get %.0f %%"), *Row.Title, *PerMinuteText(Each.Key, FromCarLoads(Each.Key, Each.Value.Key)),
					Each.Value.Key > 0.0 ? 100.0 * FMath::Min(Each.Value.Value / Each.Value.Key, 1.0) : 100.0));
			if (bShort && Rates)
			{
				for (const TPair<TWeakObjectPtr<UClass>, double>& Out : Rates->Out)
				{
					if (Out.Key.Get() && Out.Key.Get() != Each.Key)
					{
						ItemTotal.Holds.AddUnique(STNames::Item(Out.Key.Get()));
					}
				}
			}
		}
		AllUsed += Wants;
		AllGiven += Gets;
		TrainsNeeded += Consumer.Need > 0.0 ? FMath::Max(Consumer.Need, 1.0) : 0.0;
		RatesUnknown += Consumer.bRateKnown ? 0 : 1;
		const double GetsShare = Wants > 0.0 ? Gets / Wants : -1.0;
		Row.Columns.Add(GetsShare >= 0.0 ? FString::Printf(TEXT("%.0f%%"), 100.0 * GetsShare) : FString(TEXT("-")));
		Row.Values = {static_cast<float>(Consumer.Rate), static_cast<float>(Consumer.RoundTrip / 60.0),
			bCounted && TotalNeed > 0.0 && Consumer.Need > 0.0 ? static_cast<float>(100.0 * Consumer.Need / TotalNeed) : NoValue,
			static_cast<float>(Consumer.Trains.Num()), GetsShare >= 0.0 ? static_cast<float>(GetsShare) : NoValue};
		Row.Details.Add(FString::Printf(TEXT("Pattern: %s"), *FString::Join(Pattern, TEXT(" | "))));
		for (const FSTLoopSlot& Slot : Consumer.Slots)
		{
			Row.Pattern.Add(Slot.Items.Num() > 0 ? TSubclassOf<UFGItemDescriptor>(Slot.Items[0].Get()) : TSubclassOf<UFGItemDescriptor>());
		}
		Row.Trains = Consumer.Trains.Num();
		Row.Target = Consumer.Target;
		Row.AtDepot = Consumer.AtDepot;
		Row.Use = static_cast<float>(Consumer.Use);
		if (Consumer.AtDepot > 0)
		{
			Row.Details.Add(FString::Printf(TEXT("%d of its trains wait at depot signals: its machines want %.0f %% of their input now"), Consumer.AtDepot, 100.0 * Consumer.Use));
		}
		TArray<FString> Sources;
		for (const FSTLoopSource& Source : Consumer.Sources)
		{
			if (mSuppliers.IsValidIndex(Source.Supplier))
			{
				Sources.Add(FString::Printf(TEXT("%s from %s (%.2f car loads/min)"), *STNames::Item(Source.Item.Get()), *STLayout::Name(mSuppliers[Source.Supplier].Station.Get()), Source.Taken));
			}
		}
		if (Sources.Num() > 0)
		{
			Row.Details.Add(FString::Printf(TEXT("Suppliers: %s"), *FString::Join(Sources, TEXT(", "))));
		}
		if (!Consumer.RunWhy.IsEmpty() && !bIdle)
		{
			Row.Details.Add(FString::Printf(TEXT("Runs at %.0f %%: %s"), 100.0 * Consumer.RunLevel, *Consumer.RunWhy));
		}
		if (!Consumer.Problem.IsEmpty())
		{
			Row.Details.Add(Consumer.Problem);
			Row.Advice = Consumer.Problem;
		}
	}
	View.Consumers.Sort([](const FSTMonitorRow& A, const FSTMonitorRow& B) { return A.Severity != B.Severity ? A.Severity > B.Severity : A.Title < B.Title; });
	for (const FSTSupplier& Supplier : mSuppliers)
	{
		UClass* Item = Supplier.Item.Get();
		FSTMonitorRow& Row = View.Suppliers.AddDefaulted_GetRef();
		Row.Title = STLayout::Name(Supplier.Station.Get());
		Row.Item = Item;
		const bool bKnown = Supplier.Rate >= 0.0;
		const bool bOver = bKnown && Supplier.Taken > Supplier.Rate * 1.01;
		const double Ratio = bKnown && Supplier.Rate > 0.0 ? Supplier.Taken / Supplier.Rate : -1.0;
		Row.Verdict = !bKnown ? TEXT("Rate not known") : Supplier.Taken <= 0.0 ? TEXT("Not used") : bOver ? TEXT("Over its rate") : TEXT("Used");
		Row.Severity = bOver ? 1 : 0;
		Row.Columns.Add(STNames::Item(Item));
		Row.Columns.Add(bKnown ? PerMinuteText(Item, FromCarLoads(Item, Supplier.Rate)) : FString(TEXT("not known")));
		Row.Columns.Add(PerMinuteText(Item, FromCarLoads(Item, Supplier.Taken)));
		Row.Columns.Add(RatioText(Ratio));
		Row.Values = {NoValue, bKnown ? static_cast<float>(FromCarLoads(Item, Supplier.Rate)) : NoValue, static_cast<float>(FromCarLoads(Item, Supplier.Taken)),
			Ratio >= 0.0 ? static_cast<float>(Ratio) : NoValue};
		if (bOver)
		{
			Row.Details.Add(FString::Printf(TEXT("Loops take %s, it makes %s: they share what it makes, so their consumers get less."),
				*PerMinuteText(Item, FromCarLoads(Item, Supplier.Taken)), *PerMinuteText(Item, FromCarLoads(Item, Supplier.Rate))));
		}
		if (!Supplier.ScoreWhy.IsEmpty())
		{
			Row.Details.Add(FString::Printf(TEXT("Score %.2f: %s"), Supplier.Score, *Supplier.ScoreWhy));
		}
		FItemTotals& ItemTotal = Totals.FindOrAdd(Item);
		++ItemTotal.Suppliers;
		ItemTotal.Unknown += bKnown ? 0 : 1;
		ItemTotal.Made += bKnown ? Supplier.Rate : 0.0;
		ItemTotal.SupplierLines.Add(FString::Printf(TEXT("%s: makes %s, loops take %s"), *Row.Title,
			bKnown ? *PerMinuteText(Item, FromCarLoads(Item, Supplier.Rate)) : TEXT("a rate not known yet"), *PerMinuteText(Item, FromCarLoads(Item, Supplier.Taken))));
		RatesUnknown += bKnown ? 0 : 1;
	}
	View.Suppliers.Sort([](const FSTMonitorRow& A, const FSTMonitorRow& B) { return A.Severity != B.Severity ? A.Severity > B.Severity : A.Title < B.Title; });

	// The network per item. Order: the smallest share of its use made first (no supplier at all leads), then the
	// biggest shortfall; items nobody uses last.
	struct FItemRow
	{
		FSTMonitorRow Row;
		double Covered = 0.0;
		double Shortfall = 0.0;
	};
	TArray<FItemRow> ItemRows;
	int32 ItemsShort = 0;
	int32 ItemsUnused = 0;
	for (TPair<UClass*, FItemTotals>& Each : Totals)
	{
		UClass* Item = Each.Key;
		FItemTotals& Total = Each.Value;
		if (!Item)
		{
			continue;
		}
		FItemRow& Entry = ItemRows.AddDefaulted_GetRef();
		FSTMonitorRow& Row = Entry.Row;
		Row.Title = STNames::Item(Item);
		Row.Item = Item;
		const double Made = FromCarLoads(Item, Total.Made);
		const double Used = FromCarLoads(Item, Total.Used);
		const bool bGuess = Total.Unknown > 0 && Total.Made < Total.Used;
		const double Ratio = Total.Made > 0.0 ? Total.Used / Total.Made : -1.0;
		Entry.Covered = Total.Used <= 0.0 ? DBL_MAX : bGuess ? 1.0 : Total.Made / Total.Used;
		Entry.Shortfall = FMath::Max(0.0, Used - Made);
		const FString Holds = Total.Holds.Num() > 0 ? FString::Printf(TEXT(" It holds back %s."), *FString::Join(Total.Holds, TEXT(", "))) : FString();
		if (Total.Used > 0.0 && Total.Suppliers == 0)
		{
			Row.Verdict = TEXT("No supplier");
			Row.Severity = 2;
			Row.Advice = FString::Printf(TEXT("No station on the rail network supplies it: build a %s factory and give its station a Supply platform, or set an existing one up.%s"),
				*Row.Title, *Holds);
		}
		else if (bGuess)
		{
			Row.Verdict = TEXT("Rate not known");
			Row.Advice = FString::Printf(TEXT("%d of its suppliers' rates aren't known yet: they are being scanned, or set those stations up from their factories."), Total.Unknown);
		}
		else if (Total.Used > 0.0 && Total.Made < Total.Used * ItemShortShare)
		{
			Row.Verdict = TEXT("Short");
			Row.Severity = Total.Made < Total.Used * ItemStarvedShare ? 2 : 1;
			Row.Advice = FString::Printf(TEXT("Make %s more and supply it on a train station.%s"), *PerMinuteText(Item, Used - Made), *Holds);
		}
		else if (Total.Used <= 0.0)
		{
			Row.Verdict = Total.Consumers > 0 ? TEXT("Not needed now") : TEXT("Unused output");
			Row.Advice = Total.Consumers > 0 ? FString(TEXT("Its consumers are relays whose output no loop needs now."))
				: FString::Printf(TEXT("Nothing on the rail network uses it: %s could feed a new factory."), *PerMinuteText(Item, Made));
		}
		else if (Total.Made > Total.Used * ItemSurplusShare)
		{
			Row.Verdict = TEXT("Surplus");
			Row.Advice = FString::Printf(TEXT("%s more is made than used: it could feed a new factory."), *PerMinuteText(Item, Made - Used));
		}
		else
		{
			Row.Verdict = TEXT("Balanced");
		}
		ItemsShort += Row.Severity > 0 ? 1 : 0;
		ItemsUnused += Row.Verdict == TEXT("Unused output") || Row.Verdict == TEXT("Surplus") ? 1 : 0;
		Row.Columns.Add(Total.Suppliers == 0 ? FString(TEXT("none")) : (Total.Unknown > 0 ? PerMinuteText(Item, Made) + TEXT(" +?") : PerMinuteText(Item, Made)));
		Row.Columns.Add(PerMinuteText(Item, Used));
		Row.Columns.Add(Total.Made > 0.0 ? RatioText(Ratio) : (Total.Used > 0.0 ? FString(TEXT("no supply")) : FString(TEXT("-"))));
		Row.Columns.Add((Made >= Used ? TEXT("+") : TEXT("-")) + PerMinuteText(Item, FMath::Abs(Made - Used)));
		Row.Columns.Add(Total.Consumers > 0 ? FString::Printf(TEXT("%d of %d"), Total.Short, Total.Consumers) : FString(TEXT("-")));
		Row.Values = {Total.Suppliers > 0 ? static_cast<float>(Made) : NoValue, static_cast<float>(Used),
			Total.Made > 0.0 ? static_cast<float>(Ratio) : (Total.Used > 0.0 ? FLT_MAX : NoValue), static_cast<float>(Made - Used),
			Total.Consumers > 0 ? static_cast<float>(Total.Short) : NoValue};
		Row.Details.Add(FString::Printf(TEXT("Made %s by %d supplier%s, used %s by %d consumer%s at their run level."), *PerMinuteText(Item, Made), Total.Suppliers,
			Total.Suppliers == 1 ? TEXT("") : TEXT("s"), *PerMinuteText(Item, Used), Total.Consumers, Total.Consumers == 1 ? TEXT("") : TEXT("s")));
		for (const FString& Line : Total.SupplierLines)
		{
			Row.Details.Add(TEXT("Supplier ") + Line);
		}
		for (const FString& Line : Total.ConsumerLines)
		{
			Row.Details.Add(TEXT("Consumer ") + Line);
		}
		Row.Details.Add(TEXT("Counts train stations only: what reaches a factory by belt or pipe alone isn't seen."));
	}
	ItemRows.Sort([](const FItemRow& A, const FItemRow& B)
	{
		return A.Covered != B.Covered ? A.Covered < B.Covered : A.Shortfall != B.Shortfall ? A.Shortfall > B.Shortfall : A.Row.Title < B.Row.Title;
	});
	for (FItemRow& Entry : ItemRows)
	{
		View.Items.Add(MoveTemp(Entry.Row));
	}

	auto Tile = [&View](const TCHAR* Label, int32 Value, uint8 Severity)
	{
		FSTMonitorRow& Row = View.Tiles.AddDefaulted_GetRef();
		Row.Title = Label;
		Row.Verdict = FString::FromInt(Value);
		Row.Severity = Severity;
	};
	Tile(TEXT("managed trains"), Managed, 0);
	Tile(TEXT("on their loop"), Looping, 0);
	Tile(TEXT("switching patterns"), Switching, 0);
	Tile(TEXT("without a loop"), Idle, Idle > 0 ? 1 : 0);
	int32 AtDepots = 0;
	for (const FSTTrainState& State : mTrains)
	{
		AtDepots += State.bManaged && State.bDepot ? 1 : 0;
	}
	Tile(TEXT("at depot signals"), AtDepots, 0);
	Tile(TEXT("consumers"), mConsumers.Num(), 0);
	Tile(TEXT("unserved consumers"), Unserved, Unserved > 0 ? 2 : 0);

	// Health cards for the overview.
	auto Card = [&View](const FString& Label, const FString& Value, const FString& Meaning, uint8 Severity)
	{
		FSTMonitorRow& Row = View.Health.AddDefaulted_GetRef();
		Row.Title = Label;
		Row.Verdict = Value;
		Row.Advice = Meaning;
		Row.Severity = Severity;
	};
	const double Fed = AllUsed > 0.0 ? AllGiven / AllUsed : 1.0;
	Card(TEXT("of what consumers use can be supplied"), FString::Printf(TEXT("%.0f %%"), 100.0 * Fed),
		AllUsed > 0.0 ? FString::Printf(TEXT("suppliers make enough for %.0f %% of the machines at Demand stations"), 100.0 * Fed) : FString(TEXT("no consumer uses anything yet")),
		Fed < ItemStarvedShare ? 2 : Fed < ItemShortShare ? 1 : 0);
	Card(TEXT("items short"), FString::FromInt(ItemsShort),
		ItemsShort > 0 ? FString::Printf(TEXT("biggest: %s"), *View.Items[0].Title) : FString(TEXT("every used item is made enough")), ItemsShort > 0 ? 1 : 0);
	const int32 Needed = FMath::RoundToInt(TrainsNeeded);
	Card(TEXT("trains to run everything at full rate"), FString::FromInt(Needed),
		Managed + 1 < Needed ? FString::Printf(TEXT("%d managed: about %d more would carry it all"), Managed, Needed - Managed)
			: FString::Printf(TEXT("%d managed: enough"), Managed), Managed + 1 < Needed ? 1 : 0);
	Card(TEXT("items with unused output"), FString::FromInt(ItemsUnused), ItemsUnused > 0 ? FString(TEXT("could feed new factories")) : FString(TEXT("everything made is used")), 0);
	Card(TEXT("rates not known"), FString::FromInt(RatesUnknown),
		RatesUnknown > 0 ? FString(TEXT("being scanned, or set those stations up from their factories")) : FString(TEXT("every station's rate is known")), RatesUnknown > 0 ? 1 : 0);

	View.Summary.Add(FString::Printf(TEXT("%d managed trains: %d on their loop, %d switching patterns, %d without a loop"), Managed, Looping, Switching, Idle));
	View.Summary.Add(FString::Printf(TEXT("%d consumers (%d unserved), %d supplier items"), mConsumers.Num(), Unserved, mSuppliers.Num()));
	View.Summary.Add(FString::Printf(TEXT("Network: %.0f %% of use can be supplied, %d items short, %d trains for full rate (%d managed), %d items with unused output, %d rates not known"),
		100.0 * Fed, ItemsShort, Needed, Managed, ItemsUnused, RatesUnknown));
	return View;
}

TArray<FString> ASTSubsystem::DescribeMonitor() const
{
	const FSTMonitorView View = MakeMonitorView();
	TArray<FString> Lines = View.Summary;
	for (const FSTMonitorRow& Row : View.Consumers)
	{
		Lines.Add(FString::Printf(TEXT("Consumer %s: %s, %s car loads/min, round trip %s, share %s, %s trains"), *Row.Title, *Row.Verdict, *Row.Columns[0], *Row.Columns[1],
			*Row.Columns[2], *Row.Columns[3]));
		for (const FString& Detail : Row.Details)
		{
			Lines.Add(TEXT("  ") + Detail);
		}
	}
	for (const FSTMonitorRow& Row : View.Items)
	{
		Lines.Add(FString::Printf(TEXT("Item %s: %s, made %s, used %s, used per made %s, balance %s, consumers short %s"), *Row.Title, *Row.Verdict, *Row.Columns[0],
			*Row.Columns[1], *Row.Columns[2], *Row.Columns[3], *Row.Columns[4]));
	}
	for (const FSTMonitorRow& Row : View.Trains)
	{
		if (Row.Severity > 0)
		{
			Lines.Add(FString::Printf(TEXT("Train %s: %s"), *Row.Title, Row.Details.Num() > 0 ? *Row.Details[0] : *Row.Verdict));
		}
	}
	return Lines;
}

TArray<FString> ASTSubsystem::DescribeJobs() const
{
	TArray<FString> Lines;
	for (const FSTTrainState& State : mTrains)
	{
		if (State.bManaged && IsValid(State.Train))
		{
			Lines.Add(FString::Printf(TEXT("%s: %s%s"), *STLayout::Name(State.Train), *DescribeWork(State),
				State.bHasJob ? *FString::Printf(TEXT(" [%s]"), *State.Job.Summary) : TEXT("")));
		}
	}
	if (Lines.Num() == 0)
	{
		Lines.Add(TEXT("No managed trains."));
	}
	return Lines;
}

TArray<FString> ASTSubsystem::DescribeFit(const AFGTrain* Train) const
{
	TArray<FString> Lines;
	if (!IsValid(Train))
	{
		Lines.Add(TEXT("No train."));
		return Lines;
	}
	Lines.Add(FString::Printf(TEXT("%s, cars %s"), *STLayout::Name(Train), *STLayout::GetLayoutKey(Train)));
	for (const FSTConsumer& Consumer : mConsumers)
	{
		TArray<AFGFreightWagon*> Cars;
		FString Why;
		const bool bFits = FitsConsumer(Train, Consumer, Cars, Why);
		Lines.Add(FString::Printf(TEXT("%s: %s"), *STLayout::Name(Consumer.Station.Get()), bFits ? TEXT("fits") : *FString::Printf(TEXT("doesn't fit (%s)"), *Why)));
	}
	if (mConsumers.Num() == 0)
	{
		Lines.Add(TEXT("No consumers yet: give a station's unloading platforms the Demand role."));
	}
	return Lines;
}

TArray<FString> ASTSubsystem::DescribePatterns() const
{
	TArray<FString> Lines;
	for (const FSTConsumer& Consumer : mConsumers)
	{
		TArray<FString> Pattern;
		for (const FSTLoopSlot& Slot : Consumer.Slots)
		{
			TArray<FString> Names;
			for (const TWeakObjectPtr<UClass>& Item : Slot.Items)
			{
				Names.Add(STNames::Item(Item.Get()));
			}
			Pattern.Add(FString::Printf(TEXT("P%d %s"), Slot.Index + 1, *FString::Join(Names, TEXT(" + "))));
		}
		TArray<FString> Trains;
		for (const TWeakObjectPtr<AFGTrain>& Train : Consumer.Trains)
		{
			Trains.Add(STLayout::Name(Train.Get()));
		}
		Lines.Add(FString::Printf(TEXT("%s [%s]: %d of %d trains%s"), *STLayout::Name(Consumer.Station.Get()), *FString::Join(Pattern, TEXT(" | ")), Consumer.Trains.Num(),
			Consumer.Target, Trains.Num() > 0 ? *FString::Printf(TEXT(": %s"), *FString::Join(Trains, TEXT(", "))) : TEXT("")));
	}
	if (Lines.Num() == 0)
	{
		Lines.Add(TEXT("No consumers yet: give a station's unloading platforms the Demand role."));
	}
	return Lines;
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
		// Given this station's loop but not running it yet: switching patterns, it delivers its leftover cargo first.
		const bool bLoopHere = State.bHasJob && Job.Kind == ESTJobKind::Loop && Job.AnchorStation.Get() == Station;
		if (State.bManaged && IsValid(State.Train) && State.LoopConsumer.Get() == Station && !bLoopHere)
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

TArray<FSTSourceView> ASTSubsystem::FindLoopsTaking(const AFGTrainStationIdentifier* Station, const TArray<UClass*>* Items) const
{
	TArray<FSTSourceView> Loops;
	for (const FSTConsumer& Each : mConsumers)
	{
		// One row per item: the consumer's slots taking the same item here together.
		TMap<UClass*, int32> Rows;
		for (const FSTLoopSource& Source : Each.Sources)
		{
			UClass* Item = Source.Item.Get();
			if (!mSuppliers.IsValidIndex(Source.Supplier) || mSuppliers[Source.Supplier].Station.Get() != Station || !Item || (Items && !Items->Contains(Item)))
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
			Loop.Station = STLayout::Name(Each.Station.Get());
			Loop.Item = Item;
			Loop.Seconds = EstimateTravelSeconds(Station, Each.Station.Get(), Each.bPushPullOnly);
			Loop.Taken = static_cast<float>(Source.Taken);
			Loop.Trains = Each.Trains.Num();
			Loop.AtDepot = Each.AtDepot;
			// What the consumer uses of the item over all its slots.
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

void ASTSubsystem::FillTrainLayout(const FSTTrainState* State, FSTTrainView& View) const
{
	if (!State || !State->bManaged)
	{
		View.State = 0;
		return;
	}
	View.State = State->bHeld ? 3 : State->bDepot ? 5 : !State->bHasJob ? 4 : (State->bConsumerWait && State->bConsumerStanding) || State->bLineWait ? 6
		: State->Job.Kind == ESTJobKind::Loop ? 1 : 2;
	const FSTConsumer* Consumer = FindConsumer(State->LoopConsumer.Get());
	if (Consumer)
	{
		View.Consumer = STLayout::Name(Consumer->Station.Get());
		View.PatternTrains = Consumer->Trains.Num();
		View.PatternTarget = Consumer->Target;
		View.PatternAtDepot = Consumer->AtDepot;
		View.Rate = static_cast<float>(Consumer->Rate);
		View.RoundTrip = static_cast<float>(Consumer->RoundTrip);
		View.Use = static_cast<float>(Consumer->Use);
	}
	AFGTrain* Train = State->Train;
	const bool bDocked = IsValid(Train) && Train->IsDocked();
	const FSTJob& Job = State->Job;
	const FSTJobLeg* Here = State->bHasJob && Job.Legs.IsValidIndex(Job.Leg) ? &Job.Legs[Job.Leg] : nullptr;
	// The cars of its pattern in train order: the item each delivers on its loop (or carries).
	for (AFGFreightWagon* Car : GetCars(Train))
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
			for (const TPair<UClass*, int32>& Held : GetCarCargo(Car))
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
