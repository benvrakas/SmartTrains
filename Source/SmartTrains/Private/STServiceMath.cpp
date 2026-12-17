#include "STServiceMath.h"

namespace
{
	// Rearranges Order into the next permutation in ascending order; false once it was the last.
	bool NextPermutation(TArray<int32>& Order)
	{
		int32 Pivot = Order.Num() - 2;
		while (Pivot >= 0 && Order[Pivot] >= Order[Pivot + 1])
		{
			--Pivot;
		}
		if (Pivot < 0)
		{
			return false;
		}
		int32 Swap = Order.Num() - 1;
		while (Order[Swap] <= Order[Pivot])
		{
			--Swap;
		}
		Order.Swap(Pivot, Swap);
		for (int32 Low = Pivot + 1, High = Order.Num() - 1; Low < High; ++Low, --High)
		{
			Order.Swap(Low, High);
		}
		return true;
	}
}

TArray<int32> STServiceMath::SplitByPriority(const TArray<double>& Needs, const TArray<uint8>& Tiers, const TArray<int32>& Caps, int32 Trains)
{
	TArray<int32> Out;
	Out.Init(0, Needs.Num());
	TArray<int32> Full;
	Full.Init(0, Needs.Num());
	for (int32 Index = 0; Index < Needs.Num(); ++Index)
	{
		const int32 Cap = Caps.IsValidIndex(Index) ? Caps[Index] : MAX_int32;
		Full[Index] = Needs[Index] > 0.0 && Cap > 0 ? FMath::Clamp(FMath::CeilToInt(Needs[Index] - 0.05), 1, Cap) : 0;
	}
	int32 Left = FMath::Max(0, Trains);
	for (int32 Tier = 2; Tier >= 0 && Left > 0; --Tier)
	{
		TArray<int32> Members;
		int32 Wanted = 0;
		for (int32 Index = 0; Index < Needs.Num(); ++Index)
		{
			if (Full[Index] > 0 && (Tiers.IsValidIndex(Index) ? Tiers[Index] : 1) == Tier)
			{
				Members.Add(Index);
				Wanted += Full[Index];
			}
		}
		if (Members.Num() == 0)
		{
			continue;
		}
		if (Left >= Wanted)
		{
			for (const int32 Index : Members)
			{
				Out[Index] = Full[Index];
			}
			Left -= Wanted;
			continue;
		}
		// Short: this tier shares what is left by full need, and the lower tiers get none.
		TArray<double> Weights;
		for (const int32 Index : Members)
		{
			Weights.Add(Full[Index]);
		}
		const TArray<int32> Shares = Split(Weights, Left);
		for (int32 Member = 0; Member < Members.Num(); ++Member)
		{
			Out[Members[Member]] = Shares[Member];
		}
		return Out;
	}
	// Every full need met: the rest by need to consumers that more trains still fit.
	while (Left > 0)
	{
		TArray<double> Weights;
		TArray<int32> Room;
		int32 Open = 0;
		for (int32 Index = 0; Index < Needs.Num(); ++Index)
		{
			const int32 Cap = Caps.IsValidIndex(Index) ? Caps[Index] : MAX_int32;
			Room.Add(Needs[Index] > 0.0 ? FMath::Max(0, Cap - Out[Index]) : 0);
			Weights.Add(Room.Last() > 0 ? Needs[Index] : 0.0);
			Open += Room.Last() > 0 ? 1 : 0;
		}
		if (Open == 0)
		{
			break;
		}
		const TArray<int32> Extra = Split(Weights, Left);
		int32 Given = 0;
		for (int32 Index = 0; Index < Needs.Num(); ++Index)
		{
			const int32 Take = FMath::Min(Extra[Index], Room[Index]);
			Out[Index] += Take;
			Given += Take;
		}
		if (Given == 0)
		{
			break;
		}
		Left -= Given;
	}
	return Out;
}

