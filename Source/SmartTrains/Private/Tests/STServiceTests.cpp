// Automation tests for the service plan's arithmetic (Docs/Testing.md, "Automated tests").
// Run in the editor: sfmod test SmartTrains, or "Automation RunTests SmartTrains" in its console.

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Algo/Reverse.h"
#include "Misc/AutomationTest.h"
#include "STServiceMath.h"
#include "STTypes.h"
#include "Tests/STTestItems.h"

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
	{
		// A consumer using all its supplier makes, short by a rounding hair: the next supplier doesn't become a stop.
		TArray<STServiceMath::FOffer> Offers = {{100.0, 1.4995}, {200.0, 5.0}};
		const TArray<double> Taken = STServiceMath::Allocate(1.5, Offers);
		TestEqual(TEXT("a sliver left stays with the supplier giving"), Taken[0], 1.5);
		TestEqual(TEXT("the next supplier gives nothing"), Taken[1], 0.0);
	}
	{
		TArray<STServiceMath::FOffer> Offers = {{100.0, 1.4}, {200.0, 5.0}};
		const TArray<double> Taken = STServiceMath::Allocate(1.5, Offers);
		TestTrue(TEXT("more than a sliver comes from the next supplier"), FMath::IsNearlyEqual(Taken[1], 0.1));
	}
	return true;
}

// Leaving the anchor: a train another needs goes at once, then one a consumer on its round is due for; otherwise it
// stays while cargo moves at the anchor, and goes once its round moves a full load, car by car.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTServiceAnchorExitTest, "SmartTrains.Services.AnchorExit", ServiceTestFlags)
bool FSTServiceAnchorExitTest::RunTest(const FString& Parameters)
{
	using STServiceMath::EAnchorExit;
	auto Decide = [](bool bWork, double Round) { return STServiceMath::DecideAnchorExit(false, false, bWork, Round); };
	TestTrue(TEXT("a train whose round would move under a full load stays"), Decide(false, 0.97) == EAnchorExit::Stay);
	TestTrue(TEXT("half a load is no longer enough"), Decide(false, 0.5) == EAnchorExit::Stay);
	TestTrue(TEXT("a train goes once its round moves a full load"), Decide(false, 0.98) == EAnchorExit::Full);
	TestTrue(TEXT("a train cargo still moves for stays, however much its round would move"), Decide(true, 1.0) == EAnchorExit::Stay);
	TestTrue(TEXT("a consumer due sends it with whatever its round brings, even mid-transfer"), STServiceMath::DecideAnchorExit(false, true, true, 0.1) == EAnchorExit::Due);
	TestTrue(TEXT("a train another needs goes first"), STServiceMath::DecideAnchorExit(true, true, true, 0.0) == EAnchorExit::Needed);
	TestTrue(TEXT("a service whose round moves nothing doesn't wait"), Decide(false, -1.0) == EAnchorExit::Full);
	// How long a consumer's platform lasts past the train's arrival.
	TestEqual(TEXT("1000 at 1/s, there in 300 s: 700 s to spare"), STServiceMath::SecondsToSpare(1000.0, 1.0, 300.0), 700.0);
	TestTrue(TEXT("one that runs out first has less than none"), STServiceMath::SecondsToSpare(100.0, 1.0, 300.0) < 0.0);
	TestTrue(TEXT("an empty platform is already out"), STServiceMath::SecondsToSpare(0.0, -1.0, 300.0) < 0.0);
	TestTrue(TEXT("a stocked platform with no known rate lasts"), STServiceMath::SecondsToSpare(10.0, -1.0, 300.0) > 1.0e9);
	return true;
}

namespace
{
	// A part with Stations, one car per (position, items, rate) and a round trip of Seconds.
	STServiceMath::FMergePart MakePart(const TArray<int32>& Stations, const TArray<STServiceMath::FMergeCar>& Cars, double Seconds)
	{
		STServiceMath::FMergePart Part;
		Part.Stations = Stations;
		Part.Cars = Cars;
		Part.Seconds = Seconds;
		return Part;
	}

	// Merges with nothing kept from a last plan, every merge fitting a train and a merged round of Round seconds (300 s
	// per station when below 0), unless given.
	TArray<TArray<int32>> Merge(const TArray<STServiceMath::FMergePart>& Parts, TFunction<bool(const TArray<int32>&)> Kept = nullptr,
		TFunction<bool(const TArray<int32>&)> Fits = nullptr, double Round = -1.0)
	{
		return STServiceMath::MergeParts(Parts, [Round](const STServiceMath::FMergePart& Part) { return Round >= 0.0 ? Round : 300.0 * Part.Stations.Num(); },
			[&Kept](const TArray<int32>& Group) { return Kept ? Kept(Group) : false; }, [&Fits](const TArray<int32>& Group) { return Fits ? Fits(Group) : true; });
	}

