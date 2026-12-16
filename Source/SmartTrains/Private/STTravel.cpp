#include "STTravel.h"
#include "Algo/Reverse.h"
#include "Async/Async.h"
#include "Buildables/FGBuildableRailroadStation.h"
#include "Buildables/FGBuildableRailroadTrack.h"
#include "FGRailroadTrackConnectionComponent.h"
#include "FGTrainPlatformConnection.h"
#include "FGTrainStationIdentifier.h"
#include "SmartTrains.h"
#include "STLayout.h"

namespace
{
	// The station track's connections: Platform = the end the platforms are on (trains arrive through it), Far = the
	// other end (trains leave through it).
	bool GetStationEnds(const AFGTrainStationIdentifier* Identifier, UFGRailroadTrackConnectionComponent*& OutPlatform, UFGRailroadTrackConnectionComponent*& OutFar, float& OutLength)
	{
		AFGBuildableRailroadStation* Station = Identifier ? Identifier->GetStation() : nullptr;
		AFGBuildableRailroadTrack* Track = Station ? Station->GetTrackPosition().Track.Get() : nullptr;
		UFGTrainPlatformConnection* Output = Station ? Station->GetStationOutputConnection() : nullptr;
		UFGRailroadTrackConnectionComponent* PlatformEnd = Output ? Output->GetRailroadConnectionReference() : nullptr;
		if (!Track || !PlatformEnd)
		{
			return false;
		}
		UFGRailroadTrackConnectionComponent* A = Track->GetConnection(0);
		UFGRailroadTrackConnectionComponent* B = Track->GetConnection(1);
		if (PlatformEnd != A && PlatformEnd != B)
		{
			// The reference may sit on the first platform's track; pick the station end nearest to it.
			const FVector Where = PlatformEnd->GetConnectorLocation();
			PlatformEnd = (A && B && FVector::DistSquared(A->GetConnectorLocation(), Where) > FVector::DistSquared(B->GetConnectorLocation(), Where)) ? B : A;
		}
		OutPlatform = PlatformEnd;
		OutFar = PlatformEnd == A ? B : A;
		OutLength = Track->GetLength();
		return OutPlatform && OutFar;
	}
}

namespace
{
	// Shortest way from Exit (about to leave a track through it) until Target is entered; negative if none.
	float Reach(UFGRailroadTrackConnectionComponent* Exit, const UFGRailroadTrackConnectionComponent* Target, bool bOneWay)
	{
		TMap<UFGRailroadTrackConnectionComponent*, float> Best;
		TArray<TPair<float, UFGRailroadTrackConnectionComponent*>> Open;
		auto Less = [](const TPair<float, UFGRailroadTrackConnectionComponent*>& A, const TPair<float, UFGRailroadTrackConnectionComponent*>& B) { return A.Key < B.Key; };
		Open.HeapPush(TPair<float, UFGRailroadTrackConnectionComponent*>(0.f, Exit), Less);
		Best.Add(Exit, 0.f);
		for (int32 Pops = 0; Open.Num() > 0 && Pops < 400000; ++Pops)
		{
			TPair<float, UFGRailroadTrackConnectionComponent*> Top;
			Open.HeapPop(Top, Less);
			if (Best.FindRef(Top.Value) < Top.Key)
			{
				continue;
			}
			if (bOneWay && Top.Value->GetTrailingSignal() && !Top.Value->GetFacingSignal())
			{
				continue;
			}
			for (UFGRailroadTrackConnectionComponent* Entrance : Top.Value->GetConnections())
			{
				if (!Entrance)
				{
					continue;
				}
				if (Entrance == Target)
				{
					return Top.Key;
				}
				AFGBuildableRailroadTrack* Track = Entrance->GetTrack();
				UFGRailroadTrackConnectionComponent* Next = Entrance->GetOpposite();
				const float Cost = Top.Key + (Track ? Track->GetLength() : 0.f);
				const float* Known = Next ? Best.Find(Next) : nullptr;
				if (Next && (!Known || *Known > Cost))
				{
					Best.Add(Next, Cost);
					Open.HeapPush(TPair<float, UFGRailroadTrackConnectionComponent*>(Cost, Next), Less);
				}
			}
		}
		return -1.f;
	}
}

