// Automation tests for the service plan's arithmetic (Docs/Testing.md, "Automated tests").
// Run in the editor: sfmod test SmartTrains, or "Automation RunTests SmartTrains" in its console.

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "STServiceMath.h"

namespace
{
	constexpr EAutomationTestFlags ServiceTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;

	int32 Sum(const TArray<int32>& Values)
	{
		int32 Total = 0;
		for (const int32 Value : Values)
		{
			Total += Value;
		}
		return Total;
	}
}

// Trains split in proportion to need by largest remainder, and every train is given out.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTServiceSplitTest, "SmartTrains.Services.Split", ServiceTestFlags)
bool FSTServiceSplitTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("1x and 2x with 3 trains"), STServiceMath::Split({1.0, 2.0}, 3), TArray<int32>({1, 2}));
	TestEqual(TEXT("1x and 2x with 6 trains"), STServiceMath::Split({1.0, 2.0}, 6), TArray<int32>({2, 4}));
	TestEqual(TEXT("1x and 2x with 4 trains: the remainder to the larger"), STServiceMath::Split({1.0, 2.0}, 4), TArray<int32>({1, 3}));
	TestEqual(TEXT("three equal with 7 trains: the extra one to the first"), STServiceMath::Split({1.0, 1.0, 1.0}, 7), TArray<int32>({3, 2, 2}));
	const TArray<int32> Uneven = STServiceMath::Split({0.7, 2.9, 1.3, 5.1}, 23);
	TestEqual(TEXT("every train given out"), Sum(Uneven), 23);
	TestTrue(TEXT("larger need, at least as many trains"), Uneven[3] >= Uneven[1] && Uneven[1] >= Uneven[2] && Uneven[2] >= Uneven[0]);
	TestEqual(TEXT("no need, no train"), STServiceMath::Split({0.0, 3.0}, 5), TArray<int32>({0, 5}));
	TestEqual(TEXT("no trains"), STServiceMath::Split({1.0, 2.0}, 0), TArray<int32>({0, 0}));
	TestEqual(TEXT("no consumers"), STServiceMath::Split({}, 4), TArray<int32>());
	// With enough trains every consumer with a need has one, however small its share.
	TestEqual(TEXT("a tiny need still gets one"), STServiceMath::Split({0.01, 10.0}, 3), TArray<int32>({1, 2}));
	return true;
}

// Upstream priority: a slot runs at least at the level of every slot it feeds, down a chain, and a cycle ends.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTServiceRaiseTest, "SmartTrains.Services.RaiseLevels", ServiceTestFlags)
bool FSTServiceRaiseTest::RunTest(const FString& Parameters)
{
	TArray<uint8> Chain = {1, 1, 2};
	TestEqual(TEXT("a chain: each raised by the slot it feeds"), STServiceMath::RaiseLevels(Chain, {{0, 1}, {1, 2}}), TArray<int32>({1, 2, INDEX_NONE}));
	TestEqual(TEXT("a chain: all High"), Chain, TArray<uint8>({2, 2, 2}));
	TArray<uint8> Reversed = {1, 1, 2};
	STServiceMath::RaiseLevels(Reversed, {{1, 2}, {0, 1}});
	TestEqual(TEXT("feeds listed downstream first settle the same"), Reversed, TArray<uint8>({2, 2, 2}));
	TArray<uint8> LowInput = {0, 2, 1};
	TestEqual(TEXT("a Low input feeding a Medium slot: raised; a High input keeps its own"), STServiceMath::RaiseLevels(LowInput, {{0, 2}, {1, 2}}),
		TArray<int32>({2, INDEX_NONE, INDEX_NONE}));
	TestEqual(TEXT("a Low input feeding a Medium slot runs as Medium"), LowInput, TArray<uint8>({1, 2, 1}));
	TArray<uint8> TwoFed = {0, 1, 2};
	TestEqual(TEXT("feeding two: the higher raises it"), STServiceMath::RaiseLevels(TwoFed, {{0, 1}, {0, 2}}), TArray<int32>({2, INDEX_NONE, INDEX_NONE}));
	TestEqual(TEXT("feeding two: it runs at the higher"), TwoFed, TArray<uint8>({2, 1, 2}));
	TArray<uint8> Cycle = {0, 1};
	STServiceMath::RaiseLevels(Cycle, {{0, 1}, {1, 0}});
	TestEqual(TEXT("a cycle ends at its highest"), Cycle, TArray<uint8>({1, 1}));
	TArray<uint8> Alone = {0, 2};
	TestEqual(TEXT("no feeds: nothing raised"), STServiceMath::RaiseLevels(Alone, {}), TArray<int32>({INDEX_NONE, INDEX_NONE}));
	TestEqual(TEXT("no feeds: own levels"), Alone, TArray<uint8>({0, 2}));
	return true;
}

