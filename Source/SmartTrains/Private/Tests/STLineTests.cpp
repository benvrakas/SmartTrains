// Automation tests for the one-line rule (Docs/Architecture.md, "One line"; Docs/Testing.md, "Automated tests"): the
// arithmetic, and a simulation of service trains on push-pull lines that applies it.
// Run in the editor: sfmod test SmartTrains --filter SmartTrains.Lines

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "STServiceMath.h"

namespace
{
	constexpr EAutomationTestFlags LineTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;
}

// Ways there and back over the same tracks are one line; a second track anywhere is a place to pass.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTLineOneLineTest, "SmartTrains.Lines.OneLine", LineTestFlags)
bool FSTLineOneLineTest::RunTest(const FString& Parameters)
{
	int32 Tracks[8] = {};
	const void* StationA = &Tracks[0];
	const void* ApproachA = &Tracks[1];
	const void* Single = &Tracks[2];
	const void* ApproachB = &Tracks[3];
	const void* StationB = &Tracks[4];
	const void* Other = &Tracks[5];
	const TSet<const void*> Own = {StationA, StationB};
	TestTrue(TEXT("the water line"), STServiceMath::IsOneLine({ApproachA, Single, ApproachB, StationB}, {ApproachB, Single, ApproachA, StationA}, Own));
	TestTrue(TEXT("backing out over its own platforms doesn't count"), STServiceMath::IsOneLine({StationA, ApproachA, Single, ApproachB}, {ApproachB, Single, ApproachA}, Own));
	TestFalse(TEXT("double track"), STServiceMath::IsOneLine({ApproachA, Single, ApproachB}, {ApproachB, Other, ApproachA}, Own));
	TestFalse(TEXT("a passing loop one way"), STServiceMath::IsOneLine({ApproachA, Single, ApproachB}, {ApproachB, Single, Other, ApproachA}, Own));
	TestFalse(TEXT("no way back"), STServiceMath::IsOneLine({ApproachA, Single, ApproachB}, {}, Own));
	return true;
}

// The first free stop, unless a train waiting longer wants it.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTLinePickTest, "SmartTrains.Lines.PickFreeStop", LineTestFlags)
bool FSTLinePickTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("its own when free"), STServiceMath::PickFreeStop({true, true}, {false, false}), 0);
	TestEqual(TEXT("the other when its own is taken"), STServiceMath::PickFreeStop({false, true}, {false, false}), 1);
	TestEqual(TEXT("none free: wait"), STServiceMath::PickFreeStop({false, false}, {false, false}), INDEX_NONE);
	TestEqual(TEXT("a train waiting longer goes first"), STServiceMath::PickFreeStop({true, true}, {true, false}), 1);
	TestEqual(TEXT("and takes the last one"), STServiceMath::PickFreeStop({true}, {true}), INDEX_NONE);
	return true;
}

namespace STLineSim
{
	// A station at one end (0 or 1) of a line with no place to pass; stations of one Kind do the same work.
	struct FStation
	{
		FString Name;
		int32 End = 0;
		int32 Kind = 0;
		bool bConsumer = false;
	};

	struct FTrain
	{
		FString Name;
		// The service's own stations in order, repeating.
		TArray<int32> Route;
		// The service stop it stands at or drives to.
		int32 Leg = 0;
		// The station it stands in, or INDEX_NONE on the line.
		int32 At = INDEX_NONE;
		// The station it goes to next (picked, on the line or waiting for the line).
		int32 To = INDEX_NONE;
		// Its stay ends, or it arrives. [s]
		double Until = 0.0;
		// It stands at its consumer until then unless another train needs the station. [s]
		double HoldUntil = 0.0;
		// Waiting for a free station since then (-1: not), for these.
		double WaitSince = -1.0;
		TArray<int32> WaitFor;
		int32 Rounds = 0;
		int32 Swaps = 0;
	};

	struct FWorld
	{
		TArray<FStation> Stations;
		TArray<FTrain> Trains;
		// Apply the one-line rule (else each train drives to its own next stop and waits at its end of the line).
		bool bRule = true;
		double TravelSeconds = 60.0;
		double MinStay = 10.0;
		double MaxStay = 120.0;
		// At its consumer a train stands up to this much longer, as Smart Trains keeps one waiting for room. [s]
		double ConsumerHold = 300.0;
		FRandomStream Random{20261208};
		double Time = 0.0;
		double LastMove = 0.0;
		bool bStalled = false;
		int32 Collisions = 0;
		TArray<FString> Events;