TMap<const UFGRailroadTrackConnectionComponent*, float> FSTTravel::ReachAll(UFGRailroadTrackConnectionComponent* Exit)
{
	TMap<const UFGRailroadTrackConnectionComponent*, float> Settled;
	if (!Exit)
	{
		return Settled;
	}
	TMap<UFGRailroadTrackConnectionComponent*, float> Best;
	TArray<TPair<float, UFGRailroadTrackConnectionComponent*>> Open;
	auto Less = [](const TPair<float, UFGRailroadTrackConnectionComponent*>& A, const TPair<float, UFGRailroadTrackConnectionComponent*>& B) { return A.Key < B.Key; };
	Open.HeapPush(TPair<float, UFGRailroadTrackConnectionComponent*>(0.f, Exit), Less);
	Best.Add(Exit, 0.f);
	for (int32 Pops = 0; Open.Num() > 0 && Pops < 400000; ++Pops)
	{
		TPair<float, UFGRailroadTrackConnectionComponent*> Top;
		Open.HeapPop(Top, Less);
		if (Best.FindRef(Top.Value) < Top.Key || Settled.Contains(Top.Value))
		{
			continue;
		}
		if (Top.Value->GetTrailingSignal() && !Top.Value->GetFacingSignal())
		{
			continue;
		}
		Settled.Add(Top.Value, Top.Key);
		for (UFGRailroadTrackConnectionComponent* Entrance : Top.Value->GetConnections())
		{
			AFGBuildableRailroadTrack* Track = Entrance ? Entrance->GetTrack() : nullptr;
			UFGRailroadTrackConnectionComponent* Next = Entrance ? Entrance->GetOpposite() : nullptr;
			const float Cost = Top.Key + (Track ? Track->GetLength() : 0.f);
			const float* Known = Next ? Best.Find(Next) : nullptr;
			if (Next && (!Known || *Known > Cost))
			{
				Best.Add(Next, Cost);
				Open.HeapPush(TPair<float, UFGRailroadTrackConnectionComponent*>(Cost, Next), Less);
			}
		}
	}
	return Settled;
}

int32 FSTTravel::FindDockingEnd(const TArray<UFGRailroadTrackConnectionComponent*>& Fronts, const TArray<TMap<const UFGRailroadTrackConnectionComponent*, float>>& Reached,
	const AFGTrainStationIdentifier* To)
{
	UFGRailroadTrackConnectionComponent* Platform = nullptr;
	UFGRailroadTrackConnectionComponent* Far = nullptr;
	float Length = 0.f;
	if (!GetStationEnds(To, Platform, Far, Length))
	{
		return INDEX_NONE;
	}
	// Distance from a search until it enters the station's track through End: from the nearest exit joined to End.
	auto Enter = [](const TMap<const UFGRailroadTrackConnectionComponent*, float>& Search, const UFGRailroadTrackConnectionComponent* End)
	{
		float Distance = -1.f;
		for (const UFGRailroadTrackConnectionComponent* Exit : End->GetConnections())
		{
			if (const float* Found = Exit ? Search.Find(Exit) : nullptr; Found && (Distance < 0.f || *Found < Distance))
			{
				Distance = *Found;
			}
		}
		return Distance;
	};
	int32 Best = INDEX_NONE;
	float BestDistance = TNumericLimits<float>::Max();
	for (int32 Index = 0; Index < Fronts.Num() && Index < Reached.Num(); ++Index)
	{
		if (!Fronts[Index])
		{
			continue;
		}
		// On the station's own track facing its far end: it stands where it docks.
		if (Fronts[Index] == Far)
		{
			return Index;
		}
		const float ThroughPlatform = Enter(Reached[Index], Platform);
		if (ThroughPlatform >= 0.f && ThroughPlatform < BestDistance)
		{
			Best = Index;
			BestDistance = ThroughPlatform;
		}
		const float ThroughFar = Fronts.Num() == 2 ? Enter(Reached[Index], Far) : -1.f;
		if (ThroughFar >= 0.f && ThroughFar < BestDistance)
		{
			Best = 1 - Index;
			BestDistance = ThroughFar;
		}
	}
	return Best;
}