// Priority: High takes trains up to its full need first, Medium shares what is left, Low waits for both.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTServicePriorityTest, "SmartTrains.Services.Priority", ServiceTestFlags)
bool FSTServicePriorityTest::RunTest(const FString& Parameters)
{
	const TArray<int32> NoCap = {99, 99, 99};
	TestEqual(TEXT("High takes every train while short of its full need"), STServiceMath::SplitByPriority({5.0, 2.0, 1.0}, {2, 1, 1}, NoCap, 4), TArray<int32>({4, 0, 0}));
	TestEqual(TEXT("High full, Medium shares the rest by full need"), STServiceMath::SplitByPriority({5.0, 2.0, 1.0}, {2, 1, 1}, NoCap, 8), TArray<int32>({5, 2, 1}));
	TestEqual(TEXT("Low waits for Medium's full need"), STServiceMath::SplitByPriority({2.0, 2.0}, {1, 0}, {99, 99}, 2), TArray<int32>({2, 0}));
	TestEqual(TEXT("Low gets what Medium leaves"), STServiceMath::SplitByPriority({2.0, 2.0}, {1, 0}, {99, 99}, 3), TArray<int32>({2, 1}));
	TestEqual(TEXT("a full need is capped by the trains that fit"), STServiceMath::SplitByPriority({5.0, 2.0}, {2, 1}, {2, 99}, 4), TArray<int32>({2, 2}));
	TestEqual(TEXT("all full: the rest by need"), STServiceMath::SplitByPriority({1.0, 3.0}, {1, 1}, {99, 99}, 8), TArray<int32>({2, 6}));
	TestEqual(TEXT("a need just over a whole train rounds down"), STServiceMath::SplitByPriority({2.03}, {2}, {99}, 2), TArray<int32>({2}));
	TestEqual(TEXT("no need, no train"), STServiceMath::SplitByPriority({0.0, 3.0}, {2, 1}, {99, 99}, 3), TArray<int32>({0, 3}));
	const TArray<int32> Medium = STServiceMath::SplitByPriority({0.7, 2.9, 1.3, 5.1}, {1, 1, 1, 1}, {99, 99, 99, 99}, 23);
	TestEqual(TEXT("all Medium: every train given out"), Sum(Medium), 23);
	return true;
}

// With fewer trains than consumers, the consumers with the smallest needs go unserved.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTServiceUnservedTest, "SmartTrains.Services.Unserved", ServiceTestFlags)
bool FSTServiceUnservedTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("two trains, three consumers"), STServiceMath::Split({1.0, 3.0, 2.0}, 2), TArray<int32>({0, 1, 1}));
	TestEqual(TEXT("one train: the largest need"), STServiceMath::Split({1.0, 3.0, 2.0}, 1), TArray<int32>({0, 1, 0}));
	TestEqual(TEXT("ties: the lower index"), STServiceMath::Split({2.0, 2.0, 2.0}, 2), TArray<int32>({1, 1, 0}));
	return true;
}