	// Whether Groups has a group of exactly Members (in any order).
	bool HasGroup(const TArray<TArray<int32>>& Groups, TArray<int32> Members)
	{
		Members.Sort();
		return Groups.ContainsByPredicate([&Members](TArray<int32> Group)
		{
			Group.Sort();
			return Group == Members;
		});
	}
}

// Merging services: two that run between the same stations with cars at other positions become one route that carries
// both ways; cars at one position with other items keep them apart; one car can carry the same item for two consumers
// when its suppliers give all they take.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTServiceMergeTest, "SmartTrains.Services.Merge", ServiceTestFlags)
bool FSTServiceMergeTest::RunTest(const FString& Parameters)
{
	using STServiceMath::FMergeCar;
	// S1 (station 0) unloads X from cars 1 and 3 and loads Y into cars 2 and 4; S2 (station 1) the reverse. Each service
	// needs 1.5 trains; merged, one route needs 1.5 for both.
	const TArray<STServiceMath::FMergePart> TwoWay = {MakePart({0, 1}, {{0, 0, 0.15}, {2, 0, 0.15}}, 600.0), MakePart({1, 0}, {{1, 1, 0.15}, {3, 1, 0.15}}, 600.0)};
	TestTrue(TEXT("S1 and S2 become one route"), HasGroup(Merge(TwoWay), {0, 1}));
	TestEqual(TEXT("it needs the trains of one"), STServiceMath::NeedOf({{0, 0, 0.15}, {1, 1, 0.15}, {2, 0, 0.15}, {3, 1, 0.15}}, 600.0), 1.5);
	// The same, but S2's cars stand at S1's positions with other items: no train carries both.
	const TArray<STServiceMath::FMergePart> Clash = {MakePart({0, 1}, {{0, 0, 0.15}}, 600.0), MakePart({1, 0}, {{0, 1, 0.15}}, 600.0)};
	TestEqual(TEXT("cars at one position with other items stay apart"), Merge(Clash).Num(), 2);
	// Two consumers (stations 0 and 1) of one supplier (station 2), each a car of X at position 0 needing a fifth of a
	// train: one shared car serves both, one train instead of two.
	const TArray<STServiceMath::FMergePart> Shared = {MakePart({0, 2}, {{0, 0, 0.03}}, 600.0), MakePart({1, 2}, {{0, 0, 0.03}}, 600.0)};
	TestTrue(TEXT("one shared car for two small consumers"), HasGroup(Merge(Shared), {0, 1}));
	TArray<FMergeCar> Cars;
	TestTrue(TEXT("the shared car carries both rates"), STServiceMath::CombineCars({{0, 0, 0.03}}, {{0, 0, 0.03}}, Cars) && Cars.Num() == 1 && FMath::IsNearlyEqual(Cars[0].Rate, 0.06));
	// Short of supply, the first consumer would empty the shared car: the two stay apart.
	const TArray<STServiceMath::FMergePart> Short = {MakePart({0, 2}, {{0, 0, 0.03, true}}, 600.0), MakePart({1, 2}, {{0, 0, 0.03}}, 600.0)};
	TestEqual(TEXT("no shared car when short of supply"), Merge(Short).Num(), 2);
	const TArray<STServiceMath::FMergePart> ShortApart = {MakePart({0, 1}, {{0, 0, 0.15, true}}, 600.0), MakePart({1, 0}, {{1, 1, 0.15, true}}, 600.0)};
	TestTrue(TEXT("short cars at their own positions still merge"), HasGroup(Merge(ShortApart), {0, 1}));
	// Busy consumers gain nothing: the shared car carries both rates over a longer round.
	const TArray<STServiceMath::FMergePart> Busy = {MakePart({0, 2}, {{0, 0, 0.3}}, 600.0), MakePart({1, 2}, {{0, 0, 0.3}}, 600.0)};
	TestEqual(TEXT("busy consumers stay apart"), Merge(Busy).Num(), 2);
	// A chain A -> B -> C -> A: each consumer fetches from the one before it, so one route runs all three.
	const TArray<STServiceMath::FMergePart> Chain = {MakePart({0, 2}, {{0, 0, 0.1}}, 600.0), MakePart({1, 0}, {{1, 1, 0.1}}, 600.0), MakePart({2, 1}, {{2, 2, 0.1}}, 600.0)};
	TestTrue(TEXT("a chain becomes one route"), HasGroup(Merge(Chain), {0, 1, 2}));
	// Too many stations, a round too long, other networks, no train that fits: no merge.
	const TArray<STServiceMath::FMergePart> Many = {MakePart({0, 1, 2}, {{0, 0, 0.05}}, 900.0), MakePart({3, 4, 5}, {{1, 1, 0.05}}, 900.0)};
	TestEqual(TEXT("at most five stations"), Merge(Many).Num(), 2);
	const TArray<STServiceMath::FMergePart> Long = {MakePart({0, 1}, {{0, 0, 0.05}}, 600.0), MakePart({2, 3}, {{1, 1, 0.05}}, 600.0)};
	TestEqual(TEXT("no round longer than 30 min or the longer part's"), Merge(Long, nullptr, nullptr, 1900.0).Num(), 2);
	TArray<STServiceMath::FMergePart> Apart = TwoWay;
	Apart[1].Network = 1;
	TestEqual(TEXT("other rail networks stay apart"), Merge(Apart).Num(), 2);
	TestEqual(TEXT("no train fits: no merge"), Merge(TwoWay, nullptr, [](const TArray<int32>&) { return false; }).Num(), 2);
	// A small saving (2.4 trains apart, 2.28 together) merges only what the last plan had merged.
	const TArray<STServiceMath::FMergePart> Small = {MakePart({0, 1}, {{0, 0, 0.12}}, 600.0), MakePart({1, 0}, {{1, 1, 0.12}}, 600.0)};
	TestEqual(TEXT("a tenth of a train saved isn't enough for a new merge"), Merge(Small, nullptr, nullptr, 1140.0).Num(), 2);
	TestTrue(TEXT("but keeps a merge the last plan had"), HasGroup(Merge(Small, [](const TArray<int32>&) { return true; }, nullptr, 1140.0), {0, 1}));
	TestEqual(TEXT("no need, no trains"), STServiceMath::TrainsFor(0.0), 0.0);
	TestEqual(TEXT("a small need takes a whole train"), STServiceMath::TrainsFor(0.2), 1.0);
	return true;
}