FString FSTTravel::Explain(const AFGTrainStationIdentifier* From, const AFGTrainStationIdentifier* To)
{
	UFGRailroadTrackConnectionComponent* FromPlatform = nullptr;
	UFGRailroadTrackConnectionComponent* FromFar = nullptr;
	UFGRailroadTrackConnectionComponent* ToPlatform = nullptr;
	UFGRailroadTrackConnectionComponent* ToFar = nullptr;
	float Length = 0.f;
	if (!GetStationEnds(From, FromPlatform, FromFar, Length) || !GetStationEnds(To, ToPlatform, ToFar, Length))
	{
		return TEXT("no station ends");
	}
	auto At = [](const UFGRailroadTrackConnectionComponent* Each)
	{
		const FVector Where = Each->GetConnectorLocation() / 100.0;
		return FString::Printf(TEXT("(%.0f,%.0f)"), Where.X, Where.Y);
	};
	TArray<FString> Parts;
	Parts.Add(FString::Printf(TEXT("ends: from platform %s far %s, to platform %s far %s"), *At(FromPlatform), *At(FromFar), *At(ToPlatform), *At(ToFar)));
	const TPair<const TCHAR*, UFGRailroadTrackConnectionComponent*> Leaves[] = {{TEXT("leaving by its far end"), FromFar}, {TEXT("backing out"), FromPlatform}};
	const TPair<const TCHAR*, UFGRailroadTrackConnectionComponent*> Arrives[] = {{TEXT("platform end"), ToPlatform}, {TEXT("far end"), ToFar}};
	for (const auto& Leave : Leaves)
	{
		for (const auto& Arrive : Arrives)
		{
			const float With = Reach(Leave.Value, Arrive.Value, true);
			const float Without = Reach(Leave.Value, Arrive.Value, false);
			if (With >= 0.f || Without >= 0.f)
			{
				Parts.Add(FString::Printf(TEXT("%s to its %s: %s"), Leave.Key, Arrive.Key,
					With >= 0.f ? *FString::Printf(TEXT("%.0f m"), With / 100.f) : *FString::Printf(TEXT("only without the one-way rule, %.0f m"), Without / 100.f)));
			}
		}
	}
	return FString::Join(Parts, TEXT("; "));
}

namespace
{
	// A new round starts at most this often while the stations stay the same: the track network rarely changes, and a
	// round's game-thread part (copying it) costs about one search. [s]
	constexpr double RoundSeconds = 60.0;
	// A search stops after this many track exits, as the game-thread search did.
	constexpr int32 MaxVisited = 400000;
}

struct FSTTravel::FGraph
{
	// Per track exit ("about to leave a track through this connection"): its edges are Edges[EdgeStart[i]..EdgeStart[i+1]).
	struct FEdge
	{
		// The connection entered (a track exit too); the exit at the far end of that track, or INDEX_NONE; the track's length.
		int32 Entrance = INDEX_NONE;
		int32 Next = INDEX_NONE;
		float Length = 0.f;
	};
	TArray<int32> EdgeStart;
	TArray<FEdge> Edges;
	// The game's one-way rule: a trailing signal and no facing one.
	TArray<bool> Blocked;
	// Per connection: the station arrived at by entering it through its platform end, or through its far end (push-pull).
	TArray<int32> Arrival;
	TArray<int32> BackArrival;
	struct FStation
	{
		int32 PlatformEnd = INDEX_NONE;
		int32 FarEnd = INDEX_NONE;
		float Length = 0.f;
	};
	TArray<FStation> Stations;
};