TArray<int32> STServiceMath::Split(const TArray<double>& Weights, int32 Trains)
{
	TArray<int32> Out;
	Out.Init(0, Weights.Num());
	TArray<int32> Positive;
	double Total = 0.0;
	for (int32 Index = 0; Index < Weights.Num(); ++Index)
	{
		if (Weights[Index] > 0.0)
		{
			Positive.Add(Index);
			Total += Weights[Index];
		}
	}
	if (Trains <= 0 || Positive.Num() == 0)
	{
		return Out;
	}
	// Larger weight first, then lower index.
	auto ByWeight = [&Weights](int32 A, int32 B) { return Weights[A] != Weights[B] ? Weights[A] > Weights[B] : A < B; };
	if (Trains < Positive.Num())
	{
		Positive.Sort(ByWeight);
		for (int32 Rank = 0; Rank < Trains; ++Rank)
		{
			Out[Positive[Rank]] = 1;
		}
		return Out;
	}
	// One each, then the rest by largest remainder over what each quota asks beyond its one.
	TArray<double> Extra;
	double ExtraTotal = 0.0;
	for (const int32 Index : Positive)
	{
		Out[Index] = 1;
		const double Quota = Weights[Index] / Total * Trains;
		Extra.Add(FMath::Max(0.0, Quota - 1.0));
		ExtraTotal += Extra.Last();
	}
	if (ExtraTotal <= 0.0)
	{
		for (int32 Slot = 0; Slot < Positive.Num(); ++Slot)
		{
			Extra[Slot] = Weights[Positive[Slot]];
		}
		ExtraTotal = Total;
	}
	const int32 Rest = Trains - Positive.Num();
	TArray<TPair<double, int32>> Remainders;
	int32 Given = 0;
	for (int32 Slot = 0; Slot < Positive.Num(); ++Slot)
	{
		const double Share = Extra[Slot] / ExtraTotal * Rest;
		const int32 Whole = FMath::FloorToInt(Share + 1e-9);
		Out[Positive[Slot]] += Whole;
		Given += Whole;
		Remainders.Emplace(Share - Whole, Positive[Slot]);
	}
	Remainders.Sort([&](const TPair<double, int32>& A, const TPair<double, int32>& B)
	{
		return FMath::Abs(A.Key - B.Key) > 1e-9 ? A.Key > B.Key : ByWeight(A.Value, B.Value);
	});
	for (int32 Rank = 0; Given < Rest && Rank < Remainders.Num(); ++Rank, ++Given)
	{
		++Out[Remainders[Rank].Value];
	}
	return Out;
}

double STServiceMath::CarLoadsOfMix(const TArray<double>& PerMinute, const TArray<double>& CarCapacity, double Belts, TArray<double>& OutItems)
{
	double Sum = 0.0;
	for (const double Each : PerMinute)
	{
		Sum += FMath::Max(0.0, Each);
	}
	const double Share = Belts > 0.0 && Sum > Belts ? Belts / Sum : 1.0;
	OutItems.Reset();
	double CarLoads = 0.0;
	for (int32 Item = 0; Item < PerMinute.Num(); ++Item)
	{
		const double Capacity = CarCapacity.IsValidIndex(Item) ? CarCapacity[Item] : 0.0;
		OutItems.Add(Capacity > 0.0 ? FMath::Max(0.0, PerMinute[Item]) * Share / Capacity : 0.0);
		CarLoads += OutItems.Last();
	}
	return CarLoads;
}

