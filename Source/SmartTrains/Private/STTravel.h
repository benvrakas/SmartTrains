#pragma once

#include "CoreMinimal.h"
#include "Async/Future.h"

class AFGBuildableRailroadTrack;
class AFGTrainStationIdentifier;
class UFGRailroadTrackConnectionComponent;

// Track distances between stations, found by a directed search over the track network from each station's departure
// end to every station's arrival end (Docs/Architecture.md, "Travel times"). A round copies the track network into plain
// data on the game thread, searches from every station on a worker thread, and its rows replace the old ones when it
// is done.
class FSTTravel
{
public:
	~FSTTravel();

	// Takes a finished round's rows, and starts the next round when the stations changed or RoundSeconds have passed.
	void Step(const TArray<AFGTrainStationIdentifier*>& Stations);

	// Track distance in cm a train drives from From to To; -1 if From hasn't been searched yet, -2 if To is unreachable. bReversing is set
	// when the route starts by backing out over From's platforms; only push-pull trains (bPushPull) may. bPushPull also allows
	// arriving at To from its far end, station building first, which only a train with a locomotive at each end can dock.
	float GetDistance(const AFGTrainStationIdentifier* From, const AFGTrainStationIdentifier* To, bool* bReversing = nullptr, bool bPushPull = false) const;

	// The tracks of the shortest way a train drives from From to To, as the search above goes (the stations' own tracks
	// included where it passes them); empty if there is none. bPushPull as in GetDistance.
	static TArray<const AFGBuildableRailroadTrack*> FindWay(const AFGTrainStationIdentifier* From, const AFGTrainStationIdentifier* To, bool bPushPull);

	// Every track exit a train reaches from Exit (about to leave a track through it), the game's one-way rule kept, with
	// its shortest distance. [cm]
	static TMap<const UFGRailroadTrackConnectionComponent*, float> ReachAll(UFGRailroadTrackConnectionComponent* Exit);
	// Which of a train's locomotives docks at To when the train drives there by the shortest way from where it stands.
	// Fronts: the exit ahead of each locomotive, the way it faces; Reached: ReachAll from each. A locomotive arriving
	// through To's platform end docks itself; with two (one at each end), one arriving through To's far end docks with
	// the other. The index into Fronts, INDEX_NONE if none reaches To.
	static int32 FindDockingEnd(const TArray<UFGRailroadTrackConnectionComponent*>& Fronts, const TArray<TMap<const UFGRailroadTrackConnectionComponent*, float>>& Reached,
		const AFGTrainStationIdentifier* To);

	// Number of source stations searched at least once.
	int32 GetSearchedCount() const { return mRows.Num(); }
	// For SmartTrains.CheckTravel: both stations' ends as the search sees them, and from which end of From each end of
	// To is reached, with and without the one-way signal rule.
	static FString Explain(const AFGTrainStationIdentifier* From, const AFGTrainStationIdentifier* To);

	// Forgets everything, e.g. when the world changes.
	void Reset();

	// The track network as plain data for a round's searches (STTravel.cpp).
	struct FGraph;
	// A round's result: per station (by index into the round's stations), its four rows as (station index, distance).
	struct FRoundRows;

private:
	struct FRow
	{
		// Arriving through the platform end (any train).
		TMap<TWeakObjectPtr<AFGTrainStationIdentifier>, float> Forward;
		TMap<TWeakObjectPtr<AFGTrainStationIdentifier>, float> Reverse;
		// Arriving through the far end, station building first (push-pull trains).
		TMap<TWeakObjectPtr<AFGTrainStationIdentifier>, float> ForwardBack;
		TMap<TWeakObjectPtr<AFGTrainStationIdentifier>, float> ReverseBack;
	};

	// Copies the track network reachable from Stations' ends (game thread). OutStations: the stations with ends, in the
	// graph's station order.
	static TSharedRef<FGraph> MakeGraph(const TArray<AFGTrainStationIdentifier*>& Stations, TArray<TWeakObjectPtr<AFGTrainStationIdentifier>>& OutStations);
	// Every station's searches over Graph (any thread).
	static TSharedPtr<FRoundRows> SearchAll(const TSharedRef<FGraph>& Graph);
	// Puts a finished round's rows in place of the old ones (game thread).
	void TakeRound(const FRoundRows& Rows);

	TMap<TWeakObjectPtr<AFGTrainStationIdentifier>, FRow> mRows;
	// The stations as the last round started (any order change starts a new round), and that round's stations with ends.
	TArray<TWeakObjectPtr<AFGTrainStationIdentifier>> mOrder;
	TArray<TWeakObjectPtr<AFGTrainStationIdentifier>> mRoundStations;
	// The round running on a worker, if any, and when it started (FPlatformTime seconds; 0: none yet).
	TFuture<TSharedPtr<FRoundRows>> mPending;
	double mRoundStartedAt = 0.0;
	// The game-thread part of the round: copying the track network. [ms]
	double mGraphMs = 0.0;
};