struct FSTTravel::FRoundRows
{
	struct FSourceRows
	{
		TArray<TPair<int32, float>> Forward;
		TArray<TPair<int32, float>> Reverse;
		TArray<TPair<int32, float>> ForwardBack;
		TArray<TPair<int32, float>> ReverseBack;
	};
	TArray<FSourceRows> Sources;
	int32 Exits = 0;
	double SearchMs = 0.0;
};

// A round still running keeps its own copy of the network and its results; nothing here waits for it.
FSTTravel::~FSTTravel() = default;

void FSTTravel::Reset()
{
	mRows.Reset();
	mOrder.Reset();
	mRoundStations.Reset();
	mPending = TFuture<TSharedPtr<FRoundRows>>();
	mRoundStartedAt = 0.0;
}

void FSTTravel::Step(const TArray<AFGTrainStationIdentifier*>& Stations)
{
	if (mPending.IsValid())
	{
		if (!mPending.IsReady())
		{
			return;
		}
		if (const TSharedPtr<FRoundRows> Rows = mPending.Get())
		{
			TakeRound(*Rows);
		}
		mPending = TFuture<TSharedPtr<FRoundRows>>();
	}
	bool bChanged = Stations.Num() != mOrder.Num();
	for (int32 Index = 0; !bChanged && Index < Stations.Num(); ++Index)
	{
		bChanged = mOrder[Index].Get() != Stations[Index];
	}
	const double Time = FPlatformTime::Seconds();
	if (Stations.Num() == 0 || (!bChanged && mRoundStartedAt > 0.0 && Time - mRoundStartedAt < RoundSeconds))
	{
		return;
	}
	mOrder.Reset();
	for (AFGTrainStationIdentifier* Station : Stations)
	{
		mOrder.Add(Station);
	}
	mRoundStartedAt = Time;
	const TSharedRef<FGraph> Graph = MakeGraph(Stations, mRoundStations);
	mGraphMs = (FPlatformTime::Seconds() - Time) * 1000.0;
	mPending = Async(EAsyncExecution::ThreadPool, [Graph]() { return SearchAll(Graph); });
}

TSharedRef<FSTTravel::FGraph> FSTTravel::MakeGraph(const TArray<AFGTrainStationIdentifier*>& Stations, TArray<TWeakObjectPtr<AFGTrainStationIdentifier>>& OutStations)
{
	TSharedRef<FGraph> Graph = MakeShared<FGraph>();
	OutStations.Reset();
	TArray<UFGRailroadTrackConnectionComponent*> Nodes;
	TMap<UFGRailroadTrackConnectionComponent*, int32> Index;
	// Numbers a connection the first time it is seen; numbers are taken in the order they are handled, so the edge
	// list can be built in that order.
	auto Find = [&](UFGRailroadTrackConnectionComponent* Connection)
	{
		if (const int32* Known = Index.Find(Connection))
		{
			return *Known;
		}
		const int32 Id = Nodes.Add(Connection);
		Index.Add(Connection, Id);
		return Id;
	};
	for (AFGTrainStationIdentifier* Station : Stations)
	{
		UFGRailroadTrackConnectionComponent* PlatformEnd = nullptr;
		UFGRailroadTrackConnectionComponent* FarEnd = nullptr;
		float Length = 0.f;
		if (GetStationEnds(Station, PlatformEnd, FarEnd, Length))
		{
			FGraph::FStation& Each = Graph->Stations.AddDefaulted_GetRef();
			Each.PlatformEnd = Find(PlatformEnd);
			Each.FarEnd = Find(FarEnd);
			Each.Length = Length;
			OutStations.Add(Station);
		}
	}
	// Every connection reachable from the stations' ends, in the order numbered.
	for (int32 Node = 0; Node < Nodes.Num(); ++Node)
	{
		UFGRailroadTrackConnectionComponent* Exit = Nodes[Node];
		Graph->EdgeStart.Add(Graph->Edges.Num());
		Graph->Blocked.Add(Exit->GetTrailingSignal() && !Exit->GetFacingSignal());
		for (UFGRailroadTrackConnectionComponent* Entrance : Exit->GetConnections())
		{
			if (!Entrance)
			{
				continue;
			}
			FGraph::FEdge& Edge = Graph->Edges.AddDefaulted_GetRef();
			Edge.Entrance = Find(Entrance);
			AFGBuildableRailroadTrack* Track = Entrance->GetTrack();
			UFGRailroadTrackConnectionComponent* Next = Entrance->GetOpposite();
			if (Track && Next)
			{
				Edge.Next = Find(Next);
				Edge.Length = Track->GetLength();
			}
		}
	}
	Graph->EdgeStart.Add(Graph->Edges.Num());
	Graph->Arrival.Init(INDEX_NONE, Nodes.Num());
	Graph->BackArrival.Init(INDEX_NONE, Nodes.Num());
	// Two stations on one end: the later one counts, as it did when these were maps.
	for (int32 Station = 0; Station < Graph->Stations.Num(); ++Station)
	{
		Graph->Arrival[Graph->Stations[Station].PlatformEnd] = Station;
		Graph->BackArrival[Graph->Stations[Station].FarEnd] = Station;
	}
	return Graph;
}

