#include "STLoopModel.h"
#include "FGTrainStationIdentifier.h"
#include "STLayout.h"
#include "STTypes.h"

FString FSTLoopSlot::DescribeRaise() const
{
	return Effective > Priority
		? FString::Printf(TEXT("Runs as %s: raised by downstream %s."), STNames::Priority(Effective), *STLayout::Name(RaisedBy.Get()))
		: FString();
}

FSTLoopKey FSTLoop::GetKey() const
{
	FSTLoopKey Key;
	for (const TWeakObjectPtr<AFGTrainStationIdentifier>& Pull : Pulls)
	{
		Key.Pulls.Add(Pull.Get());
	}
	return Key;
}

bool FSTLoop::Matches(const FSTLoopKey& Key) const
{
	if (Pulls.Num() == 0 || Key.Pulls.Num() != Pulls.Num())
	{
		return false;
	}
	for (int32 Index = 0; Index < Pulls.Num(); ++Index)
	{
		const AFGTrainStationIdentifier* Pull = Pulls[Index].Get();
		if (!Pull || Pull != Key.Pulls[Index].Get())
		{
			return false;
		}
	}
	return true;
}

AFGTrainStationIdentifier* FSTLoop::GetAnchor() const
{
	for (const TWeakObjectPtr<AFGTrainStationIdentifier>& Pull : Pulls)
	{
		if (AFGTrainStationIdentifier* Station = Pull.Get())
		{
			return Station;
		}
	}
	return nullptr;
}

FString FSTLoop::GetName() const
{
	return GetKey().GetName();
}

FString FSTLoop::GetId() const
{
	FString Id;
	for (const TWeakObjectPtr<AFGTrainStationIdentifier>& Pull : Pulls)
	{
		Id += FString::Printf(TEXT("P%p"), Pull.Get());
	}
	return Id;
}

FString FSTLoop::DescribePattern() const
{
	TArray<FString> Parts;
	for (const FSTLoopSlot& Slot : Slots)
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

FString FSTLoop::DescribeRaise() const
{
	const FSTLoopSlot* Raised = nullptr;
	for (const FSTLoopSlot& Slot : Slots)
	{
		if (Slot.Priority >= Priority)
		{
			return FString();
		}
		Raised = Raised ? Raised : (Slot.Effective == Priority ? &Slot : nullptr);
	}
	return Raised ? Raised->DescribeRaise() : FString();
}
