#pragma once

#include "CoreMinimal.h"

// The arithmetic of the service plan (Docs/Architecture.md, "Services"), apart from the game so the tests can reach it.
namespace STServiceMath
{
	// Whole trains per weight in proportion to the weights, by largest remainder. With at least as many trains as
	// positive weights, every positive weight gets at least one; with fewer, the largest weights get one each. Weights
	// of 0 or less get none. Ties go to the larger weight, then to the lower index.
	TArray<int32> Split(const TArray<double>& Weights, int32 Trains);

	// Whole trains per consumer by priority (Tiers: 0 Low, 1 Medium, 2 High). A consumer's full need is its need
	// rounded up, at least one and at most Caps (the trains that fit it). The tiers take turns from High down: a tier
	// whose full needs the trains left cover gets them; otherwise it splits what is left in proportion to its full
	// needs (Split) and the lower tiers get none. Trains left once every tier has its full need go by need to consumers
	// below their cap. Needs of 0 or less get none.
	TArray<int32> SplitByPriority(const TArray<double>& Needs, const TArray<uint8>& Tiers, const TArray<int32>& Caps, int32 Trains);

	// A supplier's offer of one item: how far it is, how much of its rate is still free (below 0: not known, it counts
	// as having enough), and its score (FSTSupplier::Score: car loads trains bring its factory per car load it ships).
	struct FOffer
	{
		double Distance = 0.0;
		double Spare = -1.0;
		double Score = 0.0;
	};

	// Takes Need from the offers in order of score, then distance: the first with spare rate, then the next for the
	// rest; an offer whose spare isn't known takes all that is left. What no offer has room for goes to the first offer
	// anyway; a sliver left (at most SliverShare of Need) to the offer already giving most, so it adds no stop. Returns
	// the amount taken from each offer, in Offers' order, and lowers their Spare.
	TArray<double> Allocate(double Need, TArray<FOffer>& Offers);
	// Share of a need too small to make another supplier a stop (rounding, a supplier making a hair less).
	constexpr double SliverShare = 0.01;

	// Leaving the anchor (Docs/Architecture.md, "Leaving the anchor"): whether a service train standing at its anchor goes
	// now. Stay; Needed: another train needs the station; Short: a consumer runs short of what its round brings; Round:
	// its round has enough to do.
	enum class EAnchorExit : uint8
	{
		Stay,
		Needed,
		Short,
		Round,
	};
	// Another train needing the station sends it at once. A consumer on its round running short (bShort) sends it once
	// the round moves Share of a full load of the short items (ShortMoves of ShortFull). Otherwise it stays while cargo
	// can still move at the anchor (bAnchorWork) and until the cars loading there are full (bLoadsFull), then goes once
	// the round moves Share of a full load (Moves of Full).
	EAnchorExit DecideAnchorExit(bool bNeeded, bool bShort, int64 ShortMoves, int64 ShortFull, bool bAnchorWork, bool bLoadsFull, int64 Moves, int64 Full,
		double Share);