TSharedPtr<FSTTravel::FRoundRows> FSTTravel::SearchAll(const TSharedRef<FGraph>& GraphRef)
{
	const double Started = FPlatformTime::Seconds();
	const FGraph& Graph = *GraphRef;
	TSharedPtr<FRoundRows> Rows = MakeShared<FRoundRows>();
	Rows->Exits = Graph.Blocked.Num();
	const int32 StationCount = Graph.Stations.Num();
	TArray<float> Best;
	TArray<float> Out;
	TArray<float> OutBack;
	struct FEntry
	{
		float Distance;
		int32 Exit;
		bool operator<(const FEntry& Other) const { return Distance < Other.Distance; }
	};
	TArray<FEntry> Heap;
	// Dijkstra over track exits from Exit, recording the shortest arrival at each station through its platform end
	// (Out) and its far end (OutBack), the station's own track included.
	auto Search = [&](int32 Exit, TArray<TPair<int32, float>>& OutRow, TArray<TPair<int32, float>>& OutBackRow)
	{
		Best.Init(TNumericLimits<float>::Max(), Graph.Blocked.Num());
		Out.Init(TNumericLimits<float>::Max(), StationCount);
		OutBack.Init(TNumericLimits<float>::Max(), StationCount);
		Heap.Reset();
		Heap.HeapPush({0.f, Exit});
		Best[Exit] = 0.f;
		int32 Visited = 0;
		while (Heap.Num() > 0 && Visited < MaxVisited)
		{
			FEntry Entry;
			Heap.HeapPop(Entry);
			if (Best[Entry.Exit] < Entry.Distance)
			{
				continue;
			}
			++Visited;
			if (Graph.Blocked[Entry.Exit])
			{
				continue;
			}
			for (int32 EdgeIndex = Graph.EdgeStart[Entry.Exit]; EdgeIndex < Graph.EdgeStart[Entry.Exit + 1]; ++EdgeIndex)
			{
				const FGraph::FEdge& Edge = Graph.Edges[EdgeIndex];
				if (const int32 Station = Graph.Arrival[Edge.Entrance]; Station != INDEX_NONE)
				{
					Out[Station] = FMath::Min(Out[Station], Entry.Distance + Graph.Stations[Station].Length);
				}
				if (const int32 Station = Graph.BackArrival[Edge.Entrance]; Station != INDEX_NONE)
				{
					OutBack[Station] = FMath::Min(OutBack[Station], Entry.Distance + Graph.Stations[Station].Length);
				}
				if (Edge.Next == INDEX_NONE)
				{
					continue;
				}
				const float Distance = Entry.Distance + Edge.Length;
				if (Distance < Best[Edge.Next])
				{
					Best[Edge.Next] = Distance;
					Heap.HeapPush({Distance, Edge.Next});
				}
			}
		}
		for (int32 Station = 0; Station < StationCount; ++Station)
		{
			if (Out[Station] < TNumericLimits<float>::Max())
			{
				OutRow.Emplace(Station, Out[Station]);
			}
			if (OutBack[Station] < TNumericLimits<float>::Max())
			{
				OutBackRow.Emplace(Station, OutBack[Station]);
			}
		}
	};
	Rows->Sources.SetNum(StationCount);
	for (int32 Source = 0; Source < StationCount; ++Source)
	{
		FRoundRows::FSourceRows& Row = Rows->Sources[Source];
		// Departing through the far end (any train), and backing out through the platform end (push-pull trains).
		Search(Graph.Stations[Source].FarEnd, Row.Forward, Row.ForwardBack);
		Search(Graph.Stations[Source].PlatformEnd, Row.Reverse, Row.ReverseBack);
	}
	Rows->SearchMs = (FPlatformTime::Seconds() - Started) * 1000.0;
	return Rows;
}

