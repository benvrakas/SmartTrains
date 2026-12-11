#pragma once

#include "CoreMinimal.h"
#include "STTypes.h"

class AFGBuildableTrainPlatformCargo;
class AFGTrain;
class AFGTrainStationIdentifier;

// The service plan's model (Docs/Architecture.md, "Services"): what stations supply and demand, the flows of items
// between them, and the services that carry the flows. Rates are in car loads per minute.

// One platform a service gives a car: a Demand platform of one of its consumers, with the cargo it takes (several items:
// a sushi group) and how much of each item its factory uses at most.
struct FSTServiceSlot
{
	TWeakObjectPtr<AFGTrainStationIdentifier> Station;
	// Its platform's position from the station (0 = next to it).
	int32 Index = INDEX_NONE;
	TWeakObjectPtr<AFGBuildableTrainPlatformCargo> Platform;
	FSTCargo Cargo;
	// Per item of Cargo, in its order.
	TArray<double> ItemRates;
	// The items' rates together, at most what its platform's belts or pipes carry.
	double Rate = 0.0;
	bool bFluid = false;
	// Its platform's priority, and the one it runs at: at least that of every slot the factory it feeds supplies by train
	// (Docs/Architecture.md, "Priority"). RaisedBy: the station of the slot that raised it.
	ESTPriority Priority = ESTPriority::Medium;
	ESTPriority Effective = ESTPriority::Medium;
	TWeakObjectPtr<AFGTrainStationIdentifier> RaisedBy;
	// What its service carries for it: what its suppliers can give of what its flows take (FSTServiceSource::Taken, at
	// each supplier's share when taken beyond its rate). [car loads/min]
	double Flow = 0.0;

	// "Runs as High: raised by downstream ...", or empty when it runs at its own priority.
	FString DescribeRaise() const;
};

// How the factory behind a station takes part in the rail network, from its last factory scan (Docs/Architecture.md,
// "Relays").
struct FSTFactoryLinks
{
	// Behind its Supply platforms: the Demand platforms upstream of the machines filling them (what trains bring that
	// factory), and what that factory uses up on site ("generators", "a sink", a platform with no Smart Trains
	// setting). bSupplySure: the walk was complete and found no other train platform upstream.
	TArray<TWeakObjectPtr<AFGBuildableTrainPlatformCargo>> Inputs;
	TArray<FString> SupplyUses;
	bool bSupplySure = false;
	// Behind its Demand platforms: the Supply platforms downstream of the machines they feed (what trains take from that
	// factory), and what uses its items up on site. bDemandSure: the walk was complete.
	TArray<TWeakObjectPtr<AFGBuildableTrainPlatformCargo>> Outputs;
	TArray<FString> DemandUses;
	bool bDemandSure = false;
};

// What a station supplies of one cargo from its Supply platforms set to exactly it, and how much of it the flows take.
struct FSTSupplier
{
	TWeakObjectPtr<AFGTrainStationIdentifier> Station;
	FSTCargo Cargo;
	// What its factory makes at most, its items together within its platforms' belts or pipes; below 0 when any item's
	// rate isn't known (it counts as having enough).
	double Most = -1.0;
	// Per item of Cargo, in its order; 0 when not known.
	TArray<double> ItemMost;
	// Share of its machines that can make its items now, in steps of a quarter, by the items' rates (Docs/Architecture.md,
	// "Supply now"), and why the others stand.
	double Running = 1.0;
	FString StopWhy;
	// What the flows may take: Most times Running; below 0 when not known.
	double Rate = -1.0;
	double Taken = 0.0;
	// Car loads trains bring its factory per car load it ships, 0 when its factory takes nothing by train or runs anyway
	// for an on-site use: flows take from lower scores first, then nearer (Docs/Architecture.md, "Relays"). ScoreWhy
	// says why, for readouts.
	double Score = 0.0;
	FString ScoreWhy;
};

// A station's Demand platforms: a slot per platform in platform order, and how much its factory takes.
struct FSTDemand
{
	TWeakObjectPtr<AFGTrainStationIdentifier> Station;
	TArray<FSTServiceSlot> Slots;
	// Its busiest slot's rate: one train brings one car per slot per round.
	double Rate = 0.0;
	// A slot's rate is known from the factory scan or the platform's machines.
	bool bRateKnown = false;
	// Share of its full rate its factory runs at: below 1 only for a relay, whose items go on to Supply platforms and
	// nowhere else, when services take only that share of its output (Docs/Architecture.md, "Relays"). Its flows count
	// only that share. RunWhy says why when below 1.
	double RunLevel = 1.0;
	FString RunWhy;
	// Names of its cargos no supplier on its rail network gives.
	TArray<FString> Missing;
	// Share of its machines that want input now (powered, running, output not backed up), averaged over a few minutes.
	double Use = 1.0;
};