// A consumer takes its item from the nearest supplier with spare rate, then the next nearest.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTServiceSupplierTest, "SmartTrains.Services.Suppliers", ServiceTestFlags)
bool FSTServiceSupplierTest::RunTest(const FString& Parameters)
{
	{
		TArray<STServiceMath::FOffer> Offers = {{300.0, 5.0}, {100.0, 2.0}, {200.0, 10.0}};
		const TArray<double> Taken = STServiceMath::Allocate(6.0, Offers);
		TestEqual(TEXT("nearest first, all it has"), Taken[1], 2.0);
		TestEqual(TEXT("next nearest the rest"), Taken[2], 4.0);
		TestEqual(TEXT("the farthest none"), Taken[0], 0.0);
		TestEqual(TEXT("spare lowered"), Offers[2].Spare, 6.0);
	}
	{
		TArray<STServiceMath::FOffer> Offers = {{100.0, 1.0}, {200.0, -1.0}};
		const TArray<double> Taken = STServiceMath::Allocate(5.0, Offers);
		TestEqual(TEXT("a supplier of unknown rate takes all that is left"), Taken[1], 4.0);
	}
	{
		TArray<STServiceMath::FOffer> Offers = {{100.0, 1.0}, {200.0, 1.0}};
		const TArray<double> Taken = STServiceMath::Allocate(5.0, Offers);
		TestEqual(TEXT("not enough anywhere: the nearest takes the rest"), Taken[0], 4.0);
		TestEqual(TEXT("the other gives what it has"), Taken[1], 1.0);
	}
	{
		TArray<STServiceMath::FOffer> Offers = {{100.0, 0.0}, {200.0, 3.0}};
		const TArray<double> Taken = STServiceMath::Allocate(2.0, Offers);
		TestEqual(TEXT("a supplier with no spare is passed over"), Taken[0], 0.0);
		TestEqual(TEXT("the next one gives it"), Taken[1], 2.0);
	}
	{
		// A relay next door (score 0.8), a ground-fed source far away (0) and another relay with a lower score.
		TArray<STServiceMath::FOffer> Offers = {{60.0, 5.0, 0.8}, {600.0, 3.0, 0.0}, {300.0, 5.0, 0.5}};
		const TArray<double> Taken = STServiceMath::Allocate(6.0, Offers);
		TestEqual(TEXT("the source fed without trains first, however far"), Taken[1], 3.0);
		TestEqual(TEXT("then the relay with the lower score"), Taken[2], 3.0);
		TestEqual(TEXT("the relay with the highest score none"), Taken[0], 0.0);
	}
	{
		TArray<STServiceMath::FOffer> Offers = {{300.0, 1.0, 0.0}, {100.0, 1.0, 0.0}, {50.0, 9.0, 1.0}};
		const TArray<double> Taken = STServiceMath::Allocate(1.5, Offers);
		TestEqual(TEXT("equal scores: the nearest first"), Taken[1], 1.0);
		TestEqual(TEXT("then the next nearest of that score"), Taken[0], 0.5);
	}
	{
		TArray<STServiceMath::FOffer> Offers = {{50.0, 1.0, 1.0}, {500.0, 1.0, 0.0}};
		const TArray<double> Taken = STServiceMath::Allocate(4.0, Offers);
		TestEqual(TEXT("not enough anywhere: the lowest score takes the rest"), Taken[1], 3.0);
	}
	return true;
}

