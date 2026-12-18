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
		Settings.Priority = Config->Priority;
	}
	return Settings;
}

void ASTSubsystem::ApplyPlatformSettings(AFGBuildableTrainPlatformCargo* Platform, const FSTPlatformSettings& Settings, const FString& Cause)
{
	SetPlatformConfig(Platform, Settings.Role, Settings.Items, Cause);
	SetPlatformPriority(Platform, Settings.Priority, Cause);
}

FSTServiceView ASTSubsystem::MakeServiceView(const FSTService& Service, double TotalNeed) const
{
	FSTServiceView View;
	View.Name = Service.GetName();
	// From where its trains stand between rounds, round its other stations.
	View.Route.Add(STLayout::Name(Service.GetAnchor()));
	for (const TWeakObjectPtr<AFGTrainStationIdentifier>& Stop : Service.Round)
	{
		View.Route.Add(STLayout::Name(Stop.Get()));
	}
	// A car per position (a shared car once), in platform order.
	TArray<const FSTServiceSlot*> Cars;
	for (const FSTServiceSlot& Slot : Service.Slots)
	{
		if (!Cars.ContainsByPredicate([&Slot](const FSTServiceSlot* Each) { return Each->Index == Slot.Index; }))
		{
			Cars.Add(&Slot);
		}
	}
	Cars.StableSort([](const FSTServiceSlot& A, const FSTServiceSlot& B) { return A.Index < B.Index; });
	for (const FSTServiceSlot* Slot : Cars)
	{
		View.Cars.Add(Slot->Cargo.GetFirst());
	}
	View.Trains = Service.Trains.Num();
	View.Target = Service.Target;
	View.AtDepot = Service.AtDepot;
	View.Priority = Service.Priority;
	View.PriorityNote = Service.DescribeRaise();
	View.Rate = static_cast<float>(Service.Rate);
	View.RoundTrip = static_cast<float>(Service.RoundTrip);
	View.Share = TotalNeed > 0.0 && (Service.Trains.Num() > 0 || Service.Target > 0) ? static_cast<float>(Service.Need / TotalNeed) : -1.f;
	View.Use = static_cast<float>(Service.Use);
	View.Problem = Service.Problem;
	View.bIdle = Service.RunLevel <= 0.0 && Service.Sources.Num() > 0 && Service.Trains.Num() == 0;
	View.RunNote = Service.RunWhy.IsEmpty() || Service.RunLevel <= 0.0 ? FString() : FString::Printf(TEXT("Runs at %.0f %%: %s."), 100.0 * Service.RunLevel, *Service.RunWhy);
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
	View.Priority = Config->Priority;
	View.EditedBy = Config->EditedBy;
	const UFGInventoryComponent* Inventory = Platform ? Platform->GetInventory() : nullptr;
	const AFGTrainStationIdentifier* Identifier = STLayout::GetIdentifier(Station);
	const FSTDemand* Demand = FindDemand(Identifier);
	const FSTServiceSlot* Slot = Demand ? Demand->Slots.FindByPredicate([Platform](const FSTServiceSlot& Each) { return Each.Platform.Get() == Platform; }) : nullptr;
	View.PriorityNote = Slot ? Slot->DescribeRaise() : FString();
	// Its cargo's supplier here (Supply).
	const FSTCargo Cargo = FSTCargo::Of(Config->Items);
	const FSTSupplier* Supplier = Config->Role != ESTRole::Supply ? nullptr : mSuppliers.FindByPredicate([&](const FSTSupplier& Each)
	{
		return Each.Station.Get() == Identifier && Each.Cargo == Cargo;
	});
	if (Cargo.IsGroup())
	{
		View.ItemLines.Add(FString::Printf(TEXT("%s: a car of it loads only at Supply platforms set to exactly these %d items, and unloads only at Demand platforms set to them"),
			*STNames::Cargo(Cargo), Cargo.Items.Num()));
	}
	for (const FSTItemRule& Rule : Config->Items)
	{
		if (!Rule.Item)
		{
			View.ItemLines.Add(TEXT("takes any cargo a train switching patterns has left"));
			continue;
		}
		const int32 Stock = Inventory ? Inventory->GetNumItems(Rule.Item) : 0;
		const int32 Capacity = STLayout::GetCapacity(Inventory, Rule.Item);
		const int32 ItemIndex = Cargo.Items.IndexOfByKey(Rule.Item.Get());
		FString Rate;
		if (Config->Role == ESTRole::Demand && Slot)
		{
			Rate = Slot->ItemRates.IsValidIndex(ItemIndex) && Slot->ItemRates[ItemIndex] > 0.0
				? FString::Printf(TEXT(", uses at most %s"), *STNames::Rate(Rule.Item, 1, Slot->ItemRates[ItemIndex])) : FString(TEXT(", rate not known"));
		}
		else if (Config->Role == ESTRole::Supply)
		{
			Rate = Supplier && Supplier->ItemMost.IsValidIndex(ItemIndex) && Supplier->ItemMost[ItemIndex] > 0.0
				? FString::Printf(TEXT(", makes at most %s"), *STNames::Rate(Rule.Item, 1, Supplier->ItemMost[ItemIndex])) : FString(TEXT(", rate not known"));
		}
		View.ItemLines.Add(FString::Printf(TEXT("%s / %s%s"), *STNames::Amount(Rule.Item, Stock), *STNames::Amount(Rule.Item, Capacity), *Rate));
	}
	if (Supplier && Supplier->Most >= 0.0)
	{
		const TSubclassOf<UFGItemDescriptor> First = Cargo.GetFirst();
		View.ItemLines.Add(FString::Printf(TEXT("%s: makes at most %s%s, services take %s"), *STNames::Cargo(Cargo), *STNames::Rate(First, Cargo.Items.Num(), Supplier->Most),
			*STNames::Now(Supplier->Running), *STNames::Rate(First, Cargo.Items.Num(), Supplier->Taken)));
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
	// The service bringing a Demand platform its items: its station's.
	const FSTService* Bringing = nullptr;
	if (Config->Role == ESTRole::Demand)
	{
		View.Links = FindSuppliersOf(Identifier, Platform);
		const FSTService* Own = FindPullService(Identifier);
		Bringing = Own && Own->Slots.ContainsByPredicate([Platform](const FSTServiceSlot& Each) { return Each.Platform.Get() == Platform; }) ? Own : nullptr;
		View.Services = Bringing ? Bringing->Trains.Num() : 0;
	}
	else if (Config->Role == ESTRole::Supply)
	{
		View.Links = FindServicesTaking(Identifier, &Cargo);
		TSet<FString> Consumers;
		for (const FSTSourceView& Link : View.Links)
		{
			Consumers.Add(Link.Station);
		}
		View.Services = Consumers.Num();
	}
	if (Config->Role == ESTRole::Demand)
	{
		if (!Bringing)
		{
			View.Lines.Add(TEXT("No service brings its items yet: the service plan is worked out every few seconds."));
		}
		else
		{
			View.Lines.Add(FString::Printf(TEXT("Its station's service%s: %d trains (target %d)"),
				Bringing->Pulls.Num() > 1 ? *FString::Printf(TEXT(" (merged: %s)"), *Bringing->GetName()) : TEXT(""), Bringing->Trains.Num(), Bringing->Target));
			if (!Bringing->Problem.IsEmpty())
			{
				View.Lines.Add(Bringing->Problem);
			}
			else if (!Bringing->RunWhy.IsEmpty())
			{
				View.Lines.Add(FString::Printf(TEXT("Runs at %.0f %%: %s"), 100.0 * Bringing->RunLevel, *Bringing->RunWhy));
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
			const FSTService* Service = State->Job.Kind == ESTJobKind::Loop ? FindService(State->Job.Loop) : nullptr;
			if (Service && Service->Missing.Num() > 0)
			{
				const FString Items = FString::Join(Service->Missing, TEXT(", "));
				View.Lines.Add(FString::Printf(TEXT("Brings no %s: no station on its rail network supplies it. Set one up (Supply %s) and its service picks it up there."), *Items, *Items));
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
	const FSTService* Service = FindPullService(Station);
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
			Chip.Priority = Config->Priority;
			for (const TWeakObjectPtr<UClass>& Item : FSTCargo::Of(Config->Items).Items)
			{
				Chip.Items.Add(Item.Get());
			}
		}
		const FSTServiceSlot* Slot = Demand ? Demand->Slots.FindByPredicate([Cargo](const FSTServiceSlot& Each) { return Each.Platform.Get() == Cargo; }) : nullptr;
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
	if (Service)
	{
		View.Services.Add_GetRef(MakeServiceView(*Service, TotalNeed)).bOwn = true;
	}
	View.Suppliers = FindSuppliersOf(Station, nullptr);
	// The other services loading here, most taken first.
	TArray<FSTServiceView> Cards;
	for (const FSTService& Each : mServices)
	{
		TArray<FString> Items;
		float Taken = 0.f;
		for (const FSTServiceSource& Source : Each.Sources)
		{
			if (mSuppliers.IsValidIndex(Source.Supplier) && mSuppliers[Source.Supplier].Station.Get() == Station)
			{
				Items.AddUnique(STNames::Cargo(Source.Cargo));
				Taken += static_cast<float>(Source.Taken);
			}
		}
		if (&Each != Service && Items.Num() > 0)
		{
			FSTServiceView& Card = Cards.Add_GetRef(MakeServiceView(Each, TotalNeed));
			Card.Items = MoveTemp(Items);
			Card.Taken = Taken;
		}
	}
	Cards.Sort([](const FSTServiceView& A, const FSTServiceView& B) { return A.Taken > B.Taken; });
	View.Services.Append(MoveTemp(Cards));
	View.Arrivals = FindArrivals(Station, nullptr);
	// One row per cargo (a supplier is one station's cargo).
	for (const FSTSupplier& Supplier : mSuppliers)
	{
		if (Supplier.Station.Get() != Station)
		{
			continue;
		}
		FSTSourceView& Each = View.Supplies.AddDefaulted_GetRef();
		Each.Station = STLayout::Name(Station);
		Each.Item = Supplier.Cargo.GetFirst();
		Each.ItemCount = Supplier.Cargo.Items.Num();
		Each.Rate = Supplier.Most < 0.0 ? -1.f : static_cast<float>(Supplier.Most);
		Each.Running = static_cast<float>(Supplier.Running);
		Each.Taken = static_cast<float>(Supplier.Taken);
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

float ASTSubsystem::SecondsToLeg(const FSTTrainState& State, int32 Leg, FString& OutAfter, TArray<FSTStopView>* OutStops) const
{
	OutAfter.Reset();
	const FSTJob& Job = State.Job;
	if (!State.bHasJob || !Job.Legs.IsValidIndex(Job.Leg) || !Job.Legs.IsValidIndex(Leg) || !IsValid(State.Train))
	{
		return -1.f;
	}
	const int32 Count = Job.Legs.Num();
	// Its stops in order, the current one first; Arrive fills in the time to the stop Step steps on.
	if (OutStops)
	{
		for (int32 Step = 0; Step < Count; ++Step)
		{
			const AFGTrainStationIdentifier* Station = Job.Legs[(Job.Leg + Step) % Count].Station.Get();
			const AFGBuildableRailroadStation* Building = Station ? Station->GetStation() : nullptr;
			FSTStopView& Stop = OutStops->AddDefaulted_GetRef();
			Stop.Station = STLayout::Name(Station);
			Stop.Where = Building ? Building->GetActorLocation() : FVector::ZeroVector;
			if ((Job.Leg + Step) % Count == Leg)
			{
				break;
			}
		}
	}
	auto Arrive = [OutStops](int32 Step, float Seconds)
	{
		if (OutStops && OutStops->IsValidIndex(Step))
		{
			(*OutStops)[Step].Seconds = Seconds;
		}
	};
	if (Leg == Job.Leg)
	{
		const float Seconds = SecondsToStop(State);
		Arrive(0, Seconds);
		return Seconds;
	}
	const AFGTrainStationIdentifier* First = Job.Legs[Job.Leg].Station.Get();
	OutAfter = STLayout::Name(First);
	const bool bDockedAtFirst = State.Train->IsDocked() && State.DockedStation.Get() == First;
	// At a depot, held, or at its service's consumer, where it may wait for its suppliers' stock: no known time.
	if (State.bDepot || State.bHeld || (Job.Kind == ESTJobKind::Loop && Job.Leg == Count - 1))
	{
		Arrive(0, bDockedAtFirst ? 0.f : (State.bDepot || State.bHeld ? -1.f : SecondsToStop(State)));
		return -1.f;
	}
	const bool bPushPull = IsPushPull(State.Train);
	// Out of its current stop: what is left of its stay there, or its way there and the whole stay.
	float Seconds = 0.f;
	if (bDockedAtFirst)
	{
		Arrive(0, 0.f);
		Seconds = FMath::Max(0.f, EstimateStaySeconds(First) - static_cast<float>(Now() - State.DockedAt));
	}
	else
	{
		const float ToFirst = SecondsToStop(State);
		if (ToFirst < 0.f)
		{
			return -1.f;
		}
		Arrive(0, ToFirst);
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
		Arrive(Step, Seconds);
		if (To == Leg)
		{
			return Seconds;
		}
		// Its service's anchor on the way: it may stand there between rounds.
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
	// Where the train is and how fast it goes, for the map.
	auto Locate = [](FSTArrivalView& Arrival, const AFGTrain* Train)
	{
		const AFGRailroadVehicle* Front = Train->GetFirstVehicle();
		Arrival.Where = Front ? Front->GetActorLocation() : Train->GetActorLocation();
		Arrival.Speed = STLayout::GetTrainSpeed(Train) * 0.036f;
	};
	for (const FSTTrainState& State : mTrains)
	{
		const FSTJob& Job = State.Job;
		// Given a service through this station but not running it yet: switching patterns, it delivers leftovers first.
		const bool bOnItsService = State.bHasJob && Job.Kind == ESTJobKind::Loop && Job.Loop == State.Loop;
		if (State.bManaged && IsValid(State.Train) && State.Loop.Contains(Station) && !bOnItsService)
		{
			FSTArrivalView& Arrival = Arrivals.AddDefaulted_GetRef();
			Arrival.Train = STLayout::Name(State.Train);
			Locate(Arrival, State.Train);
			Arrival.Seconds = -1.f;
			Arrival.After = State.bHasJob && Job.Legs.Num() > 0 ? STLayout::Name(Job.Legs.Last().Station.Get()) : FString();
			Arrival.Doing = State.bHasJob ? TEXT("switching to this station's service: delivers its leftover cargo first") : TEXT("starts this station's service");
			StepsAway.Add(MAX_int32);
			continue;
		}
		if (!State.bManaged || !State.bHasJob || !IsValid(State.Train) || !Job.Legs.IsValidIndex(Job.Leg))
		{
			continue;
		}
		// Its next visit here: a service comes round again, other jobs end with their last leg.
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
			Locate(Arrival, State.Train);
			Arrival.Seconds = SecondsToLeg(State, Index, Arrival.After, &Arrival.Stops);
			Arrival.Doing = Unloads.Num() > 0 && Loads.Num() > 0 ? FString::Printf(TEXT("unloads %s, loads %s"), *Names(Unloads), *Names(Loads))
				: Unloads.Num() > 0 ? TEXT("unloads ") + Names(Unloads) : TEXT("loads ") + Names(Loads);
			StepsAway.Add(Step);
			break;
		}
	}
	// Where this station is, for the map.
	const AFGBuildableRailroadStation* Building = Station->GetStation();
	for (FSTArrivalView& Arrival : Arrivals)
	{
		Arrival.Here = Building ? Building->GetActorLocation() : FVector::ZeroVector;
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

TArray<FSTSourceView> ASTSubsystem::FindServicesTaking(const AFGTrainStationIdentifier* Station, const FSTCargo* Cargo) const
{
	TArray<FSTSourceView> Services;
	for (const FSTService& Each : mServices)
	{
		// One row per cargo: the service's slots taking the same cargo here together.
		TMap<FSTCargo, int32> Rows;
		for (const FSTServiceSource& Source : Each.Sources)
		{
			const FSTSupplier* Supplier = mSuppliers.IsValidIndex(Source.Supplier) ? &mSuppliers[Source.Supplier] : nullptr;
			if (!Supplier || Supplier->Station.Get() != Station || !Source.Cargo.IsSet() || (Cargo && *Cargo != Source.Cargo))
			{
				continue;
			}
			if (const int32* Row = Rows.Find(Source.Cargo))
			{
				Services[*Row].Taken += static_cast<float>(Source.Taken);
				continue;
			}
			Rows.Add(Source.Cargo, Services.Num());
			FSTSourceView& Service = Services.AddDefaulted_GetRef();
			Service.Station = Each.GetName();
			Service.Item = Source.Cargo.GetFirst();
			Service.ItemCount = Source.Cargo.Items.Num();
			Service.Seconds = EstimateTravelSeconds(Station, Each.GetAnchor(), Each.bPushPullOnly);
			Service.Taken = static_cast<float>(Source.Taken);
			Service.Trains = Each.Trains.Num();
			Service.AtDepot = Each.AtDepot;
			// What the service carries of the cargo over all its slots.
			for (const FSTServiceSlot& Slot : Each.Slots)
			{
				if (Slot.Cargo == Source.Cargo && Slot.Rate > 0.0)
				{
					Service.Rate = FMath::Max(Service.Rate, 0.f) + static_cast<float>(Slot.Rate);
				}
			}
		}
	}
	Services.Sort([](const FSTSourceView& A, const FSTSourceView& B) { return A.Taken > B.Taken; });
	return Services;
}

TArray<FSTSourceView> ASTSubsystem::FindSuppliersOf(const AFGTrainStationIdentifier* Station, const AFGBuildableTrainPlatformCargo* Platform) const
{
	TArray<FSTSourceView> Rows;
	// One row per supplier (a supplier is one cargo): the slots taking it from there together.
	TMap<int32, int32> RowOf;
	for (const FSTFlow& Flow : mFlows)
	{
		const FSTDemand& Demand = mDemands[Flow.Demand];
		if (Demand.Station.Get() != Station || (Platform && Demand.Slots[Flow.Slot].Platform.Get() != Platform) || !mSuppliers.IsValidIndex(Flow.Supplier))
		{
			continue;
		}
		const int32 Key = Flow.Supplier;
		if (const int32* Row = RowOf.Find(Key))
		{
			Rows[*Row].Taken += static_cast<float>(Flow.Taken);
			continue;
		}
		RowOf.Add(Key, Rows.Num());
		const FSTSupplier& Supplier = mSuppliers[Flow.Supplier];
		FSTSourceView& Each = Rows.AddDefaulted_GetRef();
		Each.Station = STLayout::Name(Supplier.Station.Get());
		Each.Item = Flow.Cargo.GetFirst();
		Each.ItemCount = Flow.Cargo.Items.Num();
		Each.Seconds = EstimateTravelSeconds(Supplier.Station.Get(), Station, Flow.bPushPull);
		Each.Rate = static_cast<float>(Supplier.Most);
		Each.Running = static_cast<float>(Supplier.Running);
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
	if (const FSTService* Service = FindService(State->Loop))
	{
		View.Consumer = Service->GetName();
		View.PatternTrains = Service->Trains.Num();
		View.PatternTarget = Service->Target;
		View.PatternAtDepot = Service->AtDepot;
		View.Rate = static_cast<float>(Service->Rate);
		View.RoundTrip = static_cast<float>(Service->RoundTrip);
		View.Use = static_cast<float>(Service->Use);
	}
	AFGTrain* Train = State->Train;
	const bool bDocked = IsValid(Train) && Train->IsDocked();
	const FSTJob& Job = State->Job;
	const FSTJobLeg* Here = State->bHasJob && Job.Legs.IsValidIndex(Job.Leg) ? &Job.Legs[Job.Leg] : nullptr;
	// Every vehicle in train order: a locomotive, or a car with the item it carries on its service (or holds) and the
	// stops where it loads and unloads.
	int32 CarNumber = 0;
	for (AFGRailroadVehicle* Vehicle : STLayout::GetVehicles(Train))
	{
		FSTCarView& Each = View.Cars.AddDefaulted_GetRef();
		AFGFreightWagon* Car = Cast<AFGFreightWagon>(Vehicle);
		if (!Car)
		{
			Each.bLocomotive = true;
			continue;
		}
		Each.Number = ++CarNumber;
		// Its cargo: the items its works move.
		TArray<FSTItemRule> Moves;
		TArray<FString> Loads;
		TArray<FString> Unloads;
		for (int32 Leg = 0; State->bHasJob && Leg < Job.Legs.Num(); ++Leg)
		{
			for (const FSTCarWork& Work : Job.Legs[Leg].Work)
			{
				if (Work.Car == Car)
				{
					Moves.AddDefaulted_GetRef().Item = Work.Item;
					(Work.bLoad ? Loads : Unloads).AddUnique(FString::FromInt(Leg + 1));
				}
			}
		}
		const FSTCargo Carried = FSTCargo::Of(Moves);
		UClass* Item = Carried.GetFirst();
		Each.ItemCount = FMath::Max(1, Carried.Items.Num());
		TArray<FString> Parts;
		if (Loads.Num() > 0)
		{
			Parts.Add(TEXT("Loads at ") + FString::Join(Loads, TEXT(", ")));
		}
		if (Unloads.Num() > 0)
		{
			Parts.Add((Parts.Num() > 0 ? TEXT("unloads at ") : TEXT("Unloads at ")) + FString::Join(Unloads, TEXT(", ")));
		}
		Each.Work = FString::Join(Parts, TEXT(" · "));
		if (!Item)
		{
			for (const TPair<UClass*, int32>& Held : STLayout::GetCarCargo(Car))
			{
				Item = Held.Key;
			}
		}
		Each.bFluid = STLayout::GetCargoType(Car) == EFreightCargoType::FCT_Liquid;
		if (!Item)
		{
			continue;
		}
		// A sushi car counts in slots: what it holds and holds at most, by its items' stacks.
		Each.Item = Item;
		Each.Amount = Carried.IsGroup() ? FMath::RoundToInt(STLayout::GetCarFill(Car) * STLayout::GetWagonSlots(Car)) : CountInCar(Car, Item);
		Each.Capacity = Carried.IsGroup() ? STLayout::GetWagonSlots(Car) : static_cast<int32>(STLayout::GetCarCapacity(Car, Item));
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
