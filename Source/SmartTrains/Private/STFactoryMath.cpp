#include "STFactoryMath.h"

#include "STStationSetup.h"
#include "STTypes.h"

namespace
{
	// Recipe chains deeper than this are cut off in the rate search (loops of recipes).
	constexpr int32 MaxRecipeDepth = 12;
	// Steps of the rate search.
	constexpr int32 RateSearchSteps = 40;

	// How often each group runs per minute, what trains bring and what is made besides, so far.
	struct FRun
	{
		TArray<double> Runs;
		TMap<UClass*, double> Imported;
		TMap<UClass*, double> Spare;
	};
}

TArray<UClass*> STFactoryMath::RankProducts(const TArray<FMachineGroup>& Groups, const TSet<UClass*>& ToPlatforms, TArray<UClass*>& OutEnds)
{
	TMap<UClass*, int32> Makers;
	TSet<UClass*> Used;
	TSet<UClass*> Mains;
	for (const FMachineGroup& Group : Groups)
	{
		for (const TPair<UClass*, double>& Each : Group.Products)
		{
			Makers.FindOrAdd(Each.Key) += Group.Count;
		}
		for (const TPair<UClass*, double>& Each : Group.Ingredients)
		{
			Used.Add(Each.Key);
		}
		if (Group.Main)
		{
			Mains.Add(Group.Main);
		}
	}
	auto KeyOf = [&](UClass* Item)
	{
		return TTuple<int32, int32, int32, int32>(Used.Contains(Item) ? 0 : 1, Mains.Contains(Item) ? 1 : 0, ToPlatforms.Contains(Item) ? 1 : 0, Makers.FindRef(Item));
	};
	TArray<UClass*> Order;
	Makers.GetKeys(Order);
	Order.Sort([&](const UClass& A, const UClass& B)
	{
		const TTuple<int32, int32, int32, int32> KeyA = KeyOf(const_cast<UClass*>(&A));
		const TTuple<int32, int32, int32, int32> KeyB = KeyOf(const_cast<UClass*>(&B));
		return KeyA == KeyB ? STNames::Item(const_cast<UClass*>(&A)) < STNames::Item(const_cast<UClass*>(&B)) : KeyB < KeyA;
	});
	OutEnds.Reset();
	for (UClass* Item : Order)
	{
		if (!Used.Contains(Item) && Mains.Contains(Item))
		{
			OutEnds.Add(Item);
		}
	}
	return Order;
}