void FSTTravel::TakeRound(const FRoundRows& Rows)
{
	auto ToMap = [this](const TArray<TPair<int32, float>>& Row)
	{
		TMap<TWeakObjectPtr<AFGTrainStationIdentifier>, float> Map;
		for (const TPair<int32, float>& Each : Row)
		{
			if (mRoundStations.IsValidIndex(Each.Key))
			{
				Map.Add(mRoundStations[Each.Key], Each.Value);
			}
		}
		return Map;
	};
	mRows.Reset();
	for (int32 Source = 0; Source < Rows.Sources.Num() && Source < mRoundStations.Num(); ++Source)
	{
		if (!mRoundStations[Source].IsValid())
		{
			continue;
		}
		FRow Row;
		Row.Forward = ToMap(Rows.Sources[Source].Forward);
		Row.Reverse = ToMap(Rows.Sources[Source].Reverse);
		Row.ForwardBack = ToMap(Rows.Sources[Source].ForwardBack);
		Row.ReverseBack = ToMap(Rows.Sources[Source].ReverseBack);
		mRows.Add(mRoundStations[Source], MoveTemp(Row));
	}
	ST_LOG(Verbose, TEXT("Travel: %d stations searched over %d track ends: %.1f ms copying the network (game thread), %.1f ms searching (worker)"),
		mRows.Num(), Rows.Exits, mGraphMs, Rows.SearchMs);
}