// Leaving the anchor, a consumer: a train needed elsewhere goes at once; otherwise it unloads what fits, then waits for half a load.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTLoopConsumerExitTest, "SmartTrains.Services.ConsumerExit", ServiceTestFlags)
bool FSTLoopConsumerExitTest::RunTest(const FString& Parameters)
{
	using STServiceMath::EAnchorExit;
	auto Decide = [](bool bNeeded, bool bTakesMore, int64 Have, int64 Planned) { return STServiceMath::DecideConsumerExit(bNeeded, bTakesMore, Have, Planned, false, 0, 0, 0.5); };
	auto DecideShort = [](bool bTakesMore, int64 ShortHave, int64 ShortPlanned) { return STServiceMath::DecideConsumerExit(false, bTakesMore, 0, 100, true, ShortHave, ShortPlanned, 0.5); };
	TestTrue(TEXT("a full train at a full consumer stays"), Decide(false, false, 0, 100) == EAnchorExit::Stay);
	TestTrue(TEXT("an emptied train stays while its suppliers hold under half a load"), Decide(false, false, 49, 100) == EAnchorExit::Stay);
	TestTrue(TEXT("an emptied train goes at half a load"), Decide(false, false, 50, 100) == EAnchorExit::Round);
	TestTrue(TEXT("a train the consumer still takes from stays, however much supply waits"), Decide(false, true, 100, 100) == EAnchorExit::Stay);
	TestTrue(TEXT("a train another needs goes, even mid-unload"), Decide(true, true, 0, 100) == EAnchorExit::Needed);
	TestTrue(TEXT("a train another needs goes, even full"), Decide(true, false, 0, 100) == EAnchorExit::Needed);
	TestTrue(TEXT("a service that loads nothing doesn't wait"), Decide(false, false, 0, 0) == EAnchorExit::Round);
	TestTrue(TEXT("a consumer running short sends it mid-unload once half a load of that item waits"), DecideShort(true, 50, 100) == EAnchorExit::Short);
	TestTrue(TEXT("a consumer running short keeps it while under half a load of that item waits"), DecideShort(true, 49, 100) == EAnchorExit::Stay);
	TestTrue(TEXT("a train another needs goes first, even when the consumer runs short"),
		STServiceMath::DecideConsumerExit(true, true, 0, 100, true, 100, 100, 0.5) == EAnchorExit::Needed);
	return true;
}

// Leaving the supplier: a push train loads until full, then goes once its consumers take half a load; a consumer running
// short of what it carries or a train needing the station sends it sooner.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTServiceSupplierExitTest, "SmartTrains.Services.SupplierExit", ServiceTestFlags)
bool FSTServiceSupplierExitTest::RunTest(const FString& Parameters)
{
	using STServiceMath::EAnchorExit;
	auto Decide = [](bool bGivesMore, bool bFull, int64 Taken) { return STServiceMath::DecideSupplierExit(false, false, 0, 0, bGivesMore, bFull, Taken, 100, 0.5); };
	auto DecideShort = [](int64 ShortHeld) { return STServiceMath::DecideSupplierExit(false, true, ShortHeld, 100, true, false, 0, 100, 0.5); };
	TestTrue(TEXT("a train the supplier still gives to stays"), Decide(true, false, 100) == EAnchorExit::Stay);
	TestTrue(TEXT("a train not yet full stays while the supplier has nothing for it"), Decide(false, false, 100) == EAnchorExit::Stay);
	TestTrue(TEXT("a full train stays while its consumers take under half a load"), Decide(false, true, 49) == EAnchorExit::Stay);
	TestTrue(TEXT("a full train goes once its consumers take half a load"), Decide(false, true, 50) == EAnchorExit::Round);
	TestTrue(TEXT("a consumer running short sends it with half a load of that item"), DecideShort(50) == EAnchorExit::Short);
	TestTrue(TEXT("a consumer running short keeps it while it holds under half a load of that item"), DecideShort(49) == EAnchorExit::Stay);
	TestTrue(TEXT("a train another needs goes, even loading"), STServiceMath::DecideSupplierExit(true, false, 0, 0, true, false, 0, 100, 0.5) == EAnchorExit::Needed);
	TestTrue(TEXT("a service that loads nothing doesn't wait"), STServiceMath::DecideSupplierExit(false, false, 0, 0, false, true, 0, 0, 0.5) == EAnchorExit::Round);
	return true;
}

