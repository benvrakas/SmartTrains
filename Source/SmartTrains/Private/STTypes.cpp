#include "STTypes.h"
#include "FGTrain.h"
#include "FGTrainStationIdentifier.h"
#include "STLayout.h"
#include "Resources/FGItemDescriptor.h"

const TCHAR* STNames::Role(ESTRole Role)
{
	switch (Role)
	{
	case ESTRole::Supply: return TEXT("Supply");
	case ESTRole::Demand: return TEXT("Demand");
	case ESTRole::Sink: return TEXT("Sink");
	default: return TEXT("Off");
	}
}

const TCHAR* STNames::Priority(ESTPriority Priority)
{
	switch (Priority)
	{
	case ESTPriority::Low: return TEXT("Low");
	case ESTPriority::High: return TEXT("High");
	default: return TEXT("Medium");
	}
}

bool STNames::Unloads(ESTRole Role)
{
	return Role == ESTRole::Demand || Role == ESTRole::Sink;
}

const TCHAR* STNames::Phase(ESTTrainPhase Phase)
{
	switch (Phase)
	{
	case ESTTrainPhase::Working: return TEXT("working");
	case ESTTrainPhase::Parked: return TEXT("parked");
	default: return TEXT("idle");
	}
}

const TCHAR* STNames::JobKind(ESTJobKind Kind)
{
	switch (Kind)
	{
	case ESTJobKind::Deliver: return TEXT("deliver");
	case ESTJobKind::Sink: return TEXT("sink");
	default: return TEXT("service");
	}
}

TOptional<ESTRole> STNames::ParseRole(const FString& Text)
{
	if (Text.Equals(TEXT("supply"), ESearchCase::IgnoreCase) || Text.Equals(TEXT("source"), ESearchCase::IgnoreCase) || Text.Equals(TEXT("in"), ESearchCase::IgnoreCase))
	{
		return ESTRole::Supply;
	}
	if (Text.Equals(TEXT("demand"), ESearchCase::IgnoreCase) || Text.Equals(TEXT("out"), ESearchCase::IgnoreCase))
	{
		return ESTRole::Demand;
	}
	if (Text.Equals(TEXT("sink"), ESearchCase::IgnoreCase))
	{
		return ESTRole::Sink;
	}
	if (Text.Equals(TEXT("off"), ESearchCase::IgnoreCase))
	{
		return ESTRole::Off;
	}
	return {};
}

TOptional<ESTPriority> STNames::ParsePriority(const FString& Text)
{
	for (int32 Index = 0; Index <= static_cast<int32>(ESTPriority::High); ++Index)
	{
		const ESTPriority Level = static_cast<ESTPriority>(Index);
		if (Text.Equals(Priority(Level), ESearchCase::IgnoreCase))
		{
			return Level;
		}
	}
	return {};
}

FString STNames::Now(double Running)
{
	return Running < 1.0 ? FString::Printf(TEXT(" (%.0f %% now)"), 100.0 * FMath::Max(0.0, Running)) : FString();
}

FString STNames::Loads(double PerMinute)
{
	if (PerMinute <= 0.0)
	{
		return TEXT("0");
	}
	const int32 Digits = PerMinute >= 10.0 ? 1 : PerMinute >= 0.1 ? 2 : FMath::Min(5, FMath::CeilToInt(-FMath::LogX(10.0, PerMinute)) + 1);
	return FString::Printf(TEXT("%.*f"), Digits, PerMinute);
}

FString STNames::Rate(TSubclassOf<UFGItemDescriptor> Item, int32 ItemCount, double CarLoadsPerMinute)
{
	if (!Item || ItemCount > 1)
	{
		return Loads(CarLoadsPerMinute) + TEXT(" car loads/min");
	}
	const double PerMinute = CarLoadsPerMinute * STLayout::GetCarCapacity(nullptr, Item) / (IsFluid(Item) ? 1000.0 : 1.0);
	const int32 Digits = PerMinute >= 10.0 || PerMinute <= 0.0 ? 0 : 1;
	return FString::Printf(TEXT("%.*f%s/min"), Digits, PerMinute, IsFluid(Item) ? TEXT(" m3") : TEXT(""));
}

FString STNames::TrainCount(int32 Trains, int32 Target)
{
	return Trains > Target ? FString::Printf(TEXT("%d (%d needed)"), Trains, Target) : FString::Printf(TEXT("%d of %d"), Trains, Target);
}

FString STNames::Item(TSubclassOf<UFGItemDescriptor> Item)
{
	return Item ? UFGItemDescriptor::GetItemName(Item).ToString() : FString(TEXT("any item"));
}

bool STNames::IsFluid(TSubclassOf<UFGItemDescriptor> Item)
{
	if (!Item)
	{
		return false;
	}
	const EResourceForm Form = UFGItemDescriptor::GetForm(Item);
	return Form == EResourceForm::RF_LIQUID || Form == EResourceForm::RF_GAS;
}

FString STNames::Amount(TSubclassOf<UFGItemDescriptor> Item, double Amount)
{
	if (IsFluid(Item))
	{
		return FString::Printf(TEXT("%.1f m3"), Amount / 1000.0);
	}
	return FString::Printf(TEXT("%.0f"), Amount);
}

