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
	return Key;
}

bool FSTService::Matches(const FSTLoopKey& Key) const
{
	if (Pulls.Num() == 0 || Pulls.Num() != Key.Pulls.Num() || Key.Pushes.Num() > 0)
	{
		return false;
	}
	for (const TWeakObjectPtr<AFGTrainStationIdentifier>& Pull : Pulls)
	{
		if (!Pull.IsValid() || !Key.Contains(Pull.Get()))
		{
			return false;
		}
	}
	return true;
}

AFGTrainStationIdentifier* FSTService::GetAnchor() const
{
	if (AFGTrainStationIdentifier* Station = Anchor.Get())
	{
		return Station;
	}
	const TArray<AFGTrainStationIdentifier*> Consumers = GetConsumers();
	return Consumers.Num() > 0 ? Consumers[0] : nullptr;
}

TArray<AFGTrainStationIdentifier*> FSTService::GetConsumers() const
{
	TArray<AFGTrainStationIdentifier*> Consumers;
	for (const TWeakObjectPtr<AFGTrainStationIdentifier>& Each : Pulls)
	{
		if (AFGTrainStationIdentifier* Station = Each.Get())
		{
			Consumers.Add(Station);
		}
	}
	return Consumers;
}

bool FSTService::HasConsumer(const AFGTrainStationIdentifier* Station) const
{
	return Station && Pulls.ContainsByPredicate([Station](const TWeakObjectPtr<AFGTrainStationIdentifier>& Each) { return Each.Get() == Station; });
}

FString FSTService::GetName() const
{
	return GetKey().GetName();
}

FString FSTService::GetId() const
{
	TArray<FString> Ids;
	for (const TWeakObjectPtr<AFGTrainStationIdentifier>& Pull : Pulls)
	{
		Ids.Add(FString::Printf(TEXT("P%p"), Pull.Get()));
	}
	Ids.Sort();
	return FString::Join(Ids, TEXT(""));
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
		// A merged service's slots are named with their consumer.
		const FString At = Pulls.Num() > 1 ? STLayout::Name(Slot.Station.Get()) + TEXT(" ") : FString();
		Parts.Add(FString::Printf(TEXT("%sP%d %s"), *At, Slot.Index + 1, *FString::Join(Names, TEXT(" + "))));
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