// Running short: a consumer platform that runs dry before the train could be back.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTServiceRunningShortTest, "SmartTrains.Services.RunningShort", ServiceTestFlags)
bool FSTServiceRunningShortTest::RunTest(const FString& Parameters)
{
	TestTrue(TEXT("an empty platform runs short"), STServiceMath::IsRunningShort(0.0, -1.0, 600.0));
	TestFalse(TEXT("a stocked platform at an unknown rate doesn't"), STServiceMath::IsRunningShort(100.0, -1.0, 600.0));
	TestTrue(TEXT("a platform lasting 500 s runs short of a 600 s round trip"), STServiceMath::IsRunningShort(500.0, 1.0, 600.0));
	TestFalse(TEXT("a platform lasting 600 s doesn't"), STServiceMath::IsRunningShort(600.0, 1.0, 600.0));
	TestFalse(TEXT("a platform the factory doesn't draw from doesn't"), STServiceMath::IsRunningShort(1.0, 0.0, 600.0));
	return true;
}

// A service's pickups: the order of the shortest round, the way back to the consumer counted.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTServiceOrderRoundTest, "SmartTrains.Services.OrderRound", ServiceTestFlags)
bool FSTServiceOrderRoundTest::RunTest(const FString& Parameters)
{
	// Consumer 0; pickup 1 is nearest to it, but far from 2 and 3, which lie together on the far side.
	const TArray<TArray<double>> Seconds = {
		{0, 10, 40, 45},
		{10, 0, 60, 60},
		{40, 60, 0, 5},
		{45, 60, 5, 0},
	};
	const TArray<int32> Order = STServiceMath::OrderRound(Seconds);
	TestEqual(TEXT("three pickups"), Order.Num(), 3);
	TestEqual(TEXT("the shortest round"), STServiceMath::RoundSeconds(Seconds, Order), 10.0 + 60.0 + 5.0 + 40.0);
	TestTrue(TEXT("nearest-first would be longer"), STServiceMath::RoundSeconds(Seconds, {1, 2, 3}) > STServiceMath::RoundSeconds(Seconds, Order));
	// A pair with no known way is avoided while another order has a way.
	const TArray<TArray<double>> Blocked = {
		{0, 10, 10},
		{10, 0, -1},
		{10, 20, 0},
	};
	const TArray<int32> Around = STServiceMath::OrderRound(Blocked);
	TestTrue(TEXT("goes 2 then 1"), Around.Num() == 2 && Around[0] == 2 && Around[1] == 1);
	TestEqual(TEXT("one pickup"), STServiceMath::OrderRound({{0, 5}, {5, 0}}).Num(), 1);
	return true;
}

// Skipping a stop: a loading car must fill its consumer platform as it will be on arrival, at the factory's top rate.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTServicePickupCoveredTest, "SmartTrains.Services.PickupCovered", ServiceTestFlags)
bool FSTServicePickupCoveredTest::RunTest(const FString& Parameters)
{
	using STServiceMath::IsPickupCovered;
	TestTrue(TEXT("room 400 plus 10/s for 60 s needs 1000"), IsPickupCovered(1000, 2000, 1600, 10, 60));
	TestFalse(TEXT("999 is short of that"), IsPickupCovered(999, 2000, 1600, 10, 60));
	TestTrue(TEXT("never more than the whole platform"), IsPickupCovered(2000, 2000, 1600, 100, 600));
	TestFalse(TEXT("rate not known: the platform may be empty"), IsPickupCovered(1999, 2000, 1600, -1, 60));
	TestTrue(TEXT("rate not known, but the car fills the whole platform"), IsPickupCovered(2000, 2000, 1600, -1, 60));
	TestFalse(TEXT("an empty car is never enough"), IsPickupCovered(0, 2000, 2000, 0, 60));
	return true;
}

#endif
