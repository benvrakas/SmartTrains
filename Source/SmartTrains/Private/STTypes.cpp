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

const TCHAR* STNames::Distribution(ESTDistribution Distribution)
{
	return Distribution == ESTDistribution::Push ? TEXT("Push") : TEXT("Pull");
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
	TArray<FString> Names;
	for (const FSTItemRule& Rule : InItems)
	{
		Names.Add(Item(Rule.Item));
	}
	return FString::Printf(TEXT("%s: %s"), Role(InRole), Names.Num() > 0 ? *FString::Join(Names, TEXT(", ")) : TEXT("no items"));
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
	auto Is = [Station](const TObjectPtr<AFGTrainStationIdentifier>& Each) { return Each.Get() == Station; };
	return Station && (Pulls.ContainsByPredicate(Is) || Pushes.ContainsByPredicate(Is));
}

FString FSTLoopKey::GetName() const
{
	TArray<FString> Names;
	for (const TObjectPtr<AFGTrainStationIdentifier>& Pull : Pulls)
	{
		Names.Add(STLayout::Name(Pull.Get()));
	}
	for (const TObjectPtr<AFGTrainStationIdentifier>& Push : Pushes)
	{
		Names.Add(STLayout::Name(Push.Get()) + TEXT(" (push)"));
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
		for (int32 Index = 0; Index < A.Num(); ++Index)
		{
			if (A[Index].Get() != B[Index].Get())
			{
				return false;
			}
		}
		return true;
	};
	return Same(Pulls, Other.Pulls) && Same(Pushes, Other.Pushes);
}