STFactoryMath::FRates STFactoryMath::Solve(const TArray<FMachineGroup>& Groups, const TMap<UClass*, double>& Caps, const TMap<UClass*, FString>& CapText,
	const TArray<UClass*>& Targets)
{
	FRates Rates;
	TMap<UClass*, TArray<int32>> Producers;
	for (int32 Index = 0; Index < Groups.Num(); ++Index)
	{
		for (const TPair<UClass*, double>& Each : Groups[Index].Products)
		{
			Producers.FindOrAdd(Each.Key).Add(Index);
		}
	}
	// Makes Wanted of Target on top of State; false (and OutLimit, if given, says why) when it can't.
	auto Check = [&](UClass* Target, double Wanted, FRun& State, FString* OutLimit) -> bool
	{
		bool bOk = true;
		auto Fail = [&](const FString& Why)
		{
			if (bOk && OutLimit)
			{
				*OutLimit = Why;
			}
			bOk = false;
		};
		TFunction<void(UClass*, double, int32)> Need = [&](UClass* Item, double Amount, int32 Depth)
		{
			if (Depth > MaxRecipeDepth || Amount <= 1e-9 || !bOk)
			{
				return;
			}
			if (double* Left = State.Spare.Find(Item))
			{
				const double Take = FMath::Min(Amount, *Left);
				*Left -= Take;
				Amount -= Take;
			}
			if (const double* Cap = Caps.Find(Item))
			{
				double& Brought = State.Imported.FindOrAdd(Item);
				const double Take = FMath::Min(Amount, FMath::Max(0.0, *Cap - Brought));
				Brought += Take;
				Amount -= Take;
			}
			if (Amount <= 1e-9)
			{
				return;
			}
			const TArray<int32>* Makers = Producers.Find(Item);
			if (!Makers)
			{
				if (const double* Cap = Caps.Find(Item))
				{
					Fail(FString::Printf(TEXT("%s: %s (%s/min)"), *STNames::Item(Item), *CapText.FindRef(Item), *STSetup::FormatRate(*Cap)));
				}
				else
				{
					Rates.External.Add(Item);
				}
				return;
			}
			double Room = 0.0;
			int32 Count = 0;
			for (int32 Index : *Makers)
			{
				Room += FMath::Max(0.0, Groups[Index].Capacity - State.Runs[Index]) * Groups[Index].Products[Item];
				Count += Groups[Index].Count;
			}
			if (Amount > Room * (1.0 + 1e-6))
			{
				Fail(Makers->Num() == 1 ? FString::Printf(TEXT("%d machine%s running %s"), Groups[(*Makers)[0]].Count, Groups[(*Makers)[0]].Count == 1 ? TEXT("") : TEXT("s"),
					*Groups[(*Makers)[0]].Name) : FString::Printf(TEXT("%d machines making %s"), Count, *STNames::Item(Item)));
				return;
			}
			for (int32 Index : *Makers)
			{
				const FMachineGroup& Group = Groups[Index];
				const double Free = FMath::Max(0.0, Group.Capacity - State.Runs[Index]);
				const double GroupRuns = Room > 0.0 ? Amount * Free / Room : 0.0;
				if (GroupRuns <= 0.0)
				{
					continue;
				}
				State.Runs[Index] += GroupRuns;
				for (const TPair<UClass*, double>& Made : Group.Products)
				{
					if (Made.Key != Item)
					{
						State.Spare.FindOrAdd(Made.Key) += GroupRuns * Made.Value;
					}
				}
				for (const TPair<UClass*, double>& Ingredient : Group.Ingredients)
				{
					Need(Ingredient.Key, GroupRuns * Ingredient.Value, Depth + 1);
				}
			}
		};
		Need(Target, Wanted, 0);
		return bOk;
	};
	FRun Done;
	Done.Runs.SetNumZeroed(Groups.Num());
	for (UClass* Target : Targets)
	{
		double& Made = Rates.Made.Add_GetRef(0.0);
		FString& Limit = Rates.Limits.AddDefaulted_GetRef();
		const TArray<int32>* Makers = Producers.Find(Target);
		if (!Makers)
		{
			continue;
		}
		double Upper = 0.0;
		int32 Count = 0;
		for (int32 Index : *Makers)
		{
			Upper += FMath::Max(0.0, Groups[Index].Capacity - Done.Runs[Index]) * Groups[Index].Products[Target];
			Count += Groups[Index].Count;
		}
		if (Upper <= 0.0)
		{
			continue;
		}
		FRun Trial = Done;
		if (Check(Target, Upper, Trial, nullptr))
		{
			Made = Upper;
			Limit = FString::Printf(TEXT("%d machines making %s"), Count, *STNames::Item(Target));
			Done = MoveTemp(Trial);
			continue;
		}
		double Low = 0.0;
		double High = Upper;
		for (int32 Step = 0; Step < RateSearchSteps; ++Step)
		{
			const double Mid = 0.5 * (Low + High);
			FRun Try = Done;
			(Check(Target, Mid, Try, nullptr) ? Low : High) = Mid;
		}
		Made = Low;
		FRun Over = Done;
		Check(Target, High, Over, &Limit);
		Check(Target, Low, Done, nullptr);
	}
	Rates.Imported = MoveTemp(Done.Imported);
	return Rates;
}
