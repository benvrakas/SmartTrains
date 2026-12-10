#include "STServiceModel.h"
#include "FGTrainStationIdentifier.h"
#include "STLayout.h"
#include "STTypes.h"

FString FSTServiceSlot::DescribeRaise() const
{
	return Effective > Priority
		? FString::Printf(TEXT("Runs as %s: raised by downstream %s."), STNames::Priority(Effective), *STLayout::Name(RaisedBy.Get()))
		: FString();
}

FSTLoopKey FSTService::GetKey() const
{
	FSTLoopKey Key;
	for (const TWeakObjectPtr<AFGTrainStationIdentifier>& Pull : Pulls)
	{
		Key.Pulls.Add(Pull.Get());
	}
	for (const TWeakObjectPtr<AFGTrainStationIdentifier>& Push : Pushes)
	{
		Key.Pushes.Add(Push.Get());
	}
	return Key;
}

bool FSTService::Matches(const FSTLoopKey& Key) const
{
	auto Same = [](const TArray<TWeakObjectPtr<AFGTrainStationIdentifier>>& Mine, const TArray<TObjectPtr<AFGTrainStationIdentifier>>& Theirs)
	{
		if (Mine.Num() != Theirs.Num())
		{
			return false;
		}
		for (int32 Index = 0; Index < Mine.Num(); ++Index)
		{
			const AFGTrainStationIdentifier* Station = Mine[Index].Get();
			if (!Station || Station != Theirs[Index].Get())
			{
				return false;
			}
		}
		return true;
	};
	return Pulls.Num() + Pushes.Num() > 0 && Same(Pulls, Key.Pulls) && Same(Pushes, Key.Pushes);
}

AFGTrainStationIdentifier* FSTService::GetAnchor() const
{
	for (const TArray<TWeakObjectPtr<AFGTrainStationIdentifier>>* List : {&Pulls, &Pushes})
	{
		for (const TWeakObjectPtr<AFGTrainStationIdentifier>& Each : *List)
		{
			if (AFGTrainStationIdentifier* Station = Each.Get())
			{
				return Station;
			}
		}
	}
	return nullptr;
}

TArray<AFGTrainStationIdentifier*> FSTService::GetConsumers() const
{
	TArray<AFGTrainStationIdentifier*> Consumers;
	for (const TWeakObjectPtr<AFGTrainStationIdentifier>& Each : IsPush() ? Round : Pulls)
	{
		if (AFGTrainStationIdentifier* Station = Each.Get())
		{
			Consumers.Add(Station);
		}
	}
	return Consumers;
}

FString FSTService::GetName() const
{
	return GetKey().GetName();
}

FString FSTService::GetId() const
{
	FString Id;
	for (const TWeakObjectPtr<AFGTrainStationIdentifier>& Pull : Pulls)
	{
		Id += FString::Printf(TEXT("P%p"), Pull.Get());
	}
	for (const TWeakObjectPtr<AFGTrainStationIdentifier>& Push : Pushes)
	{
		Id += FString::Printf(TEXT("S%p"), Push.Get());
	}
	return Id;
}

FString FSTService::DescribePattern() const
{
	TArray<FString> Parts;
	for (const FSTServiceSlot& Slot : Slots)
	{
		TArray<FString> Names;
		for (const TWeakObjectPtr<UClass>& Item : Slot.Items)
		{
			Names.Add(STNames::Item(Item.Get()));
		}
		Parts.Add(FString::Printf(TEXT("P%d %s"), Slot.Index + 1, *FString::Join(Names, TEXT(" + "))));
	}
	return FString::Join(Parts, TEXT(" | "));
}

FString FSTService::DescribeRaise() const
{
	const FSTServiceSlot* Raised = nullptr;
	for (const FSTServiceSlot& Slot : Slots)
	{
		if (Slot.Priority >= Priority)
		{
			return FString();
		}
		Raised = Raised ? Raised : (Slot.Effective == Priority ? &Slot : nullptr);
	}
	return Raised ? Raised->DescribeRaise() : FString();
}