const FSTItemRule* FSTPlatformConfig::FindRule(TSubclassOf<UFGItemDescriptor> Item) const
{
	const FSTItemRule* Any = nullptr;
	for (const FSTItemRule& Rule : Items)
	{
		if (Rule.Item == Item && Item)
		{
			return &Rule;
		}
		if (!Rule.Item && STNames::Unloads(Role))
		{
			Any = &Rule;
		}
	}
	return Any;
}

FString STNames::Settings(ESTRole InRole, const TArray<FSTItemRule>& InItems)
{
	if (InRole == ESTRole::Off)
	{
		return TEXT("Off");
	}
	const FSTCargo Of = FSTCargo::Of(InItems);
	const bool bAny = InItems.ContainsByPredicate([](const FSTItemRule& Rule) { return !Rule.Item; });
	return FString::Printf(TEXT("%s: %s"), Role(InRole), Of.IsSet() ? *Cargo(Of) : bAny ? TEXT("any item") : TEXT("no items"));
}

FString STNames::Cargo(TSubclassOf<UFGItemDescriptor> First, int32 Count)
{
	return Count > 1 ? FString::Printf(TEXT("Sushi: %s + %d"), *Item(First), Count - 1) : Item(First);
}

FString STNames::Cargo(const FSTCargo& Of)
{
	return Cargo(Of.GetFirst(), Of.Items.Num());
}

FSTCargo FSTCargo::Of(const TArray<FSTItemRule>& Rules)
{
	FSTCargo Cargo;
	for (const FSTItemRule& Rule : Rules)
	{
		if (Rule.Item)
		{
			Cargo.Items.AddUnique(Rule.Item.Get());
		}
	}
	Cargo.Items.Sort([](const TWeakObjectPtr<UClass>& A, const TWeakObjectPtr<UClass>& B) { return GetNameSafe(A.Get()) < GetNameSafe(B.Get()); });
	return Cargo;
}

FSTCargo FSTCargo::Of(UClass* Item)
{
	FSTCargo Cargo;
	if (Item)
	{
		Cargo.Items.Add(Item);
	}
	return Cargo;
}

bool FSTCargo::Contains(const UClass* Item) const
{
	return Item && Items.ContainsByPredicate([Item](const TWeakObjectPtr<UClass>& Each) { return Each.Get() == Item; });
}

AFGTrainStationIdentifier* FSTJobLeg::GetPlannedStation() const
{
	return PlannedStation ? PlannedStation.Get() : Station.Get();
}

bool FSTTrainState::HasJustLeft(const AFGTrainStationIdentifier* Station) const
{
	return Station && IsValid(Train) && LastStation == Station && !Train->IsDocked();
}

TArray<UClass*> FSTJobLeg::GetItems(bool bWantLoad) const
{
	TArray<UClass*> Items;
	for (const FSTCarWork& Each : Work)
	{
		if (Each.bLoad == bWantLoad && Each.Item)
		{
			Items.AddUnique(Each.Item.Get());
		}
	}
	return Items;
}

int32 FSTJobLeg::GetPlanned(bool bWantLoad) const
{
	int32 Total = 0;
	for (const FSTCarWork& Each : Work)
	{
		Total += Each.bLoad == bWantLoad ? Each.PlannedAmount : 0;
	}
	return Total;
}

int32 FSTJobLeg::GetMoved(bool bWantLoad) const
{
	int32 Total = 0;
	for (const FSTCarWork& Each : Work)
	{
		Total += Each.bLoad == bWantLoad ? Each.MovedAmount : 0;
	}
	return Total;
}

int32 FSTJob::GetFirstLeg(bool bLoad) const
{
	return Legs.IndexOfByPredicate([bLoad](const FSTJobLeg& Leg) { return Leg.Work.ContainsByPredicate([bLoad](const FSTCarWork& Work) { return Work.bLoad == bLoad; }); });
}

AFGTrainStationIdentifier* FSTLoopKey::GetFirst() const
{
	return Pulls.Num() > 0 ? Pulls[0].Get() : nullptr;
}

bool FSTLoopKey::Contains(const AFGTrainStationIdentifier* Station) const
{
	return Station && Pulls.ContainsByPredicate([Station](const TObjectPtr<AFGTrainStationIdentifier>& Each) { return Each.Get() == Station; });
}

FString FSTLoopKey::GetName() const
{
	TArray<FString> Names;
	for (const TObjectPtr<AFGTrainStationIdentifier>& Pull : Pulls)
	{
		Names.Add(STLayout::Name(Pull.Get()));
	}
	return FString::Join(Names, TEXT(" + "));
}

bool FSTLoopKey::operator==(const FSTLoopKey& Other) const
{
	auto Same = [](const TArray<TObjectPtr<AFGTrainStationIdentifier>>& A, const TArray<TObjectPtr<AFGTrainStationIdentifier>>& B)
	{
		if (A.Num() != B.Num())
		{
			return false;
		}
		for (const TObjectPtr<AFGTrainStationIdentifier>& Each : A)
		{
			if (!B.Contains(Each))
			{
				return false;
			}
		}
		return true;
	};
	return Same(Pulls, Other.Pulls) && Same(Pushes, Other.Pushes);
}
