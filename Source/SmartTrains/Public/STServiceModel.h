#pragma once

#include "CoreMinimal.h"
#include "STTypes.h"

class AFGBuildableTrainPlatformCargo;
class AFGTrain;
class AFGTrainStationIdentifier;

// The service plan's model (Docs/Architecture.md, "Services"): what stations supply and demand, the flows of items
// between them, and the services that carry the flows. Rates are in car loads per minute.

// One platform a service gives a car: a Demand platform of its consumer (pull), with the items it takes (several: an
// item group) and how much of each its factory uses at most; or a Push platform of its supplier (push), with the items
// it ships and how much of each the flows take from it.
struct FSTServiceSlot
{
	TWeakObjectPtr<AFGTrainStationIdentifier> Station;
	// Its platform's position from the station (0 = next to it).
	int32 Index = INDEX_NONE;
	TWeakObjectPtr<AFGBuildableTrainPlatformCargo> Platform;
	TArray<TWeakObjectPtr<UClass>> Items;
	TArray<double> ItemRates;
	// The items' rates together.
	double Rate = 0.0;
	bool bFluid = false;
	// Its platform's priority, and the one it runs at: at least that of every slot the factory it feeds supplies by train
	// (Docs/Architecture.md, "Priority"). RaisedBy: the station of the slot that raised it. A push slot has both from the
	// slots its items go to, the highest.
	ESTPriority Priority = ESTPriority::Medium;
	ESTPriority Effective = ESTPriority::Medium;
	TWeakObjectPtr<AFGTrainStationIdentifier> RaisedBy;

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

// What a station supplies of one item from its Pull or its Push platforms, and how much of it the flows take.
struct FSTSupplier
{
	TWeakObjectPtr<AFGTrainStationIdentifier> Station;
	TWeakObjectPtr<UClass> Item;
	// Push: the station's own push service carries what the flows take (Docs/Architecture.md, "Push and pull").
	ESTDistribution Distribution = ESTDistribution::Pull;
	// Its most rate; below 0 when not known (it counts as having enough).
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
	// Names of its items no supplier on its rail network gives.
	TArray<FString> Missing;
	// Share of its machines that want input now (powered, running, output not backed up), averaged over a few minutes.
	double Use = 1.0;
};

// One item of a demand's slot taken from a supplier, and how much.
struct FSTFlow
{
	TWeakObjectPtr<UClass> Item;
	// Indexes into the plan's suppliers and demands, and the slot of that demand it is for.
	int32 Supplier = INDEX_NONE;
	int32 Demand = INDEX_NONE;
	int32 Slot = INDEX_NONE;
	double Taken = 0.0;
	// Its supplier is reached from the demand's station only by backing out of a station or arriving from its far end.
	bool bPushPull = false;
};

// Where a service takes one of its items: the flow (index into the plan's flows), its supplier and rate, and the slot
// (index into the service's Slots) it is for.
struct FSTServiceSource
{
	TWeakObjectPtr<UClass> Item;
	int32 Supplier = INDEX_NONE;
	double Taken = 0.0;
	int32 Slot = INDEX_NONE;
	int32 Flow = INDEX_NONE;
};

// A service (Docs/Architecture.md, "Services"): the cars a train runs on it, where each loads and unloads, what it
// needs and its trains. A consumer's flows from Pull platforms make its service (pull); a supplier's flows from its
// Push platforms make its push service.
struct FSTService
{
	// The consumer station of a pull service, or the supplier station of a push service (FSTLoopKey).
	TArray<TWeakObjectPtr<AFGTrainStationIdentifier>> Pulls;
	TArray<TWeakObjectPtr<AFGTrainStationIdentifier>> Pushes;
	// A car per slot: the Demand platform it unloads at (pull), or the Push platform it loads at (push).
	TArray<FSTServiceSlot> Slots;
	// The flows it carries: the suppliers each slot's items are loaded at, nearest with spare rate first (pull), or its
	// supplier's flows to the consumers (push).
	TArray<FSTServiceSource> Sources;
	// Its busiest slot's rate: one train brings one car per slot per round.
	double Rate = 0.0;
	bool bRateKnown = false;
	// Its consumer's run level, and why it is below 1 (FSTDemand); 1 for a push service.
	double RunLevel = 1.0;
	FString RunWhy;
	// Round trip from its anchor over its other stations with the stays [s], and those stations in the order of that
	// round: its suppliers (pull) or its consumers (push).
	double RoundTrip = 0.0;
	TArray<TWeakObjectPtr<AFGTrainStationIdentifier>> Round;
	// Some item's suppliers are reached only by backing out of a station or arriving from its far end, so only push-pull
	// trains serve it.
	bool bPushPullOnly = false;
	// Rate times run level times round trip times supply share: its share of all trains is its share of this.
	double Need = 0.0;
	// Share of its rate its suppliers can give (they make less, or serve other services too; a push service's supplier
	// makes less than its consumers take).
	double Supply = 1.0;
	// The highest priority its slots run at (FSTServiceSlot::Effective).
	ESTPriority Priority = ESTPriority::Medium;
	// Trains it should have, and the trains on it now.
	int32 Target = 0;
	TArray<TWeakObjectPtr<AFGTrain>> Trains;
	// Names of its items no supplier on its rail network gives, so their cars run empty.
	TArray<FString> Missing;
	// Why it gets no train, empty when it has trains or nothing is wrong; Cause the same in a few words for the monitor's
	// row ("no train fits its cars"). ModelProblem and ModelCause: as the model found them, before the split adds its own.
	FString Problem;
	FString Cause;
	FString ModelProblem;
	FString ModelCause;
	// Share of its machines that want input now (its consumers' most).
	double Use = 1.0;
	// Why no train fits a push service, from the first train that fits its supplier but can serve a consumer of it with
	// none of its cars; empty otherwise (FitsService).
	FString FitWhy;
	// Trains it needs running for that use (at least one); the rest of its trains wait at depot signals.
	int32 Wanted = 0;
	// Its trains waiting at a depot signal or on their way there.
	int32 AtDepot = 0;

	// The key trains keep it by.
	FSTLoopKey GetKey() const;
	// Whether Key names this service.
	bool Matches(const FSTLoopKey& Key) const;
	// The station it is named by and round trips start from: its first consumer, or its supplier; null if gone. It is
	// a train's last stop on the service, where it stands between rounds (Docs/Architecture.md, "Leaving the anchor").
	AFGTrainStationIdentifier* GetAnchor() const;
	bool IsPush() const { return Pushes.Num() > 0; }
	// The stations it unloads at: its consumer (pull) or the consumers on its round (push).
	TArray<AFGTrainStationIdentifier*> GetConsumers() const;
	// Its consumers' names, "A + B", or "S (push)".
	FString GetName() const;
	// Stays the same for the same service while the stations exist (the split's inputs and rates).
	FString GetId() const;
	// Its slots, "P1 Iron Plate | P2 Wire + Screw".
	FString DescribePattern() const;
	// Why it runs above its platforms' own priorities (FSTServiceSlot::DescribeRaise), or empty.
	FString DescribeRaise() const;
};