TArray<double> STServiceMath::Allocate(double Need, TArray<FOffer>& Offers)
{
	TArray<double> Taken;
	Taken.Init(0.0, Offers.Num());
	TArray<int32> Order;
	for (int32 Index = 0; Index < Offers.Num(); ++Index)
	{
		Order.Add(Index);
	}
	Order.Sort([&Offers](int32 A, int32 B)
	{
		if (Offers[A].Score != Offers[B].Score)
		{
			return Offers[A].Score < Offers[B].Score;
		}
		return Offers[A].Distance != Offers[B].Distance ? Offers[A].Distance < Offers[B].Distance : A < B;
	});
	double Left = FMath::Max(0.0, Need);
	const double Sliver = Left * SliverShare;
	for (const int32 Index : Order)
	{
		if (Left <= Sliver)
		{
			break;
		}
		FOffer& Offer = Offers[Index];
		const double Take = Offer.Spare < 0.0 ? Left : FMath::Min(Left, Offer.Spare);
		if (Take <= 0.0)
		{
			continue;
		}
		Taken[Index] += Take;
		Left -= Take;
		if (Offer.Spare >= 0.0)
		{
			Offer.Spare -= Take;
		}
	}
	if (Left > 0.0 && Order.Num() > 0)
	{
		int32 To = Order[0];
		for (int32 Index = 0; Left <= Sliver && Index < Taken.Num(); ++Index)
		{
			To = Taken[Index] > Taken[To] ? Index : To;
		}
		Taken[To] += Left;
	}
	return Taken;
}

STServiceMath::EAnchorExit STServiceMath::DecideAnchorExit(bool bNeeded, bool bDue, bool bAnchorWork, double RoundShare)
{
	if (bNeeded)
	{
		return EAnchorExit::Needed;
	}
	if (bDue)
	{
		return EAnchorExit::Due;
	}
	if (bAnchorWork)
	{
		return EAnchorExit::Stay;
	}
	return RoundShare < 0.0 || RoundShare >= FullRound ? EAnchorExit::Full : EAnchorExit::Stay;
}

double STServiceMath::TrainsFor(double Need)
{
	return Need > 0.0 ? FMath::Max(Need, 1.0) : 0.0;
}

double STServiceMath::NeedOf(const TArray<FMergeCar>& Cars, double Seconds)
{
	double Busiest = 0.0;
	for (const FMergeCar& Car : Cars)
	{
		Busiest = FMath::Max(Busiest, Car.Rate);
	}
	return Busiest * Seconds / 60.0;
}

bool STServiceMath::CombineCars(const TArray<FMergeCar>& A, const TArray<FMergeCar>& B, TArray<FMergeCar>& OutCars)
{
	OutCars = A;
	for (const FMergeCar& Car : B)
	{
		FMergeCar* Same = OutCars.FindByPredicate([&Car](const FMergeCar& Each) { return Each.Position == Car.Position; });
		if (!Same)
		{
			OutCars.Add(Car);
			continue;
		}
		if (Same->Items != Car.Items || Same->bShort || Car.bShort)
		{
			return false;
		}
		Same->Rate += Car.Rate;
	}
	return true;
}