// Running short: a consumer platform that runs dry before the train could be back.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTServiceRunningShortTest, "SmartTrains.Services.RunningShort", ServiceTestFlags)
bool FSTServiceRunningShortTest::RunTest(const FString& Parameters)
{
	TestTrue(TEXT("an empty platform runs short"), STServiceMath::SecondsToSpare(0.0, -1.0, 600.0) < 0.0);
	TestFalse(TEXT("a stocked platform at an unknown rate doesn't"), STServiceMath::SecondsToSpare(100.0, -1.0, 600.0) < 0.0);
	TestTrue(TEXT("a platform lasting 500 s runs short of a 600 s round trip"), STServiceMath::SecondsToSpare(500.0, 1.0, 600.0) < 0.0);
	TestFalse(TEXT("a platform lasting 600 s doesn't"), STServiceMath::SecondsToSpare(600.0, 1.0, 600.0) < 0.0);
	TestFalse(TEXT("a platform the factory doesn't draw from doesn't"), STServiceMath::SecondsToSpare(1.0, 0.0, 600.0) < 0.0);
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

// Sushi groups (Docs/Architecture.md, "Cargo"): a set of items is one cargo whatever order its platforms list them in,
// so a hub's out platform supplies its in platform's seven items; a set with one item more or less, or one of its items
// alone, is another cargo.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTServiceSushiCargoTest, "SmartTrains.Services.SushiCargo", ServiceTestFlags)
bool FSTServiceSushiCargoTest::RunTest(const FString& Parameters)
{
	const TArray<UClass*> Seven = {USTTestSolid::StaticClass(), USTTestSolidB::StaticClass(), USTTestSolidC::StaticClass(), USTTestSolidD::StaticClass(),
		USTTestSolidE::StaticClass(), USTTestSolidF::StaticClass(), USTTestSolidG::StaticClass()};
	auto Rules = [](const TArray<UClass*>& Items)
	{
		TArray<FSTItemRule> Each;
		for (UClass* Item : Items)
		{
			FSTItemRule& Rule = Each.AddDefaulted_GetRef();
			Rule.Item = Item;
		}
		return Each;
	};
	TArray<UClass*> Reversed = Seven;
	Algo::Reverse(Reversed);
	const FSTCargo HubOut = FSTCargo::Of(Rules(Seven));
	const FSTCargo HubIn = FSTCargo::Of(Rules(Reversed));
	TestTrue(TEXT("seven items make a group"), HubOut.IsGroup() && HubOut.Items.Num() == 7);
	TestTrue(TEXT("the hub's out platform supplies its in platform's group, listed the other way round"), HubOut == HubIn);
	TestTrue(TEXT("the same group hashes alike"), GetTypeHash(HubOut) == GetTypeHash(HubIn));

	TArray<UClass*> Six = Seven;
	Six.Pop();
	TestTrue(TEXT("six of its items are another cargo"), FSTCargo::Of(Rules(Six)) != HubOut);
	TArray<UClass*> Eight = Seven;
	Eight.Add(USTTestFluid::StaticClass());
	TestTrue(TEXT("one item more is another cargo"), FSTCargo::Of(Rules(Eight)) != HubOut);
	const FSTCargo Alone = FSTCargo::Of(Seven[0]);
	TestTrue(TEXT("one of its items alone is another cargo"), Alone != HubOut && !Alone.IsGroup() && HubOut.Contains(Seven[0]));
	TestTrue(TEXT("one item set once is that item's cargo"), FSTCargo::Of(Rules({Seven[0]})) == Alone);
	TArray<FSTItemRule> WithAny = Rules(Seven);
	WithAny.Add(FSTItemRule());
	TestTrue(TEXT("an any-item rule adds nothing"), FSTCargo::Of(WithAny) == HubOut);
	TestTrue(TEXT("a doubled item counts once"), FSTCargo::Of(Rules({Seven[1], Seven[1]})) == FSTCargo::Of(Seven[1]));

	TestTrue(TEXT("a group is shown as one: Sushi, its first item, and how many more"), STNames::Cargo(HubOut).StartsWith(TEXT("Sushi: "))
		&& STNames::Cargo(HubOut).EndsWith(TEXT(" + 6")));
	TestEqual(TEXT("one item is shown by its name"), STNames::Cargo(Alone), STNames::Item(Seven[0]));
	TestEqual(TEXT("the client's name from the first item and the count is the same"), STNames::Cargo(HubOut.GetFirst(), 7), STNames::Cargo(HubOut));
	return true;
}

// A sushi group's rate in car loads: its items' use together, each over a car full of it (its stack size), within what
// the platform's belt carries.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSTServiceSushiRateTest, "SmartTrains.Services.SushiRate", ServiceTestFlags)
bool FSTServiceSushiRateTest::RunTest(const FString& Parameters)
{
	// Seven items in 32-slot cars, stacks 100, 500, 50, 200, 1000, 100 and 100.
	const TArray<double> Capacity = {3200.0, 16000.0, 1600.0, 6400.0, 32000.0, 3200.0, 3200.0};
	TArray<double> Each;
	{
		// A hub's factories could take 780/min of each (each item's own belt limit), but one 780/min belt feeds the platform.
		const TArray<double> Use = {780.0, 780.0, 780.0, 780.0, 780.0, 780.0, 780.0};
		const double CarLoads = STServiceMath::CarLoadsOfMix(Use, Capacity, 780.0, Each);
		double Expected = 0.0;
		for (const double Full : Capacity)
		{
			Expected += 780.0 / 7.0 / Full;
		}
		TestTrue(FString::Printf(TEXT("capped at the belt: %.4f car loads/min, expected %.4f"), CarLoads, Expected), FMath::IsNearlyEqual(CarLoads, Expected, 1e-9));
		TestTrue(TEXT("each item's share of the belt over a car full of it"), FMath::IsNearlyEqual(Each[2], 780.0 / 7.0 / 1600.0, 1e-12));
		const double Summed = 780.0 / 3200.0 + 780.0 / 16000.0 + 780.0 / 1600.0 + 780.0 / 6400.0 + 780.0 / 32000.0 + 780.0 / 3200.0 + 780.0 / 3200.0;
		TestTrue(TEXT("seven belts' worth summed would be far more"), CarLoads < Summed / 6.0);
	}
	{
		const TArray<double> Use = {60.0, 30.0, 0.0, 10.0, 0.0, 0.0, 20.0};
		const double CarLoads = STServiceMath::CarLoadsOfMix(Use, Capacity, 780.0, Each);
		TestTrue(TEXT("under the belt: the items' use as it is"), FMath::IsNearlyEqual(CarLoads, 60.0 / 3200.0 + 30.0 / 16000.0 + 10.0 / 6400.0 + 20.0 / 3200.0, 1e-12));
		TestEqual(TEXT("an item not used adds nothing"), Each[4], 0.0);
	}
	{
		const TArray<double> Use = {3200.0};
		TestTrue(TEXT("no belt known: not capped"), FMath::IsNearlyEqual(STServiceMath::CarLoadsOfMix(Use, {3200.0}, 0.0, Each), 1.0));
	}
	return true;
}

#endif
