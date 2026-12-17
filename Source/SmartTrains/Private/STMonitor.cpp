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
	// Monitor: an item whose suppliers make less than this share of what is used is short; below the second share it
	// needs a look; above the third its output is mostly unused.
	constexpr double ItemShortShare = 0.99;
	constexpr double ItemStarvedShare = 0.75;
	constexpr double ItemSurplusShare = 1.25;
	// Monitor sort value of a cell with no number.
	constexpr float NoValue = -FLT_MAX;

	// The item's inventory unit per minute (litres for fluids) of a rate in car loads per minute.
	double FromCarLoads(UClass* Item, double CarLoads)
	{
		return Item ? CarLoads * STLayout::GetCarCapacity(nullptr, Item) : 0.0;
	}

	// The same for a cargo whose items are mixed as Mix (car loads per item of Cargo; alike when none is above 0): its
	// items together.
	double FromCarLoads(const FSTCargo& Cargo, double CarLoads, const TArray<double>& Mix)
	{
		double Sum = 0.0;
		double Weights = 0.0;
		for (int32 Item = 0; Item < Cargo.Items.Num(); ++Item)
		{
			Weights += Mix.IsValidIndex(Item) ? FMath::Max(0.0, Mix[Item]) : 0.0;
		}
		for (int32 Item = 0; Item < Cargo.Items.Num(); ++Item)
		{
			const double Weight = Weights > 0.0 ? (Mix.IsValidIndex(Item) ? FMath::Max(0.0, Mix[Item]) : 0.0) / Weights : 1.0 / Cargo.Items.Num();
			Sum += FromCarLoads(Cargo.Items[Item].Get(), CarLoads * Weight);
		}
		return Sum;
	}

	// Adds Rates (per item of a cargo) to Mix.
	void AddMix(TArray<double>& Mix, const TArray<double>& Rates)
	{
		Mix.SetNumZeroed(FMath::Max(Mix.Num(), Rates.Num()));
		for (int32 Item = 0; Item < Rates.Num(); ++Item)
		{
			Mix[Item] += FMath::Max(0.0, Rates[Item]);
		}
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
		const FSTService* Service = FindService(State.Loop);
		return FString::Printf(TEXT("%s: %s uses %.0f %% of its machines now"), State.Phase == ESTTrainPhase::Parked ? TEXT("waiting full at a depot signal")
			: mDepotTrips.Contains(State.Train) ? TEXT("on its way to a depot signal, full")
			: TEXT("spare, filling up before it parks"),
			Service ? *Service->GetName() : TEXT("its consumer"), Service ? 100.0 * Service->Use : 0.0);
	}
	if (!State.bHasJob)
	{
		return FString::Printf(TEXT("no service: %s"), State.IdleReason.IsEmpty() ? TEXT("not planned yet") : *State.IdleReason);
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
		return FString::Printf(TEXT("service for %s (round %d, stop %d of %d%s)"), *Job.Loop.GetName(), Job.Rounds + 1, Job.Leg + 1, Job.Legs.Num(), *Where);
	}
}