		int32 Add(const FString& Name, int32 End, int32 Kind, bool bConsumer)
		{
			return Stations.Add({Name, End, Kind, bConsumer});
		}

		void AddTrain(const FString& Name, const TArray<int32>& Route, int32 Leg)
		{
			FTrain& Train = Trains.AddDefaulted_GetRef();
			Train.Name = Name;
			Train.Route = Route;
			Train.Leg = Leg;
			Train.At = Route[Leg];
			Train.Until = Random.FRandRange(0.f, static_cast<float>(MaxStay));
		}

		// No train stands in it, drives there or has picked it.
		bool IsFree(int32 Station, const FTrain& Self) const
		{
			for (const FTrain& Other : Trains)
			{
				if (&Other != &Self && (Other.At == Station || Other.To == Station))
				{
					return false;
				}
			}
			return true;
		}

		// A train on the line, driving toward End's stations.
		bool IsLineBusyToward(int32 End) const
		{
			for (const FTrain& Train : Trains)
			{
				if (Train.At == INDEX_NONE && Train.To != INDEX_NONE && Stations[Train.To].End == End)
				{
					return true;
				}
			}
			return false;
		}

		bool IsNeeded(int32 Station) const
		{
			for (const FTrain& Train : Trains)
			{
				if (Train.WaitSince >= 0.0 && Train.WaitFor.Num() > 0 && Train.WaitFor[0] == Station)
				{
					return true;
				}
			}
			return false;
		}

		void Note(const FString& Line)
		{
			if (Events.Num() < 400)
			{
				Events.Add(FString::Printf(TEXT("%6.0f %s"), Time, *Line));
			}
		}

		void Step(FTrain& Train)
		{
			const int32 Next = Train.Route[(Train.Leg + 1) % Train.Route.Num()];
			// On the line: arrives, or (without the rule) stands at the line's end while its station is taken.
			if (Train.At == INDEX_NONE)
			{
				if (Time < Train.Until)
				{
					return;
				}
				for (const FTrain& Other : Trains)
				{
					if (&Other != &Train && Other.At == Train.To)
					{
						if (bRule)
						{
							++Collisions;
							Note(FString::Printf(TEXT("%s arrives at %s where %s stands"), *Train.Name, *Stations[Train.To].Name, *Other.Name));
						}
						return;
					}
				}
				Train.At = Train.To;
				Train.To = INDEX_NONE;
				Train.Leg = (Train.Leg + 1) % Train.Route.Num();
				Train.Until = Time + Random.FRandRange(static_cast<float>(MinStay), static_cast<float>(MaxStay));
				Train.HoldUntil = Stations[Train.At].bConsumer ? Train.Until + Random.FRandRange(0.f, static_cast<float>(ConsumerHold)) : Train.Until;
				Train.Rounds += Stations[Train.At].bConsumer ? 1 : 0;
				LastMove = Time;
				Note(FString::Printf(TEXT("%s docks at %s"), *Train.Name, *Stations[Train.At].Name));
				return;
			}
			if (Time < Train.Until || (Time < Train.HoldUntil && !IsNeeded(Train.At)))
			{
				return;
			}
			if (Train.To == INDEX_NONE)
			{
				if (!bRule)
				{
					Train.To = Next;
				}
				else
				{
					// Its own next stop first, then the others doing the same work.
					TArray<int32> Stops = {Next};
					for (int32 Index = 0; Index < Stations.Num(); ++Index)
					{
						if (Index != Next && Index != Train.At && Stations[Index].Kind == Stations[Next].Kind)
						{
							Stops.Add(Index);
						}
					}
					const double Since = Train.WaitSince >= 0.0 ? Train.WaitSince : Time;
					TArray<bool> Free;
					TArray<bool> Earlier;
					for (const int32 Stop : Stops)
					{
						Free.Add(IsFree(Stop, Train));
						Earlier.Add(Trains.ContainsByPredicate([&](const FTrain& Other)
						{
							return &Other != &Train && Other.WaitSince >= 0.0 && Other.WaitSince < Since && Other.WaitFor.Contains(Stop);
						}));
					}
					const int32 Pick = STServiceMath::PickFreeStop(Free, Earlier);
					if (Pick == INDEX_NONE)
					{
						if (Train.WaitSince < 0.0)
						{
							Train.WaitSince = Time;
							Note(FString::Printf(TEXT("%s waits in %s"), *Train.Name, *Stations[Train.At].Name));
						}
						Train.WaitFor = Stops;
						return;
					}
					Train.WaitSince = -1.0;
					Train.WaitFor.Reset();
					Train.To = Stops[Pick];
					Train.Swaps += Pick > 0 ? 1 : 0;
				}
			}
			// The traffic side (Auto Trains or signals): it leaves only while no train drives the other way on the line.
			if (IsLineBusyToward(Stations[Train.At].End))
			{
				return;
			}
			Note(FString::Printf(TEXT("%s leaves %s for %s"), *Train.Name, *Stations[Train.At].Name, *Stations[Train.To].Name));
			Train.At = INDEX_NONE;
			Train.Until = Time + TravelSeconds;
			LastMove = Time;
		}