// A demand's slot's cargo taken from a supplier, and how much.
struct FSTFlow
{
	FSTCargo Cargo;
	// Indexes into the plan's suppliers and demands, and the slot of that demand it is for.
	int32 Supplier = INDEX_NONE;
	int32 Demand = INDEX_NONE;
	int32 Slot = INDEX_NONE;
	double Taken = 0.0;
	// Its supplier is reached from the demand's station only by backing out of a station or arriving from its far end.
	bool bPushPull = false;
};

// Where a service takes one of its cargos: the flow (index into the plan's flows), its supplier and rate, and the slot
// (index into the service's Slots) it is for.
struct FSTServiceSource
{
	FSTCargo Cargo;
	int32 Supplier = INDEX_NONE;
	double Taken = 0.0;
	int32 Slot = INDEX_NONE;
	int32 Flow = INDEX_NONE;
};

// A service (Docs/Architecture.md, "Services"): the cars a train runs on it, where each loads and unloads, what it
// needs and its trains. A consumer's flows make its service; services that need fewer trains together merge into one
// (Docs/Architecture.md, "Merging services").
struct FSTService
{
	// Its consumer stations, one unless merged (FSTLoopKey).
	TArray<TWeakObjectPtr<AFGTrainStationIdentifier>> Pulls;
	// A slot per Demand platform of its consumers: a car each, and one car for slots at one position that take the
	// same cargo (a shared car, which unloads at each of them).
	TArray<FSTServiceSlot> Slots;
	// The flows it carries: the suppliers each slot's cargo is loaded at, nearest with spare rate first.
	TArray<FSTServiceSource> Sources;
	// Its busiest car's rate: one train brings each car once per round.
	double Rate = 0.0;
	bool bRateKnown = false;
	// Its consumers' lowest run level, and why it is below 1 (FSTDemand).
	double RunLevel = 1.0;
	FString RunWhy;
	// The station its trains stand at between rounds (Docs/Architecture.md, "Leaving the anchor"), its other stations
	// in the order of the shortest round from it, and that round's time with the stays. [s]
	TWeakObjectPtr<AFGTrainStationIdentifier> Anchor;
	TArray<TWeakObjectPtr<AFGTrainStationIdentifier>> Round;
	double RoundTrip = 0.0;
	// Some cargo's suppliers are reached only by backing out of a station or arriving from its far end, so only push-pull
	// trains serve it.
	bool bPushPullOnly = false;
	// Its busiest car's flow (FSTServiceSlot::Flow, a shared car's slots together), and that times the round trip: its
	// share of all trains is its share of Need.
	double Flow = 0.0;
	double Need = 0.0;
	// Share of what its flows take that its suppliers can give (they make less, or serve other services too).
	double Supply = 1.0;
	// The highest priority its slots run at (FSTServiceSlot::Effective).
	ESTPriority Priority = ESTPriority::Medium;
	// Trains it should have, and the trains on it now.
	int32 Target = 0;
	TArray<TWeakObjectPtr<AFGTrain>> Trains;
	// Names of its cargos no supplier on its rail network gives, so their cars run empty.
	TArray<FString> Missing;
	// Why it gets no train, empty when it has trains or nothing is wrong; Cause the same in a few words for the monitor's
	// row ("no train fits its cars"). ModelProblem and ModelCause: as the model found them, before the split adds its own.
	FString Problem;
	FString Cause;
	FString ModelProblem;
	FString ModelCause;
	// Share of its machines that want input now (its consumers' most).
	double Use = 1.0;
	// Why no train fits it, from the first train whose cars line up with its slots; empty otherwise (FitsService).
	FString FitWhy;
	// Trains it needs running for that use (at least one); the rest of its trains wait at depot signals. A merged
	// service keeps all its trains running.
	int32 Wanted = 0;
	// Its trains waiting at a depot signal or on their way there.
	int32 AtDepot = 0;

	// The key trains keep it by.
	FSTLoopKey GetKey() const;
	// Whether Key names this service: the same consumers, in any order.
	bool Matches(const FSTLoopKey& Key) const;
	// Where its trains stand between rounds (Anchor), else its first consumer; null if gone. It is a train's last stop on
	// the service.
	AFGTrainStationIdentifier* GetAnchor() const;
	// Its consumers that still exist.
	TArray<AFGTrainStationIdentifier*> GetConsumers() const;
	// Whether Station is one of its consumers.
	bool HasConsumer(const AFGTrainStationIdentifier* Station) const;
	// Its consumers' names, "A + B".
	FString GetName() const;
	// Stays the same for the same consumers while they exist, in any order (the split's inputs and rates).
	FString GetId() const;
	// Its slots, "P1 Iron Plate | P2 Sushi: Screw + 1" (merged: "A P1 Iron Plate | B P2 Wire").
	FString DescribePattern() const;
	// Why it runs above its platforms' own priorities (FSTServiceSlot::DescribeRaise), or empty.
	FString DescribeRaise() const;
};