TArray<TArray<int32>> STServiceMath::MergeParts(const TArray<FMergePart>& Parts, TFunctionRef<double(const FMergePart& Part)> RoundSeconds,
	TFunctionRef<bool(const TArray<int32>& Group)> Kept, TFunctionRef<bool(const TArray<int32>& Group)> Fits)
{
	// Groups of parts; a merged group is emptied and its merge added at the end.
	struct FGroup
	{
		TArray<int32> Members;
		FMergePart Part;
		double Trains = 0.0;
	};
	TArray<FGroup> Groups;
	for (int32 Index = 0; Index < Parts.Num(); ++Index)
	{
		Groups.Add({{Index}, Parts[Index], TrainsFor(NeedOf(Parts[Index].Cars, Parts[Index].Seconds))});
	}
	// Two groups merged: the merge, the trains it saves (below 0 when they can't merge), whether the last plan had it and
	// whether no train fits it.
	struct FPair
	{
		FMergePart Part;
		double Saving = -1.0;
		bool bKept = false;
		bool bUnfit = false;
	};
	TMap<TPair<int32, int32>, FPair> Pairs;
	auto Evaluate = [&](int32 A, int32 B) -> FPair&
	{
		const TPair<int32, int32> Key(A, B);
		if (FPair* Found = Pairs.Find(Key))
		{
			return *Found;
		}
		FPair& Pair = Pairs.Add(Key);
		const FMergePart& X = Groups[A].Part;
		const FMergePart& Y = Groups[B].Part;
		TArray<int32> Stations = X.Stations;
		for (const int32 Station : Y.Stations)
		{
			Stations.AddUnique(Station);
		}
		if (X.Network != Y.Network || Stations.Num() > MergeStations || !CombineCars(X.Cars, Y.Cars, Pair.Part.Cars))
		{
			return Pair;
		}
		Pair.Part.Stations = MoveTemp(Stations);
		Pair.Part.Network = X.Network;
		Pair.Part.bBothEnds = X.bBothEnds || Y.bBothEnds;
		Pair.Part.Seconds = RoundSeconds(Pair.Part);
		if (Pair.Part.Seconds > FMath::Max3(MergeSeconds, X.Seconds, Y.Seconds))
		{
			return Pair;
		}
		Pair.Saving = Groups[A].Trains + Groups[B].Trains - TrainsFor(NeedOf(Pair.Part.Cars, Pair.Part.Seconds));
		TArray<int32> Members = Groups[A].Members;
		Members.Append(Groups[B].Members);
		Pair.bKept = Kept(Members);
		return Pair;
	};
	for (;;)
	{
		int32 BestA = INDEX_NONE;
		int32 BestB = INDEX_NONE;
		double BestSaving = 0.0;
		for (int32 A = 0; A < Groups.Num(); ++A)
		{
			for (int32 B = A + 1; B < Groups.Num() && Groups[A].Members.Num() > 0; ++B)
			{
				if (Groups[B].Members.Num() == 0)
				{
					continue;
				}
				const FPair& Pair = Evaluate(A, B);
				const bool bEnough = Pair.Saving >= MergeSaving - 1e-9 || (Pair.bKept && Pair.Saving > 1e-9);
				if (!Pair.bUnfit && bEnough && Pair.Saving > BestSaving)
				{
					BestA = A;
					BestB = B;
					BestSaving = Pair.Saving;
				}
			}
		}
		if (BestA == INDEX_NONE)
		{
			break;
		}
		FPair& Pair = Pairs[TPair<int32, int32>(BestA, BestB)];
		TArray<int32> Members = Groups[BestA].Members;
		Members.Append(Groups[BestB].Members);
		if (!Fits(Members))
		{
			Pair.bUnfit = true;
			continue;
		}
		FGroup Merged{MoveTemp(Members), Pair.Part, TrainsFor(NeedOf(Pair.Part.Cars, Pair.Part.Seconds))};
		Groups[BestA].Members.Reset();
		Groups[BestB].Members.Reset();
		Groups.Add(MoveTemp(Merged));
	}
	TArray<TArray<int32>> Result;
	for (const FGroup& Group : Groups)
	{
		if (Group.Members.Num() > 0)
		{
			Result.Add(Group.Members);
		}
	}
	return Result;
}

double STServiceMath::SecondsToSpare(double OnPlatform, double PerSecond, double Seconds)
{
	if (OnPlatform <= 0.0)
	{
		return -FMath::Max(0.0, Seconds);
	}
	return PerSecond > 0.0 ? OnPlatform / PerSecond - FMath::Max(0.0, Seconds) : TNumericLimits<double>::Max();
}

double STServiceMath::RoundSeconds(const TArray<TArray<double>>& Seconds, const TArray<int32>& Order)
{
	auto Leg = [&Seconds](int32 From, int32 To)
	{
		const double Each = Seconds.IsValidIndex(From) && Seconds[From].IsValidIndex(To) ? Seconds[From][To] : -1.0;
		return Each >= 0.0 ? Each : NoWaySeconds;
	};
	double Total = 0.0;
	int32 At = 0;
	for (const int32 Next : Order)
	{
		Total += Leg(At, Next);
		At = Next;
	}
	return Total + Leg(At, 0);
}