	// Merging services (Docs/Architecture.md, "Merging services"). A service's car: the platform position it stands at
	// (from its consumer station), its items (an id: cars at one position with the same id are one shared car) and what
	// it carries. [car loads/min]
	struct FMergeCar
	{
		int32 Position = INDEX_NONE;
		int32 Items = INDEX_NONE;
		double Rate = 0.0;
	};
	// A service as merging sees it: its stations (ids), its cars, its rail network, whether only push-pull trains serve
	// it, and its round trip. [s]
	struct FMergePart
	{
		TArray<int32> Stations;
		TArray<FMergeCar> Cars;
		int32 Network = 0;
		bool bBothEnds = false;
		double Seconds = 0.0;
	};
	// At most this many stations, and a round of at most this long or the longer part's. [s]
	constexpr int32 MergeStations = 5;
	constexpr double MergeSeconds = 1800.0;
	// Merging must save at least this many trains, or more than none for a merge the last plan had.
	constexpr double MergeSaving = 0.25;
	// The trains a need takes: none for no need, else at least one.
	double TrainsFor(double Need);
	// The need of cars on a round of Seconds: the busiest car's rate times the round trip.
	double NeedOf(const TArray<FMergeCar>& Cars, double Seconds);
	// A and B's cars on one train: a car each, and one shared car where both have a car at one position with the same
	// items. False when they have cars at one position with other items.
	bool CombineCars(const TArray<FMergeCar>& A, const TArray<FMergeCar>& B, TArray<FMergeCar>& OutCars);
	// Merges Parts greedily, the biggest saving first, until no two save enough. Two merge when they are on one network,
	// CombineCars takes their cars, they have at most MergeStations stations together and a round (RoundSeconds) no
	// longer than MergeSeconds or the longer part's, and the trains they take apart less together (TrainsFor) is at least
	// MergeSaving (above 0 when Kept, the last plan's merge) and Fits says a train fits them. Kept and Fits get the
	// parts' indexes. Returns the groups of Parts' indexes, each part in one.
	TArray<TArray<int32>> MergeParts(const TArray<FMergePart>& Parts, TFunctionRef<double(const FMergePart& Part)> RoundSeconds,
		TFunctionRef<bool(const TArray<int32>& Group)> Kept, TFunctionRef<bool(const TArray<int32>& Group)> Fits);

	// Whether a consumer platform holding OnPlatform runs dry before a train leaving now is back in Seconds; its factory
	// takes at most PerSecond from it (below 0: not known). An empty platform always runs short.
	bool IsRunningShort(double OnPlatform, double PerSecond, double Seconds);

	// The order of a service's pickups (Docs/Architecture.md, "A train's service"). Seconds[From][To] is the travel time
	// between two of its stations, index 0 the consumer and 1 to N the pickups; below 0 means no known way. Returns the
	// pickups (1 to N) in the order of the shortest round from the consumer through all of them and back: every order up
	// to ExactPickups pickups, else each next the nearest. A leg with no known way counts as NoWaySeconds.
	constexpr int32 ExactPickups = 8;
	constexpr double NoWaySeconds = 1.0e7;
	TArray<int32> OrderRound(const TArray<TArray<double>>& Seconds);
	// The time of that round, the stays left out. [s]
	double RoundSeconds(const TArray<TArray<double>>& Seconds, const TArray<int32>& Order);

	// Skipping a stop (Docs/Architecture.md, "Skipping a stop"): whether a car holding Held needs no more to fill its
	// consumer platform when it arrives in Seconds. The platform holds PlatformHeld of PlatformCapacity and its
	// factory takes at most PerSecond from it (below 0: not known, so the platform may be empty by then).
	bool IsPickupCovered(double Held, double PlatformCapacity, double PlatformHeld, double PerSecond, double Seconds);

	// One line (Docs/Architecture.md, "One line"): whether two trains going between two stations opposite ways have no
	// place to pass: There and Back, the tracks of the ways from the one to the other and back, are the same tracks once
	// the stations' own (Own) are left out. False when either way is empty.
	bool IsOneLine(const TArray<const void*>& There, const TArray<const void*>& Back, const TSet<const void*>& Own);

	// The stop a train leaving for one of Candidates (its own first) takes: the first that is free (Free) and that no
	// train waiting longer for it wants (WantedEarlier); INDEX_NONE to stay where it is.
	int32 PickFreeStop(const TArray<bool>& Free, const TArray<bool>& WantedEarlier);

	// Upstream priority (Docs/Architecture.md, "Priority"): one slot feeding another, From's cargo going to the factory
	// whose output To takes.
	struct FFeed
	{
		int32 From = INDEX_NONE;
		int32 To = INDEX_NONE;
	};
	// Raises each slot's level (Levels: its own on the way in) to the level of every slot it feeds, until nothing rises.
	// Returns for each slot the slot whose level it took last, INDEX_NONE if it keeps its own.
	TArray<int32> RaiseLevels(TArray<uint8>& Levels, const TArray<FFeed>& Feeds);
}