		void Run(double Seconds)
		{
			for (Time = 0.0; Time < Seconds; Time += 1.0)
			{
				for (FTrain& Train : Trains)
				{
					Step(Train);
				}
				if (Time - LastMove > 1200.0)
				{
					bStalled = true;
					Note(TEXT("nothing has moved for 1200 s"));
					return;
				}
			}
		}

		FString Report() const
		{
			FString Text = FString::Printf(TEXT("%s after %.0f s, %d collisions\n"), bStalled ? TEXT("STALLED") : TEXT("ran"), Time, Collisions);
			for (const FTrain& Train : Trains)
			{
				Text += FString::Printf(TEXT("  %s: %d rounds, %d stops at another station\n"), *Train.Name, Train.Rounds, Train.Swaps);
			}
			const int32 From = FMath::Max(0, Events.Num() - 30);
			for (int32 Index = From; Index < Events.Num(); ++Index)
			{
				Text += Events[Index] + TEXT("\n");
			}
			return Text;
		}

		int32 MinRounds() const
		{
			int32 Least = MAX_int32;
			for (const FTrain& Train : Trains)
			{
				Least = FMath::Min(Least, Train.Rounds);
			}
			return Least;
		}
	};

	// The IB water line: In 1 and In 2 at one end, Out 1 and Out 2 at the other.
	inline void WaterLine(FWorld& World, int32& In1, int32& In2, int32& Out1, int32& Out2)
	{
		In1 = World.Add(TEXT("In1"), 0, 0, true);
		In2 = World.Add(TEXT("In2"), 0, 0, true);
		Out1 = World.Add(TEXT("Out1"), 1, 1, false);
		Out2 = World.Add(TEXT("Out2"), 1, 1, false);
	}
}

using namespace STLineSim;

// Three trains on the water line, two services on In 1 and one on In 2, two of them sharing Out 1: the free station
// walks round (the harmonic drive) and no train meets another.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTLineWaterThreeTest, "SmartTrains.Lines.WaterThreeTrains", LineTestFlags)
bool FSTLineWaterThreeTest::RunTest(const FString& Parameters)
{
	FWorld World;
	int32 In1, In2, Out1, Out2;
	WaterLine(World, In1, In2, Out1, Out2);
	World.AddTrain(TEXT("A"), {Out1, In1}, 1);
	World.AddTrain(TEXT("B"), {Out2, In1}, 0);
	World.AddTrain(TEXT("C"), {Out1, In2}, 0);
	World.Trains[2].At = In2;
	World.Trains[2].Leg = 1;
	World.Run(4 * 3600.0);
	AddInfo(World.Report());
	TestFalse(TEXT("never stalls"), World.bStalled);
	TestEqual(TEXT("no train docks where another stands"), World.Collisions, 0);
	TestTrue(FString::Printf(TEXT("every train keeps going round (least %d rounds)"), World.MinRounds()), World.MinRounds() >= 20);
	return true;
}

// The same trains each driving to their own stops: two trains on one pair swap ends and stall the line (why the rule
// exists; Auto Trains alone can't pass them either).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTLineWaterNoRuleTest, "SmartTrains.Lines.WaterWithoutRule", LineTestFlags)
bool FSTLineWaterNoRuleTest::RunTest(const FString& Parameters)
{
	FWorld World;
	World.bRule = false;
	int32 In1, In2, Out1, Out2;
	WaterLine(World, In1, In2, Out1, Out2);
	World.AddTrain(TEXT("A"), {Out1, In1}, 1);
	World.AddTrain(TEXT("B"), {Out1, In1}, 0);
	World.AddTrain(TEXT("C"), {Out2, In2}, 0);
	World.Run(4 * 3600.0);
	AddInfo(World.Report());
	TestTrue(TEXT("stalls"), World.bStalled);
	return true;
}