TArray<const AFGBuildableRailroadTrack*> FSTTravel::FindWay(const AFGTrainStationIdentifier* From, const AFGTrainStationIdentifier* To, bool bPushPull)
{
	TArray<const AFGBuildableRailroadTrack*> Way;
	UFGRailroadTrackConnectionComponent* FromPlatform = nullptr;
	UFGRailroadTrackConnectionComponent* FromFar = nullptr;
	UFGRailroadTrackConnectionComponent* ToPlatform = nullptr;
	UFGRailroadTrackConnectionComponent* ToFar = nullptr;
	float Length = 0.f;
	if (From == To || !GetStationEnds(From, FromPlatform, FromFar, Length) || !GetStationEnds(To, ToPlatform, ToFar, Length))
	{
		return Way;
	}
	// Dijkstra over track exits as in Search, keeping for each exit the entrance it was reached through.
	struct FEntry
	{
		float Distance;
		UFGRailroadTrackConnectionComponent* Exit;
		bool operator<(const FEntry& Other) const { return Distance < Other.Distance; }
	};
	TMap<UFGRailroadTrackConnectionComponent*, float> Best;
	// Per exit: the entrance of its track, and the exit the train left the track before through.
	TMap<UFGRailroadTrackConnectionComponent*, UFGRailroadTrackConnectionComponent*> Came;
	TMap<UFGRailroadTrackConnectionComponent*, UFGRailroadTrackConnectionComponent*> Prev;
	TArray<FEntry> Heap;
	for (UFGRailroadTrackConnectionComponent* Exit : { FromFar, bPushPull ? FromPlatform : nullptr })
	{
		if (Exit)
		{
			Heap.HeapPush({0.f, Exit});
			Best.Add(Exit, 0.f);
		}
	}
	UFGRailroadTrackConnectionComponent* Arrived = nullptr;
	UFGRailroadTrackConnectionComponent* ArrivedFrom = nullptr;
	int32 Visited = 0;
	while (Heap.Num() > 0 && Visited < 400000 && !Arrived)
	{
		FEntry Entry;
		Heap.HeapPop(Entry);
		const float* Known = Best.Find(Entry.Exit);
		if (!Known || *Known < Entry.Distance)
		{
			continue;
		}
		++Visited;
		if (Entry.Exit->GetTrailingSignal() && !Entry.Exit->GetFacingSignal())
		{
			continue;
		}
		for (UFGRailroadTrackConnectionComponent* Entrance : Entry.Exit->GetConnections())
		{
			if (!Entrance)
			{
				continue;
			}
			if (Entrance == ToPlatform || (bPushPull && Entrance == ToFar))
			{
				Arrived = Entrance;
				ArrivedFrom = Entry.Exit;
				break;
			}
			AFGBuildableRailroadTrack* Track = Entrance->GetTrack();
			UFGRailroadTrackConnectionComponent* Next = Entrance->GetOpposite();
			if (!Track || !Next)
			{
				continue;
			}
			const float Distance = Entry.Distance + Track->GetLength();
			float& Recorded = Best.FindOrAdd(Next, TNumericLimits<float>::Max());
			if (Distance < Recorded)
			{
				Recorded = Distance;
				Came.Add(Next, Entrance);
				Prev.Add(Next, Entry.Exit);
				Heap.HeapPush({Distance, Next});
			}
		}
	}
	if (!Arrived)
	{
		return Way;
	}
	Way.Add(Arrived->GetTrack());
	for (UFGRailroadTrackConnectionComponent* Exit = ArrivedFrom; Exit; Exit = Prev.FindRef(Exit))
	{
		if (UFGRailroadTrackConnectionComponent* Entrance = Came.FindRef(Exit))
		{
			Way.Add(Entrance->GetTrack());
		}
	}
	Algo::Reverse(Way);
	return Way;
}

float FSTTravel::GetDistance(const AFGTrainStationIdentifier* From, const AFGTrainStationIdentifier* To, bool* bReversing, bool bPushPull) const
{
	if (bReversing)
	{
		*bReversing = false;
	}
	if (From == To && From)
	{
		return 0.f;
	}
	const FRow* Row = mRows.Find(const_cast<AFGTrainStationIdentifier*>(From));
	if (!Row)
	{
		return -1.f;
	}
	// The shortest way the train can drive: forward; a push-pull train also any way it can leave (backing out) and
	// arrive (from the far end). A train with a locomotive at one end can't back out of a station.
	AFGTrainStationIdentifier* Key = const_cast<AFGTrainStationIdentifier*>(To);
	float Best = TNumericLimits<float>::Max();
	bool bBestReversing = false;
	auto Consider = [&](const TMap<TWeakObjectPtr<AFGTrainStationIdentifier>, float>& Map, bool bReverse)
	{
		if (const float* Found = Map.Find(Key); Found && *Found < Best)
		{
			Best = *Found;
			bBestReversing = bReverse;
		}
	};
	Consider(Row->Forward, false);
	if (bPushPull)
	{
		Consider(Row->Reverse, true);
		Consider(Row->ForwardBack, false);
		Consider(Row->ReverseBack, true);
	}
	if (Best == TNumericLimits<float>::Max())
	{
		return -2.f;
	}
	if (bReversing)
	{
		*bReversing = bBestReversing;
	}
	return Best;
}