TArray<int32> STServiceMath::OrderRound(const TArray<TArray<double>>& Seconds)
{
	const int32 Pickups = Seconds.Num() - 1;
	TArray<int32> Order;
	for (int32 Index = 1; Index <= Pickups; ++Index)
	{
		Order.Add(Index);
	}
	if (Pickups < 2)
	{
		return Order;
	}
	if (Pickups <= ExactPickups)
	{
		TArray<int32> Best = Order;
		double BestSeconds = RoundSeconds(Seconds, Order);
		// Order starts sorted, so the permutations come in order and the first of equal rounds is kept.
		while (NextPermutation(Order))
		{
			const double Each = RoundSeconds(Seconds, Order);
			if (Each < BestSeconds)
			{
				BestSeconds = Each;
				Best = Order;
			}
		}
		return Best;
	}
	TArray<int32> Left = MoveTemp(Order);
	TArray<int32> Greedy;
	int32 At = 0;
	while (Left.Num() > 0)
	{
		int32 Best = 0;
		for (int32 Index = 1; Index < Left.Num(); ++Index)
		{
			const double Each = Seconds[At][Left[Index]] >= 0.0 ? Seconds[At][Left[Index]] : NoWaySeconds;
			const double Kept = Seconds[At][Left[Best]] >= 0.0 ? Seconds[At][Left[Best]] : NoWaySeconds;
			Best = Each < Kept ? Index : Best;
		}
		At = Left[Best];
		Greedy.Add(At);
		Left.RemoveAt(Best);
	}
	return Greedy;
}

bool STServiceMath::IsPickupCovered(double Held, double PlatformCapacity, double PlatformHeld, double PerSecond, double Seconds)
{
	if (PlatformCapacity <= 0.0 || Held <= 0.0)
	{
		return false;
	}
	const double Room = FMath::Max(0.0, PlatformCapacity - PlatformHeld);
	const double Need = PerSecond < 0.0 ? PlatformCapacity : FMath::Min(PlatformCapacity, Room + PerSecond * FMath::Max(0.0, Seconds));
	return Held >= Need;
}

bool STServiceMath::IsOneLine(const TArray<const void*>& There, const TArray<const void*>& Back, const TSet<const void*>& Own)
{
	TSet<const void*> A;
	TSet<const void*> B;
	for (const void* Track : There)
	{
		if (Track && !Own.Contains(Track))
		{
			A.Add(Track);
		}
	}
	for (const void* Track : Back)
	{
		if (Track && !Own.Contains(Track))
		{
			B.Add(Track);
		}
	}
	if (There.Num() == 0 || Back.Num() == 0 || A.Num() != B.Num())
	{
		return false;
	}
	for (const void* Track : A)
	{
		if (!B.Contains(Track))
		{
			return false;
		}
	}
	return true;
}

int32 STServiceMath::PickFreeStop(const TArray<bool>& Free, const TArray<bool>& WantedEarlier)
{
	for (int32 Index = 0; Index < Free.Num(); ++Index)
	{
		if (Free[Index] && !(WantedEarlier.IsValidIndex(Index) && WantedEarlier[Index]))
		{
			return Index;
		}
	}
	return INDEX_NONE;
}

TArray<int32> STServiceMath::RaiseLevels(TArray<uint8>& Levels, const TArray<FFeed>& Feeds)
{
	TArray<int32> RaisedBy;
	RaisedBy.Init(INDEX_NONE, Levels.Num());
	// Levels only rise, so this ends.
	for (bool bRaised = true; bRaised;)
	{
		bRaised = false;
		for (const FFeed& Feed : Feeds)
		{
			if (Levels.IsValidIndex(Feed.From) && Levels.IsValidIndex(Feed.To) && Levels[Feed.From] < Levels[Feed.To])
			{
				Levels[Feed.From] = Levels[Feed.To];
				RaisedBy[Feed.From] = Feed.To;
				bRaised = true;
			}
		}
	}
	return RaisedBy;
}