// Two trains each with their own pair, and one train alone: both run.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTLineWaterPairsTest, "SmartTrains.Lines.WaterOwnPairs", LineTestFlags)
bool FSTLineWaterPairsTest::RunTest(const FString& Parameters)
{
	for (int32 Count = 1; Count <= 2; ++Count)
	{
		FWorld World;
		int32 In1, In2, Out1, Out2;
		WaterLine(World, In1, In2, Out1, Out2);
		World.AddTrain(TEXT("A"), {Out1, In1}, 0);
		if (Count == 2)
		{
			World.AddTrain(TEXT("B"), {Out2, In2}, 1);
		}
		World.Run(4 * 3600.0);
		AddInfo(World.Report());
		TestFalse(TEXT("never stalls"), World.bStalled);
		TestEqual(TEXT("no collisions"), World.Collisions, 0);
		TestTrue(FString::Printf(TEXT("%d trains keep going round (least %d rounds)"), Count, World.MinRounds()), World.MinRounds() >= 20);
	}
	return true;
}

// Four trains on four stations: every station holds a train that waits for another; no rule can move them. The rule
// keeps them standing in stations (and Smart Trains warns) rather than meeting on the line.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTLineWaterFullTest, "SmartTrains.Lines.WaterAsManyTrainsAsStations", LineTestFlags)
bool FSTLineWaterFullTest::RunTest(const FString& Parameters)
{
	FWorld World;
	int32 In1, In2, Out1, Out2;
	WaterLine(World, In1, In2, Out1, Out2);
	World.AddTrain(TEXT("A"), {Out1, In1}, 1);
	World.AddTrain(TEXT("B"), {Out2, In1}, 0);
	World.AddTrain(TEXT("C"), {Out1, In2}, 0);
	World.AddTrain(TEXT("D"), {Out2, In2}, 1);
	World.Trains[1].At = Out2;
	World.Trains[2].At = Out1;
	World.Trains[3].At = In2;
	World.Run(4 * 3600.0);
	AddInfo(World.Report());
	TestTrue(TEXT("stalls"), World.bStalled);
	TestEqual(TEXT("but no train docks where another stands"), World.Collisions, 0);
	return true;
}

// A ladder: five consumers and five suppliers of two items at the two ends of one line, eight trains (five on the first
// item, three on the second), long consumer waits.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTLineLadderTest, "SmartTrains.Lines.LadderEightTrains", LineTestFlags)
bool FSTLineLadderTest::RunTest(const FString& Parameters)
{
	FWorld World;
	World.ConsumerHold = 600.0;
	TArray<int32> Consumers;
	TArray<int32> Suppliers;
	for (int32 Index = 0; Index < 5; ++Index)
	{
		const int32 Kind = Index < 3 ? 0 : 2;
		Consumers.Add(World.Add(FString::Printf(TEXT("In%d"), Index + 1), 0, Kind, true));
		Suppliers.Add(World.Add(FString::Printf(TEXT("Out%d"), Index + 1), 1, Kind + 1, false));
	}
	// First item: In 1-3 from Out 1-3, five trains; second item: In 4-5 from Out 4-5, three trains.
	World.AddTrain(TEXT("A"), {Suppliers[0], Consumers[0]}, 1);
	World.AddTrain(TEXT("B"), {Suppliers[1], Consumers[0]}, 0);
	World.AddTrain(TEXT("C"), {Suppliers[2], Consumers[1]}, 1);
	World.AddTrain(TEXT("D"), {Suppliers[0], Consumers[2]}, 0);
	World.AddTrain(TEXT("E"), {Suppliers[1], Consumers[2]}, 1);
	World.AddTrain(TEXT("F"), {Suppliers[3], Consumers[3]}, 1);
	World.AddTrain(TEXT("G"), {Suppliers[4], Consumers[3]}, 0);
	World.AddTrain(TEXT("H"), {Suppliers[3], Consumers[4]}, 0);
	// Start where no two stand together.
	TArray<int32> Starts = {Consumers[0], Suppliers[1], Consumers[1], Suppliers[0], Consumers[2], Consumers[3], Suppliers[4], Suppliers[3]};
	for (int32 Index = 0; Index < World.Trains.Num(); ++Index)
	{
		FTrain& Train = World.Trains[Index];
		Train.At = Starts[Index];
		Train.Leg = Train.Route.IndexOfByKey(Starts[Index]) != INDEX_NONE ? Train.Route.IndexOfByKey(Starts[Index]) : Train.Leg;
	}
	World.Run(4 * 3600.0);
	AddInfo(World.Report());
	TestFalse(TEXT("never stalls"), World.bStalled);
	TestEqual(TEXT("no collisions"), World.Collisions, 0);
	TestTrue(FString::Printf(TEXT("every train keeps going round (least %d rounds)"), World.MinRounds()), World.MinRounds() >= 10);
	return true;
}

#endif