FSTMonitorView ASTSubsystem::MakeMonitorView() const
{
	FSTMonitorView View;
	int32 Managed = 0;
	int32 OnService = 0;
	int32 Switching = 0;
	int32 Idle = 0;
	for (const FSTTrainState& State : mTrains)
	{
		if (!State.bManaged || !IsValid(State.Train))
		{
			continue;
		}
		++Managed;
		OnService += State.bHasJob && State.Job.Kind == ESTJobKind::Loop ? 1 : 0;
		Switching += State.bHasJob && State.Job.Kind != ESTJobKind::Loop ? 1 : 0;
		Idle += State.bHasJob ? 0 : 1;
		FSTMonitorRow& Row = View.Trains.AddDefaulted_GetRef();
		Row.Title = STLayout::Name(State.Train);
		Row.Verdict = State.bHeld ? TEXT("Held") : State.bConsumerWait && State.bConsumerStanding ? TEXT("Waiting between rounds") : State.bLineWait ? TEXT("Waiting for a free station") : State.bDepot ? (mDepotTrips.Contains(State.Train) ? TEXT("At a depot") : TEXT("Filling to park")) : !State.bHasJob ? TEXT("No service") : State.Job.Kind == ESTJobKind::Loop ? TEXT("On its service") : TEXT("Switching");
		Row.Severity = !State.bHasJob && !State.bHeld ? 1 : 0;
		Row.Columns.Add(State.Loop.IsEmpty() ? FString(TEXT("-")) : State.Loop.GetName());
		Row.Details.Add(DescribeWork(State));
	}
	View.Trains.Sort([](const FSTMonitorRow& A, const FSTMonitorRow& B) { return A.Severity != B.Severity ? A.Severity > B.Severity : A.Title < B.Title; });
	int32 Unserved = 0;
	const double TotalNeed = GetTotalNeed();
	// Share of a supplier's takings it can give: below 1 when services take more than it makes.
	auto GiveShare = [this](int32 Supplier)
	{
		const FSTSupplier* Each = mSuppliers.IsValidIndex(Supplier) ? &mSuppliers[Supplier] : nullptr;
		return Each && Each->Rate >= 0.0 && Each->Taken > Each->Rate ? Each->Rate / Each->Taken : 1.0;
	};
	// The whole network per cargo (Docs/Architecture.md, "Monitor"): what suppliers make, what consumers use at their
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
		// Car loads per item of the cargo, for its rate in items.
		TArray<double> Mix;
	};
	TMap<FSTCargo, FItemTotals> Totals;
	double AllUsed = 0.0;
	double AllGiven = 0.0;
	double TrainsNeeded = 0.0;
	int32 RatesUnknown = 0;
	// Each consumer: what its machines use at its run level against what its suppliers (pull and push) can give, per item
	// and in all (-1: it uses nothing known).
	TMap<const AFGTrainStationIdentifier*, double> GetsOf;
	for (int32 DemandIndex = 0; DemandIndex < mDemands.Num(); ++DemandIndex)
	{
		const FSTDemand& Demand = mDemands[DemandIndex];
		const FString Title = STLayout::Name(Demand.Station.Get());
		TMap<FSTCargo, TPair<double, double>> UseOf;
		for (const FSTServiceSlot& Slot : Demand.Slots)
		{
			UseOf.FindOrAdd(Slot.Cargo).Key += Slot.Rate * Demand.RunLevel;
			AddMix(Totals.FindOrAdd(Slot.Cargo).Mix, Slot.ItemRates);
		}
		for (const FSTFlow& Flow : mFlows)
		{
			if (Flow.Demand == DemandIndex)
			{
				UseOf.FindOrAdd(Flow.Cargo).Value += Flow.Taken * GiveShare(Flow.Supplier);
			}
		}
		double Wants = 0.0;
		double Gets = 0.0;
		const FStationRates* Rates = mStationRates.Find(Demand.Station);
		for (const TPair<FSTCargo, TPair<double, double>>& Each : UseOf)
		{
			Wants += Each.Value.Key;
			Gets += FMath::Min(Each.Value.Value, Each.Value.Key);
			FItemTotals& ItemTotal = Totals.FindOrAdd(Each.Key);
			ItemTotal.Used += Each.Value.Key;
			ItemTotal.Given += FMath::Min(Each.Value.Value, Each.Value.Key);
			++ItemTotal.Consumers;
			const bool bShort = Each.Value.Value < Each.Value.Key * ItemShortShare;
			ItemTotal.Short += bShort ? 1 : 0;
			ItemTotal.ConsumerLines.Add(Demand.RunLevel <= 0.0 ? FString::Printf(TEXT("%s: idle (its output isn't needed now)"), *Title)
				: FString::Printf(TEXT("%s: uses %s, can get %.0f %%"), *Title, *PerMinuteText(Each.Key.GetFirst(), FromCarLoads(Each.Key, Each.Value.Key, ItemTotal.Mix)),
					Each.Value.Key > 0.0 ? 100.0 * FMath::Min(Each.Value.Value / Each.Value.Key, 1.0) : 100.0));
			if (bShort && Rates)
			{
				for (const TPair<TWeakObjectPtr<UClass>, double>& Out : Rates->Out)
				{
					if (Out.Key.Get() && !Each.Key.Contains(Out.Key.Get()))
					{
						ItemTotal.Holds.AddUnique(STNames::Item(Out.Key.Get()));
					}
				}
			}
		}
		AllUsed += Wants;
		AllGiven += Gets;
		RatesUnknown += Demand.bRateKnown ? 0 : 1;
		GetsOf.Add(Demand.Station.Get(), Wants > 0.0 ? Gets / Wants : -1.0);
	}
	for (const FSTService& Service : mServices)
	{
		FSTMonitorRow& Row = View.Consumers.AddDefaulted_GetRef();
		Row.Title = Service.GetName();
		const bool bServed = Service.Trains.Num() > 0;
		// A relay whose output no service needs now: no trains is right.
		const bool bIdle = !bServed && Service.RunLevel <= 0.0 && Service.Sources.Num() > 0;
		Unserved += bServed || bIdle ? 0 : 1;
		const FString Raise = Service.DescribeRaise();
		Row.Verdict = FString(bServed ? TEXT("Served") : bIdle ? TEXT("Idle") : TEXT("Unserved"))
			+ (Service.Priority == ESTPriority::Medium && Raise.IsEmpty() ? FString()
				: FString::Printf(TEXT(" · %s priority%s"), STNames::Priority(Service.Priority), Raise.IsEmpty() ? TEXT("") : TEXT(" (raised)")))
			+ (Service.Cause.IsEmpty() ? FString() : TEXT(" · ") + Service.Cause);
		Row.Severity = bIdle ? 0 : bServed ? (Service.Problem.IsEmpty() ? 0 : 1) : 2;
		Row.Columns.Add(STNames::Loads(Service.Rate));
		Row.Columns.Add(FString::Printf(TEXT("%.1f min"), Service.RoundTrip / 60.0));
		const bool bCounted = bServed || Service.Target > 0;
		Row.Columns.Add(bCounted && TotalNeed > 0.0 && Service.Need > 0.0 ? FString::Printf(TEXT("%.0f%%"), 100.0 * Service.Need / TotalNeed) : FString(TEXT("-")));
		Row.Columns.Add(FString::Printf(TEXT("%d"), Service.Trains.Num()));
		TrainsNeeded += Service.Need > 0.0 ? FMath::Max(Service.Need, 1.0) : 0.0;
		// What its consumers can get of what they use: the one that gets least.
		double GetsShare = -1.0;
		for (const AFGTrainStationIdentifier* Consumer : Service.GetConsumers())
		{
			const double* Gets = GetsOf.Find(Consumer);
			GetsShare = Gets && *Gets >= 0.0 ? (GetsShare < 0.0 ? *Gets : FMath::Min(GetsShare, *Gets)) : GetsShare;
		}
		Row.Columns.Add(GetsShare >= 0.0 ? FString::Printf(TEXT("%.0f%%"), 100.0 * GetsShare) : FString(TEXT("-")));
		Row.Values = {static_cast<float>(Service.Rate), static_cast<float>(Service.RoundTrip / 60.0),
			bCounted && TotalNeed > 0.0 && Service.Need > 0.0 ? static_cast<float>(100.0 * Service.Need / TotalNeed) : NoValue,
			static_cast<float>(Service.Trains.Num()), GetsShare >= 0.0 ? static_cast<float>(GetsShare) : NoValue};
		Row.Details.Add(FString::Printf(TEXT("Pattern: %s"), *Service.DescribePattern()));
		TArray<FString> Route = {STLayout::Name(Service.GetAnchor())};
		for (const TWeakObjectPtr<AFGTrainStationIdentifier>& Stop : Service.Round)
		{
			Route.Add(STLayout::Name(Stop.Get()));
		}
		Row.Details.Add(FString::Printf(TEXT("Route: %s (its trains stand at %s between rounds)"), *FString::Join(Route, TEXT(" > ")), *Route[0]));
		if (!Raise.IsEmpty())
		{
			Row.Details.Add(Raise);
		}
		for (const FSTServiceSlot& Slot : Service.Slots)
		{
			Row.Pattern.Add(Slot.Cargo.GetFirst());
		}
		Row.Trains = Service.Trains.Num();
		Row.Target = Service.Target;
		Row.AtDepot = Service.AtDepot;
		Row.Use = static_cast<float>(Service.Use);
		if (Service.AtDepot > 0)
		{
			Row.Details.Add(FString::Printf(TEXT("%d of its trains wait at depot signals: its machines want %.0f %% of their input now"), Service.AtDepot, 100.0 * Service.Use));
		}
		TArray<FString> Sources;
		for (const FSTServiceSource& Source : Service.Sources)
		{
			// A merged service's flows say which consumer they go to.
			const FString To = Service.Pulls.Num() > 1 && Service.Slots.IsValidIndex(Source.Slot) ? TEXT(" to ") + STLayout::Name(Service.Slots[Source.Slot].Station.Get()) : FString();
			if (mSuppliers.IsValidIndex(Source.Supplier))
			{
				Sources.Add(FString::Printf(TEXT("%s from %s%s (%s car loads/min)"), *STNames::Cargo(Source.Cargo), *STLayout::Name(mSuppliers[Source.Supplier].Station.Get()), *To,
					*STNames::Loads(Source.Taken)));
			}
		}
		if (Sources.Num() > 0)
		{
			Row.Details.Add(FString::Printf(TEXT("Suppliers: %s"), *FString::Join(Sources, TEXT(", "))));
		}
		if (!Service.RunWhy.IsEmpty() && !bIdle)
		{
			Row.Details.Add(FString::Printf(TEXT("Runs at %.0f %%: %s"), 100.0 * Service.RunLevel, *Service.RunWhy));
		}
		if (!Service.Problem.IsEmpty())
		{
			Row.Details.Add(Service.Problem);
			Row.Advice = Service.Problem;
		}
	}
	View.Consumers.Sort([](const FSTMonitorRow& A, const FSTMonitorRow& B) { return A.Severity != B.Severity ? A.Severity > B.Severity : A.Title < B.Title; });
	for (const FSTSupplier& Supplier : mSuppliers)
	{
		UClass* Item = Supplier.Cargo.GetFirst();
		// Its rates in items: its items together.
		auto Items = [&Supplier](double CarLoads) { return FromCarLoads(Supplier.Cargo, CarLoads, Supplier.ItemMost); };
		FSTMonitorRow& Row = View.Suppliers.AddDefaulted_GetRef();
		Row.Title = STLayout::Name(Supplier.Station.Get());
		Row.Item = Item;
		const bool bKnown = Supplier.Rate >= 0.0;
		const bool bOver = bKnown && Supplier.Taken > Supplier.Rate * 1.01;
		// Its machines can make only part of its rate now (Docs/Architecture.md, "Supply now").
		const bool bShort = bKnown && Supplier.Running < 1.0;
		const double Ratio = bKnown && Supplier.Rate > 0.0 ? Supplier.Taken / Supplier.Rate : -1.0;
		if (!bKnown)
		{
			Row.Verdict = TEXT("Rate not known");
		}
		else if (bShort)
		{
			Row.Verdict = Supplier.Running <= 0.0 ? FString(TEXT("Stalled")) : FString::Printf(TEXT("Makes %.0f %% now"), 100.0 * Supplier.Running);
		}
		else
		{
			Row.Verdict = Supplier.Taken <= 0.0 ? TEXT("Not used") : bOver ? TEXT("Over its rate") : TEXT("Used");
		}
		Row.Severity = bOver || bShort ? 1 : 0;
		Row.Columns.Add(STNames::Cargo(Supplier.Cargo));
		Row.Columns.Add(bKnown ? PerMinuteText(Item, Items(Supplier.Most)) : FString(TEXT("not known")));
		Row.Columns.Add(PerMinuteText(Item, Items(Supplier.Taken)));
		Row.Columns.Add(RatioText(Ratio));
		Row.Values = {NoValue, bKnown ? static_cast<float>(Items(Supplier.Most)) : NoValue, static_cast<float>(Items(Supplier.Taken)),
			Ratio >= 0.0 ? static_cast<float>(Ratio) : NoValue};
		if (bShort)
		{
			Row.Details.Add(FString::Printf(TEXT("It can make %.0f %% of its rate now%s. Services count only that, so its consumers take the rest from other suppliers."),
				100.0 * Supplier.Running, Supplier.StopWhy.IsEmpty() ? TEXT("") : *(TEXT(": ") + Supplier.StopWhy)));
		}
		if (bOver)
		{
			Row.Details.Add(FString::Printf(TEXT("Services take %s, it makes %s: they share what it makes, so their consumers get less."),
				*PerMinuteText(Item, Items(Supplier.Taken)), *PerMinuteText(Item, Items(Supplier.Rate))));
		}
		if (!Supplier.ScoreWhy.IsEmpty())
		{
			Row.Details.Add(FString::Printf(TEXT("Score %.2f: %s"), Supplier.Score, *Supplier.ScoreWhy));
		}
		FItemTotals& ItemTotal = Totals.FindOrAdd(Supplier.Cargo);
		AddMix(ItemTotal.Mix, Supplier.ItemMost);
		++ItemTotal.Suppliers;
		ItemTotal.Unknown += bKnown ? 0 : 1;
		ItemTotal.Made += bKnown ? Supplier.Rate : 0.0;
		ItemTotal.SupplierLines.Add(FString::Printf(TEXT("%s: makes %s%s, services take %s"), *Row.Title,
			bKnown ? *PerMinuteText(Item, Items(Supplier.Most)) : TEXT("a rate not known yet"), *STNames::Now(Supplier.Running),
			*PerMinuteText(Item, Items(Supplier.Taken))));
		RatesUnknown += bKnown ? 0 : 1;
	}
	View.Suppliers.Sort([](const FSTMonitorRow& A, const FSTMonitorRow& B) { return A.Severity != B.Severity ? A.Severity > B.Severity : A.Title < B.Title; });

	// The network per cargo. Order: the smallest share of its use made first (no supplier at all leads), then the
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
	for (TPair<FSTCargo, FItemTotals>& Each : Totals)
	{
		UClass* Item = Each.Key.GetFirst();
		FItemTotals& Total = Each.Value;
		if (!Item)
		{
			continue;
		}
		FItemRow& Entry = ItemRows.AddDefaulted_GetRef();
		FSTMonitorRow& Row = Entry.Row;
		Row.Title = STNames::Cargo(Each.Key);
		Row.Item = Item;
		const double Made = FromCarLoads(Each.Key, Total.Made, Total.Mix);
		const double Used = FromCarLoads(Each.Key, Total.Used, Total.Mix);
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
			Row.Advice = Total.Consumers > 0 ? FString(TEXT("Its consumers are relays whose output no service needs now."))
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

	// Label for any count but one, which gets One when given ("1 consumer").
	auto Tile = [&View](const TCHAR* Label, int32 Value, uint8 Severity, const TCHAR* One = nullptr)
	{
		FSTMonitorRow& Row = View.Tiles.AddDefaulted_GetRef();
		Row.Title = Value == 1 && One ? One : Label;
		Row.Verdict = FString::FromInt(Value);
		Row.Severity = Severity;
	};
	Tile(TEXT("managed trains"), Managed, 0, TEXT("managed train"));
	Tile(TEXT("on their service"), OnService, 0);
	Tile(TEXT("switching patterns"), Switching, 0);
	Tile(TEXT("without a service"), Idle, Idle > 0 ? 1 : 0);
	int32 AtDepots = 0;
	for (const FSTTrainState& State : mTrains)
	{
		AtDepots += State.bManaged && State.bDepot ? 1 : 0;
	}
	Tile(TEXT("at depot signals"), AtDepots, 0);
	Tile(TEXT("consumers"), mServices.Num(), 0, TEXT("consumer"));
	Tile(TEXT("unserved consumers"), Unserved, Unserved > 0 ? 2 : 0, TEXT("unserved consumer"));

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
	Card(ItemsShort == 1 ? TEXT("item short") : TEXT("items short"), FString::FromInt(ItemsShort),
		ItemsShort > 0 ? FString::Printf(TEXT("biggest: %s"), *View.Items[0].Title) : FString(TEXT("every used item is made enough")), ItemsShort > 0 ? 1 : 0);
	const int32 Needed = FMath::RoundToInt(TrainsNeeded);
	Card(Needed == 1 ? TEXT("train runs everything at full rate") : TEXT("trains to run everything at full rate"), FString::FromInt(Needed),
		Managed + 1 < Needed ? FString::Printf(TEXT("%d managed: about %d more would carry it all"), Managed, Needed - Managed)
			: FString::Printf(TEXT("%d managed: enough"), Managed), Managed + 1 < Needed ? 1 : 0);
	Card(ItemsUnused == 1 ? TEXT("item with unused output") : TEXT("items with unused output"), FString::FromInt(ItemsUnused), ItemsUnused > 0 ? FString(TEXT("could feed new factories")) : FString(TEXT("everything made is used")), 0);
	Card(RatesUnknown == 1 ? TEXT("rate not known") : TEXT("rates not known"), FString::FromInt(RatesUnknown),
		RatesUnknown > 0 ? FString(TEXT("being scanned, or set those stations up from their factories")) : FString(TEXT("every station's rate is known")), RatesUnknown > 0 ? 1 : 0);

	View.Summary.Add(FString::Printf(TEXT("%d managed trains: %d on their service, %d switching patterns, %d without a service"), Managed, OnService, Switching, Idle));
	View.Summary.Add(FString::Printf(TEXT("%d consumers (%d unserved), %d supplier items"), mServices.Num(), Unserved, mSuppliers.Num()));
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
	for (const FSTService& Service : mServices)
	{
		TArray<AFGFreightWagon*> Cars;
		FString Why;
		const bool bFits = FitsService(Train, Service, Cars, Why);
		Lines.Add(FString::Printf(TEXT("%s: %s"), *Service.GetName(), bFits ? TEXT("fits") : *FString::Printf(TEXT("doesn't fit (%s)"), *Why)));
	}
	if (mServices.Num() == 0)
	{
		Lines.Add(TEXT("No consumers yet: give a station's unloading platforms the Demand role."));
	}
	return Lines;
}

TArray<FString> ASTSubsystem::DescribePatterns() const
{
	TArray<FString> Lines;
	for (const FSTService& Service : mServices)
	{
		TArray<FString> Trains;
		for (const TWeakObjectPtr<AFGTrain>& Train : Service.Trains)
		{
			Trains.Add(STLayout::Name(Train.Get()));
		}
		Lines.Add(FString::Printf(TEXT("%s [%s]: %s trains%s"), *Service.GetName(), *Service.DescribePattern(),
			*STNames::TrainCount(Service.Trains.Num(), Service.Target), Trains.Num() > 0 ? *FString::Printf(TEXT(": %s"), *FString::Join(Trains, TEXT(", "))) : TEXT("")));
	}
	if (Lines.Num() == 0)
	{
		Lines.Add(TEXT("No consumers yet: give a station's unloading platforms the Demand role."));
	}
	return Lines;
}
