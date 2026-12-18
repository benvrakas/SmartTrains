#include "Buildables/FGBuildableManufacturer.h"
#include "EngineUtils.h"
#include "Buildables/FGBuildableRailroadStation.h"
#include "Buildables/FGBuildableTrainPlatformCargo.h"
#include "FGFreightWagon.h"
#include "FGInventoryComponent.h"
#include "FGLocomotive.h"
#include "FGRailroadSubsystem.h"
#include "FGRailroadTimeTable.h"
#include "FGRailroadTrackConnectionComponent.h"
#include "RailroadNavigation.h"
#include "Buildables/FGBuildableRailroadTrack.h"
#include "Buildables/FGBuildableTrainPlatform.h"
#include "FGRecipe.h"
#include "FGTrain.h"
#include "FGTrainStationIdentifier.h"
#include "Resources/FGItemDescriptor.h"
#include "SmartTrains.h"
#include "STBridges.h"
#include "STLayout.h"
#include "STTravel.h"
#include "STServiceMath.h"
#include "STStationSetup.h"
#include "STSubsystem.h"

//~ Leaving the anchor (Docs/Architecture.md, "Leaving the anchor")

namespace
{
	// A consumer counts as due this long before it would run out, so the train gets there before its platform is empty.
	// [s]
	constexpr double DueMarginSeconds = 60.0;
	// How often a train waiting at its anchor is looked at again. [s]
	constexpr double ConsumerCheckSeconds = 2.0;
	// A train set to dock again where it stands that isn't docked after this long goes on. [s]
	constexpr double ConsumerRedockSeconds = 10.0;
	// A train's game route is searched again after this long, and at most this many searches run per monitor pass.
	constexpr double GameRouteSeconds = 60.0;
	constexpr int32 GameRouteSearchesPerPass = 4;
	// How far past each car's ends a switch counts as under the train. [cm]
	constexpr float BodyClearance = 1000.f;
	// Step of the walk along each car's track. [cm]
	constexpr float BodyStep = 100.f;

	// What Platform holds of Item (a fluid in inventory units).
	int64 CountOnPlatform(const AFGBuildableTrainPlatformCargo* Platform, TSubclassOf<UFGItemDescriptor> Item)
	{
		const UFGInventoryComponent* Inventory = Platform ? Platform->GetInventory() : nullptr;
		return Inventory && Item ? Inventory->GetNumItems(Item) : 0;
	}

	// Station's own track and its platforms' tracks.
	TSet<const AFGBuildableRailroadTrack*> GetStationTracks(const AFGTrainStationIdentifier* Station)
	{
		TSet<const AFGBuildableRailroadTrack*> Tracks;
		const AFGBuildableRailroadStation* Building = Station ? Station->GetStation() : nullptr;
		if (!Building)
		{
			return Tracks;
		}
		Tracks.Add(Building->GetTrackPosition().Track.Get());
		for (const AFGBuildableTrainPlatform* Platform : STLayout::GetPlatforms(Building))
		{
			Tracks.Add(Platform ? Platform->GetTrackPosition().Track.Get() : nullptr);
		}
		Tracks.Remove(nullptr);
		return Tracks;
	}

	// Adds every track that meets at Connection's switch.
	void AddJoint(TSet<const AFGBuildableRailroadTrack*>& Tracks, const UFGRailroadTrackConnectionComponent* Connection)
	{
		if (!Connection)
		{
			return;
		}
		Tracks.Add(Connection->GetTrack());
		for (const UFGRailroadTrackConnectionComponent* Other : Connection->GetConnections())
		{
			if (!Other)
			{
				continue;
			}
			Tracks.Add(Other->GetTrack());
			for (const UFGRailroadTrackConnectionComponent* Branch : Other->GetConnections())
			{
				Tracks.Add(Branch ? Branch->GetTrack() : nullptr);
			}
		}
	}

	// Adds the joint between From and To, or both ends of both when they don't meet directly.
	void AddCrossing(TSet<const AFGBuildableRailroadTrack*>& Tracks, const AFGBuildableRailroadTrack* From, const AFGBuildableRailroadTrack* To)
	{
		for (int32 End = 0; End < 2; ++End)
		{
			const UFGRailroadTrackConnectionComponent* Connection = From->GetConnection(End);
			for (const UFGRailroadTrackConnectionComponent* Other : Connection ? Connection->GetConnections() : TArray<UFGRailroadTrackConnectionComponent*>())
			{
				if (Other && Other->GetTrack() == To)
				{
					AddJoint(Tracks, Connection);
					return;
				}
			}
		}
		for (int32 End = 0; End < 2; ++End)
		{
			AddJoint(Tracks, From->GetConnection(End));
			AddJoint(Tracks, To->GetConnection(End));
		}
	}

	// Every track under Train's cars or within BodyClearance of them, and every track meeting at a switch there.
	TSet<const AFGBuildableRailroadTrack*> GetBodyTracks(const AFGTrain* Train)
	{
		TSet<const AFGBuildableRailroadTrack*> Tracks;
		for (const AFGRailroadVehicle* Vehicle : STLayout::GetVehicles(Train))
		{
			if (!Vehicle || !Vehicle->GetTrackPosition().Track.IsValid())
			{
				continue;
			}
			Tracks.Add(Vehicle->GetTrackPosition().Track.Get());
			const float Reach = Vehicle->GetLength() * 0.5f + BodyClearance;
			for (const float Direction : { 1.f, -1.f })
			{
				FRailroadTrackPosition Position = Vehicle->GetTrackPosition();
				for (float Walked = 0.f; Walked < Reach; Walked += BodyStep)
				{
					const AFGBuildableRailroadTrack* Before = Position.Track.Get();
					float Moved = 0.f;
					const bool bWhole = AFGRailroadSubsystem::MoveTrackPosition(Position, Direction * FMath::Min(BodyStep, Reach - Walked), Moved);
					const AFGBuildableRailroadTrack* After = Position.Track.Get();
					if (!After)
					{
						break;
					}
					if (After != Before && Before)
					{
						AddCrossing(Tracks, Before, After);
					}
					if (!bWhole)
					{
						break;
					}
				}
			}
		}
		Tracks.Remove(nullptr);
		return Tracks;
	}
}

double ASTSubsystem::GetRoundShare(const FSTTrainState& State, const TSet<UClass*>* Items) const
{
	const int32 Count = State.Job.Legs.Num();
	if (Count < 2)
	{
		return -1.0;
	}
	// What other trains heading for a station (or docked there) will load first, by platform and item. Trains waiting at
	// their anchors aren't heading anywhere yet.
	TMap<TPair<const AFGBuildableTrainPlatformCargo*, UClass*>, int64> Claimed;
	for (const FSTTrainState& Other : mTrains)
	{
		if (&Other == &State || !Other.bManaged || !Other.bHasJob || Other.bConsumerWait || !Other.Job.Legs.IsValidIndex(Other.Job.Leg))
		{
			continue;
		}
		for (const FSTCarWork& Work : Other.Job.Legs[Other.Job.Leg].Work)
		{
			if (Work.bLoad && Work.Platform)
			{
				Claimed.FindOrAdd(TPair<const AFGBuildableTrainPlatformCargo*, UClass*>(Work.Platform, Work.Item.Get())) += FMath::Max(Work.PlannedAmount - CountInCar(Work.Car, Work.Item), 0);
			}
		}
	}
	// The round's stops before the anchor in order, leaving now (a stop not known to be reachable counts as at once): what
	// each car holds of each item and how full it is as it goes, what each supply platform has left for it and each
	// consumer platform has room for, and the shares of a full car each car loads (Key) and unloads (Value). A car's items
	// share its room (a sushi car).
	const TArray<double> Arrive = GetArrivals(State);
	TMap<TPair<const AFGRailroadVehicle*, UClass*>, int64> Held;
	TMap<const AFGRailroadVehicle*, double> Filled;
	TMap<TPair<const AFGBuildableTrainPlatformCargo*, UClass*>, int64> Left;
	TMap<const AFGRailroadVehicle*, TPair<double, double>> Moved;
	for (int32 LegIndex = 0; LegIndex < Count - 1; ++LegIndex)
	{
		const double Seconds = FMath::Max(0.0, Arrive[LegIndex]);
		for (const FSTCarWork& Work : State.Job.Legs[LegIndex].Work)
		{
			const AFGFreightWagon* Car = Cast<AFGFreightWagon>(Work.Car.Get());
			const double Full = Car && Work.Item ? STLayout::GetCarCapacity(Car, Work.Item) : 0.0;
			if (Full <= 0.0 || (Items && !Items->Contains(Work.Item.Get())))
			{
				continue;
			}
			const TPair<const AFGRailroadVehicle*, UClass*> CarKey(Car, Work.Item.Get());
			if (!Held.Contains(CarKey))
			{
				Held.Add(CarKey, CountInCar(Work.Car, Work.Item));
			}
			// How full it is for loading: the share of it no stack can go into (STLayout::GetCarRoom).
			if (!Filled.Contains(Car))
			{
				Filled.Add(Car, FMath::Clamp(1.0 - STLayout::GetCarRoom(Car, Work.Item) / Full, 0.0, 1.0));
			}
			int64& InCar = Held[CarKey];
			double& Fill = Filled[Car];
			TPair<double, double>& Each = Moved.FindOrAdd(Car, TPair<double, double>(0.0, 0.0));
			int64 Moves = Work.bLoad ? static_cast<int64>(FMath::Max(0.0, 1.0 - Fill) * Full) : InCar;
			// Which platform it works at isn't known yet: counted as moving all, so it goes as before.
			if (const UFGInventoryComponent* Inventory = Work.Platform ? Work.Platform->GetInventory() : nullptr)
			{
				const TPair<const AFGBuildableTrainPlatformCargo*, UClass*> Key(Work.Platform.Get(), Work.Item.Get());
				if (!Left.Contains(Key))
				{
					// Loading, what the platform holds then: what it holds now and what its machines make until then, less what
					// trains heading there first take. Unloading, its room then: its room now and what its factory takes until
					// then. Up to the whole platform.
					const double Holds = STLayout::GetCapacity(Inventory, Work.Item);
					const double OnPlatform = CountOnPlatform(Work.Platform, Work.Item);
					const double There = Work.bLoad ? FMath::Min(OnPlatform + GetSupplyRateNow(Work.Platform, Work.Item.Get()) * Seconds, FMath::Max(Holds, OnPlatform))
						: FMath::Min(Holds, FMath::Max(0.0, Holds - OnPlatform) + FMath::Max(0.0, GetConsumerRate(Work.Platform, Work.Item.Get())) * Seconds);
					Left.Add(Key, FMath::Max<int64>(static_cast<int64>(There) - (Work.bLoad ? Claimed.FindRef(Key) : 0), 0));
				}
				int64& Free = Left[Key];
				Moves = FMath::Min(Free, Moves);
				Free -= Moves;
			}
			(Work.bLoad ? Each.Key : Each.Value) += Moves / Full;
			InCar += Work.bLoad ? Moves : -Moves;
			Fill = FMath::Clamp(Fill + (Work.bLoad ? Moves : -Moves) / Full, 0.0, 1.0);
		}
	}
	double Sum = 0.0;
	for (const TPair<const AFGRailroadVehicle*, TPair<double, double>>& Each : Moved)
	{
		Sum += FMath::Min(1.0, FMath::Max(Each.Value.Key, Each.Value.Value));
	}
	return Moved.Num() > 0 ? Sum / Moved.Num() : -1.0;
}

double ASTSubsystem::GetSupplyRateNow(const AFGBuildableTrainPlatformCargo* Platform, UClass* Item) const
{
	const FSTPlatformConfig* Config = FindPlatformConfig(Platform);
	if (!Config || !Item)
	{
		return 0.0;
	}
	const AFGBuildableRailroadStation* Station = STLayout::FindStation(Platform);
	double PerMinute = 0.0;
	for (const TObjectPtr<AActor>& Each : Config->Machines)
	{
		const AFGBuildableManufacturer* Machine = Cast<AFGBuildableManufacturer>(Each.Get());
		if (!Machine)
		{
			continue;
		}
		int32 Shared = 0;
		for (const FSTPlatformConfig& Other : mPlatforms)
		{
			Shared += Other.Role == ESTRole::Supply && Other.FindRule(Item) && Other.Machines.Contains(Each) && STLayout::FindStation(Other.Platform.Get()) == Station ? 1 : 0;
		}
		TSet<AActor*> One;
		One.Add(Each.Get());
		PerMinute += STSetup::GetRecipeRate(One, Item, true) * FMath::Clamp(Machine->GetProductivity(), 0.f, 1.f) / FMath::Max(Shared, 1);
	}
	return PerMinute / 60.0;
}

TSet<UClass*> ASTSubsystem::FindDueItems(const FSTTrainState& State, FString& OutWhy, FString& OutNext) const
{
	OutWhy.Reset();
	OutNext.Reset();
	double Soonest = TNumericLimits<double>::Max();
	TSet<UClass*> Items;
	if (!State.bHasJob || State.Job.Legs.Num() == 0)
	{
		return Items;
	}
	const FSTService* Pattern = FindService(State.Job.Loop);
	const TArray<double> Arrive = GetArrivals(State);
	const int32 Anchor = State.Job.Legs.Num() - 1;
	TArray<FString> Short;
	// Its next round ends at the anchor; the round after reaches each stop that much later. [s]
	const double RoundSeconds = Arrive[Anchor] >= 0.0 ? Arrive[Anchor] + EstimateStaySeconds(State.Job.Legs[Anchor].Station.Get()) : Pattern ? Pattern->RoundTrip : 0.0;
	// The first leg where Car loads Item, INDEX_NONE if none.
	auto FirstLoad = [&State](const AFGRailroadVehicle* Car, UClass* Item)
	{
		for (int32 LegIndex = 0; LegIndex < State.Job.Legs.Num(); ++LegIndex)
		{
			for (const FSTCarWork& Each : State.Job.Legs[LegIndex].Work)
			{
				if (Each.bLoad && Each.Car.Get() == Car && Each.Item.Get() == Item)
				{
					return LegIndex;
				}
			}
		}
		return static_cast<int32>(INDEX_NONE);
	};
	for (int32 LegIndex = 0; LegIndex <= Anchor; ++LegIndex)
	{
		for (const FSTCarWork& Work : State.Job.Legs[LegIndex].Work)
		{
			const AFGBuildableTrainPlatformCargo* Platform = Work.Platform;
			if (Work.bLoad || !Platform || !Platform->GetInventory() || !Work.Item || Items.Contains(Work.Item.Get()))
			{
				continue;
			}
			// When leaving now gets the item there: this round if its car holds some (not at the anchor, where it unloads
			// already) or loads it on the way first, the round after if it loads it only later in the round.
			const int32 Loads = FirstLoad(Work.Car.Get(), Work.Item.Get());
			const bool bHolds = LegIndex != Anchor && CountInCar(Work.Car, Work.Item) > 0;
			const double ThisRound = Arrive[LegIndex] >= 0.0 ? Arrive[LegIndex] : Pattern ? Pattern->RoundTrip : 0.0;
			double Seconds = -1.0;
			if (bHolds || (Loads != INDEX_NONE && Loads < LegIndex))
			{
				Seconds = ThisRound;
			}
			else if (Loads != INDEX_NONE)
			{
				Seconds = ThisRound + RoundSeconds;
			}
			if (Seconds < 0.0)
			{
				continue;
			}
			const double OnPlatform = CountOnPlatform(Platform, Work.Item);
			const double PerSecond = GetConsumerRate(Platform, Work.Item.Get());
			const double Spare = STServiceMath::SecondsToSpare(OnPlatform, PerSecond, Seconds);
			if (Spare < Soonest && Spare < TNumericLimits<double>::Max())
			{
				Soonest = Spare;
				const double Wait = FMath::Max(0.0, Spare - DueMarginSeconds);
				OutNext = FString::Printf(TEXT("before %s runs out of %s (in %s)"), *STLayout::Name(State.Job.Legs[LegIndex].Station.Get()), *STNames::Item(Work.Item),
					*(Wait < 120.0 ? FString::Printf(TEXT("%.0f s"), Wait) : FString::Printf(TEXT("%.0f min"), Wait / 60.0)));
			}
			if (Spare <= DueMarginSeconds)
			{
				Items.Add(Work.Item.Get());
				Short.Add(FString::Printf(TEXT("%s at %s (platform %.0f, %s, there in %.0f s)"), *STNames::Item(Work.Item), *STLayout::Name(State.Job.Legs[LegIndex].Station.Get()),
					OnPlatform, PerSecond < 0.0 ? TEXT("rate not known") : *FString::Printf(TEXT("%.2f/s"), PerSecond), Seconds));
			}
		}
	}
	OutWhy = FString::Join(Short, TEXT(", "));
	return Items;
}

TArray<double> ASTSubsystem::GetArrivals(const FSTTrainState& State) const
{
	const int32 Count = State.Job.Legs.Num();
	TArray<double> Arrive;
	Arrive.Init(-1.0, Count);
	const AFGTrainStationIdentifier* At = Count > 0 ? State.Job.Legs.Last().Station.Get() : nullptr;
	double Seconds = 0.0;
	for (int32 Index = 0; Index < Count; ++Index)
	{
		const AFGTrainStationIdentifier* To = State.Job.Legs[Index].Station;
		const float Travel = EstimateTravelSeconds(At, To, IsPushPull(State.Train));
		if (Travel < 0.f)
		{
			break;
		}
		Seconds += Travel;
		Arrive[Index] = Seconds;
		Seconds += EstimateStaySeconds(To);
		At = To;
	}
	return Arrive;
}

double ASTSubsystem::GetConsumerRate(const AFGBuildableTrainPlatformCargo* Platform, UClass* Item) const
{
	if (!Platform || !Item)
	{
		return -1.0;
	}
	for (const FSTDemand& Demand : mDemands)
	{
		for (const FSTServiceSlot& Slot : Demand.Slots)
		{
			const int32 Index = Slot.Platform.Get() == Platform ? Slot.Cargo.Items.IndexOfByKey(TWeakObjectPtr<UClass>(Item)) : INDEX_NONE;
			if (Index != INDEX_NONE && Slot.ItemRates.IsValidIndex(Index) && Slot.ItemRates[Index] > 0.0)
			{
				return Slot.ItemRates[Index] * STLayout::GetCarCapacity(nullptr, Item) / 60.0;
			}
		}
	}
	return -1.0;
}

bool ASTSubsystem::FindGameRoute(const AFGTrain* Train, const AFGBuildableRailroadStation* Station, TArray<const AFGBuildableRailroadTrack*>& OutTracks,
	const AFGLocomotive** OutFrom)
{
	OutTracks.Reset();
	if (!IsValid(Train) || !IsValid(Station))
	{
		return false;
	}
	float Best = TNumericLimits<float>::Max();
	for (AFGRailroadSubsystem::TTrainIterator It(Train->GetFirstVehicle()); It; ++It)
	{
		AFGLocomotive* Locomotive = Cast<AFGLocomotive>(*It);
		if (!Locomotive)
		{
			continue;
		}
		FRailroadGraphAStarFilter Filter;
		Filter.AcceptsPartialSolution = false;
		const FRailroadPathFindingResult Found = FRailroadNavigation::FindPathSync(Locomotive, const_cast<AFGBuildableRailroadStation*>(Station), Filter);
		if (Found.Result != ERailroadPathFindingResult::RPFR_Success || !Found.Path.IsValid() || Found.Path->PathPoints.Num() == 0)
		{
			continue;
		}
		TArray<const AFGBuildableRailroadTrack*> Tracks;
		float Length = 0.f;
		for (const FRailroadPathPoint& Point : Found.Path->PathPoints)
		{
			const UFGRailroadTrackConnectionComponent* Connection = Point.TrackConnection.Get();
			const AFGBuildableRailroadTrack* Track = Connection ? Connection->GetTrack() : nullptr;
			if (Track && (Tracks.Num() == 0 || Tracks.Last() != Track))
			{
				Tracks.Add(Track);
				Length += Track->GetLength();
			}
		}
		if (Tracks.Num() > 0 && Length < Best)
		{
			Best = Length;
			OutTracks = MoveTemp(Tracks);
			if (OutFrom)
			{
				*OutFrom = Locomotive;
			}
		}
	}
	return OutTracks.Num() > 0;
}

bool ASTSubsystem::CanReachNow(const AFGTrain* Train, const AFGTrainStationIdentifier* Station)
{
	TArray<const AFGBuildableRailroadTrack*> Tracks;
	return Station && FindGameRoute(Train, Station->GetStation(), Tracks);
}

AFGTrain* ASTSubsystem::FindTrainNeeding(const AFGTrainStationIdentifier* Station, const AFGTrain* Docked)
{
	TSet<const AFGBuildableRailroadTrack*> NeededTracks = GetStationTracks(Station);
	NeededTracks.Append(GetBodyTracks(Docked));
	if (NeededTracks.Num() == 0)
	{
		return nullptr;
	}
	// A train waiting on one line for this station to be free, its own stop.
	for (const FSTTrainState& Other : mTrains)
	{
		if (Other.bLineWait && Other.Train != Docked && IsValid(Other.Train) && Other.LineWaitFor.Num() > 0 && Other.LineWaitFor[0].Get() == Station)
		{
			return Other.Train;
		}
	}
	const double Time = Now();
	// A new monitor pass: a new search budget, and routes of trains gone forgotten.
	if (mRouteSearchesAt != Time)
	{
		mRouteSearchesAt = Time;
		mRouteSearchesLeft = GameRouteSearchesPerPass;
		for (auto Route = mGameRoutes.CreateIterator(); Route; ++Route)
		{
			if (!Route.Key().IsValid())
			{
				Route.RemoveCurrent();
			}
		}
	}
	for (TActorIterator<AFGTrain> It(GetWorld()); It; ++It)
	{
		AFGTrain* Each = *It;
		if (!IsValid(Each) || Each == Docked || !Each->IsSelfDrivingEnabled())
		{
			continue;
		}
		const FSTTrainState* Other = FindTrainState(Each);
		if (Other && Other->bConsumerWait)
		{
			continue;
		}
		const AFGRailroadTimeTable* TimeTable = Each->GetTimeTable();
		const AFGTrainStationIdentifier* Next = TimeTable && TimeTable->IsValidStop(TimeTable->GetCurrentStop()) ? TimeTable->GetStop(TimeTable->GetCurrentStop()).Station.Get() : nullptr;
		if (Next == Station)
		{
			return Each;
		}
		if (!Next || !Next->GetStation())
		{
			continue;
		}
		// Its route to its next stop as the game finds it with no other train on the network, from where it is now: the
		// route it is on, not one Auto Trains or the signals have it wait on or go round by.
		FSTGameRoute& Route = mGameRoutes.FindOrAdd(Each);
		const AFGLocomotive* From = Route.From.Get();
		const AFGBuildableRailroadTrack* Here = From ? From->GetTrackPosition().Track.Get() : nullptr;
		int32 Start = Here ? Route.Tracks.IndexOfByPredicate([Here](const TWeakObjectPtr<const AFGBuildableRailroadTrack>& Track) { return Track.Get() == Here; }) : INDEX_NONE;
		if (Route.To.Get() != Next || Start == INDEX_NONE || Time - Route.At > GameRouteSeconds)
		{
			if (mRouteSearchesLeft <= 0)
			{
				continue;
			}
			--mRouteSearchesLeft;
			TArray<const AFGBuildableRailroadTrack*> Tracks;
			const AFGLocomotive* Found = nullptr;
			FindGameRoute(Each, Next->GetStation(), Tracks, &Found);
			Route.To = const_cast<AFGTrainStationIdentifier*>(Next);
			Route.From = Found;
			Route.Tracks.Reset();
			for (const AFGBuildableRailroadTrack* Track : Tracks)
			{
				Route.Tracks.Add(Track);
			}
			Route.At = Time;
			Start = 0;
		}
		for (int32 Index = Start; Index < Route.Tracks.Num(); ++Index)
		{
			if (NeededTracks.Contains(Route.Tracks[Index].Get()))
			{
				return Each;
			}
		}
	}
	return nullptr;
}

void ASTSubsystem::BeginAnchorWait(FSTTrainState& State, AFGTrainStationIdentifier* Station)
{
	AFGTrain* Train = State.Train;
	if (!State.bManaged || mSettings.bObserveOnly || mSettings.bWaitForFullCars || State.bHeld || State.bDepot || !State.bHasJob || State.Job.Kind != ESTJobKind::Loop
		|| State.Job.Legs.Num() < 2 || State.Job.Leg != State.Job.Legs.Num() - 1 || !Station || State.Job.Legs.Last().Station != Station || !IsValid(Train)
		|| !Train->IsSelfDrivingEnabled())
	{
		return;
	}
	State.bConsumerWait = true;
	State.bConsumerStanding = false;
	State.ConsumerWaitStation = Station;
	State.ConsumerNextStop = INDEX_NONE;
	State.ConsumerWaitSince = Now();
	State.ConsumerCheckedAt = Now();
	State.bConsumerWaitLogged = false;
	State.ConsumerRedockAt = 0.0;
}

void ASTSubsystem::NoteDockingComplete(AFGTrain* Train)
{
	FSTTrainState* State = Train ? FindTrainState(Train) : nullptr;
	if (!State)
	{
		return;
	}
	if (State->bConsumerWait)
	{
		CheckAnchorWait(*State, true);
	}
	// Going on: to a station on one line with this one only once it is free (Docs/Architecture.md, "One line").
	if (!State->bConsumerWait && State->bHasJob && State->Job.Kind == ESTJobKind::Loop && State->Job.Legs.IsValidIndex(State->Job.Leg)
		&& State->DockedStation.IsValid() && State->Job.Legs[State->Job.Leg].Station == State->DockedStation.Get())
	{
		BeginLineWaitIfTaken(*State, State->DockedStation.Get(), (State->Job.Leg + 1) % State->Job.Legs.Num());
	}
}

bool ASTSubsystem::HasAnchorWork(const FSTTrainState& State, FString& OutWhy) const
{
	OutWhy.Reset();
	if (!State.bHasJob || State.Job.Legs.Num() == 0)
	{
		return false;
	}
	// Per car and way, the shares of a full car that can move now (Key) and that are left to move (Value), and what moves.
	TMap<TPair<const AFGFreightWagon*, bool>, TPair<double, double>> Can;
	TMap<TPair<const AFGFreightWagon*, bool>, TArray<FString>> Texts;
	for (const FSTCarWork& Work : State.Job.Legs.Last().Work)
	{
		const AFGBuildableTrainPlatformCargo* Platform = Work.Platform;
		const UFGInventoryComponent* Inventory = Platform ? Platform->GetInventory() : nullptr;
		const AFGFreightWagon* Car = Cast<AFGFreightWagon>(Work.Car.Get());
		const double Full = Car && Work.Item ? STLayout::GetCarCapacity(Car, Work.Item) : 0.0;
		if (!Inventory || Full <= 0.0 || Platform->GetIsInLoadMode() != Work.bLoad)
		{
			continue;
		}
		const double Held = CountInCar(Work.Car, Work.Item);
		const double OnPlatform = CountOnPlatform(Platform, Work.Item);
		// What can move now: loading, the car's room from the platform's stock; unloading, what the car holds into the
		// platform's room.
		const double Left = Work.bLoad ? STLayout::GetCarRoom(Car, Work.Item) : Held;
		const double Moves = FMath::Max(0.0, FMath::Min(Left, Work.bLoad ? OnPlatform : STLayout::GetCapacity(Inventory, Work.Item) - OnPlatform));
		const TPair<const AFGFreightWagon*, bool> Key(Car, Work.bLoad);
		TPair<double, double>& Each = Can.FindOrAdd(Key, TPair<double, double>(0.0, Work.bLoad ? STLayout::GetCarRoom(Car, Work.Item) / Full : 0.0));
		Each.Key += Moves / Full;
		Each.Value += Work.bLoad ? 0.0 : Held / Full;
		Texts.FindOrAdd(Key).Add(Work.bLoad ? FString::Printf(TEXT("%s holds %.0f %s for the %.0f its car has room for"), *GetNameSafe(Platform), OnPlatform, *STNames::Item(Work.Item), Left)
			: FString::Printf(TEXT("%s has room for %.0f of the %.0f %s its car holds"), *GetNameSafe(Platform), Moves, Held, *STNames::Item(Work.Item)));
	}
	// A car moves on when half a car or all it has left can move.
	for (const TPair<TPair<const AFGFreightWagon*, bool>, TPair<double, double>>& Each : Can)
	{
		const double Moves = FMath::Min(Each.Value.Key, Each.Value.Value);
		if (Moves > 0.0 && Moves >= FMath::Min(Each.Value.Value, 0.5) - KINDA_SMALL_NUMBER)
		{
			OutWhy = FString::Join(Texts[Each.Key], TEXT("; "));
			return true;
		}
	}
	return false;
}

void ASTSubsystem::CheckAnchorWait(FSTTrainState& State, bool bDockOver)
{
	const double Time = Now();
	if (!bDockOver && Time - State.ConsumerCheckedAt < ConsumerCheckSeconds)
	{
		return;
	}
	State.ConsumerCheckedAt = Time;
	AFGTrain* Train = State.Train;
	AFGTrainStationIdentifier* Station = State.ConsumerWaitStation;
	if (!IsValid(Train) || !Station)
	{
		EndAnchorWait(State, TEXT("the train or its station is gone"), false);
		return;
	}
	// A player in the driver's seat with autopilot off: the wait holds while the train is in the station, and is looked
	// at again once they get out. Driving it out ends it.
	if (Train->IsPlayerDriven() && !Train->IsSelfDrivingEnabled())
	{
		if (!STLayout::IsTrainAt(Train, Station))
		{
			EndAnchorWait(State, TEXT("a player drove it out of the station"), false);
		}
		return;
	}
	// Set to dock again where it stands: its autopilot is on until that dock is over.
	const bool bRedocking = State.ConsumerRedockAt > 0.0;
	if (bRedocking && !bDockOver)
	{
		if (Train->IsDocked() || Time - State.ConsumerRedockAt < ConsumerRedockSeconds)
		{
			return;
		}
		EndAnchorWait(State, FString::Printf(TEXT("it didn't dock again where it stands within %.0f s (docking state %d)"), ConsumerRedockSeconds,
			static_cast<int32>(Train->GetDockingState())), true);
		return;
	}
	State.ConsumerRedockAt = 0.0;
	if (State.bConsumerStanding && Train->IsSelfDrivingEnabled() && !bRedocking)
	{
		EndAnchorWait(State, TEXT("a player switched its autopilot on"), false);
		return;
	}
	if (State.bHeld)
	{
		EndAnchorWait(State, TEXT("it was held"), true);
		return;
	}
	if (!State.bHasJob || State.Job.Kind != ESTJobKind::Loop || State.Job.Legs.Num() < 2 || State.Job.Legs.Last().Station != Station)
	{
		EndAnchorWait(State, TEXT("its service changed"), true);
		return;
	}
	// While docked, the dock runs its course; the train is looked at when it ends (NoteDockingComplete).
	if (!bDockOver && Train->IsDocked())
	{
		return;
	}
	if (!bDockOver && !State.bConsumerStanding)
	{
		EndAnchorWait(State, TEXT("its dock is over"), false);
		return;
	}
	const AFGTrain* Needing = FindTrainNeeding(Station, Train);
	FString Work;
	const bool bWork = !Needing && HasAnchorWork(State, Work);
	// A consumer on its round due (it would run out before the train got there waiting longer), and its round bringing
	// something of those items; what its round would move leaving now, car by car (Docs/Architecture.md, "Leaving the
	// anchor").
	FString Due;
	FString Next;
	const TSet<UClass*> DueItems = Needing ? TSet<UClass*>() : FindDueItems(State, Due, Next);
	const bool bDue = DueItems.Num() > 0 && GetRoundShare(State, &DueItems) > 0.0;
	const double RoundShare = Needing ? -1.0 : GetRoundShare(State);
	const STServiceMath::EAnchorExit Exit = STServiceMath::DecideAnchorExit(Needing != nullptr, bDue, bWork, RoundShare);
	// What its round would do now, why it stands and what it waits for (for readouts).
	const FString RoundWhy = FString::Printf(TEXT("its round would move %.0f %% of a full load, car by car, by the time it gets to each stop"),
		100.0 * FMath::Max(0.0, RoundShare));
	const FString DueWhy = FString::Printf(TEXT("a consumer on its round would run out before it got there waiting longer: %s"), *Due);
	const FString StandWhy = bWork ? Work : FString(TEXT("nothing more moves here now"));
	const FString WaitWhy = bWork ? FString(TEXT("cargo can move here again, so it docks again"))
		: FString::Printf(TEXT("it goes when its round would move a full load (now %.0f %%)%s, or when another train needs the station"),
			100.0 * FMath::Max(0.0, RoundShare), Next.IsEmpty() ? TEXT("") : *(TEXT(", ") + Next));
	switch (Exit)
	{
	case STServiceMath::EAnchorExit::Needed:
		EndAnchorWait(State, FString::Printf(TEXT("%s needs the station"), *STLayout::Name(Needing)), true);
		return;
	case STServiceMath::EAnchorExit::Due:
		EndAnchorWait(State, DueWhy, true);
		return;
	case STServiceMath::EAnchorExit::Full:
		EndAnchorWait(State, RoundWhy, true);
		return;
	case STServiceMath::EAnchorExit::Stay:
		break;
	}
	State.ConsumerWaitWhy = WaitWhy;
	// It stays: standing with its autopilot off, so the train and the platforms stay open to players.
	if (!State.bConsumerStanding || Train->IsSelfDrivingEnabled())
	{
		const AFGRailroadTimeTable* TimeTable = Train->GetTimeTable();
		State.bConsumerStanding = true;
		State.ConsumerNextStop = TimeTable ? TimeTable->GetCurrentStop() : INDEX_NONE;
		Train->SetSelfDrivingEnabled(false);
	}
	if (!State.bConsumerWaitLogged)
	{
		State.bConsumerWaitLogged = true;
		ST_LOG(Log, TEXT("STAND %s waits at %s, standing with its autopilot off: %s, %s; %s"), *STLayout::Name(Train), *STLayout::Name(Station),
			*StandWhy, *RoundWhy, *WaitWhy);
	}
	// Cargo can move again (room for what it holds, or stock for its room): it docks again where it stands and moves it;
	// a train that can't goes on. Not as its dock ends: the station frees itself only after that.
	if (bWork && !bDockOver && !Train->IsDocked())
	{
		FString Why;
		if (DockAgain(State, Station, Why))
		{
			State.ConsumerRedockAt = Time;
			ST_LOG(Log, TEXT("STAND %s docks again at %s: %s"), *STLayout::Name(Train), *STLayout::Name(Station), *Work);
		}
		else
		{
			EndAnchorWait(State, FString::Printf(TEXT("%s, but it can't dock again where it stands: %s"), *Work, *Why), true);
		}
	}
}

bool ASTSubsystem::DockAgain(FSTTrainState& State, AFGTrainStationIdentifier* Station, FString& OutWhy)
{
	AFGTrain* Train = State.Train;
	AFGRailroadTimeTable* TimeTable = Train->GetTimeTable();
	AFGBuildableRailroadStation* Building = Station->GetStation();
	if (!TimeTable || TimeTable->GetNumStops() == 0 || !Building)
	{
		OutWhy = TEXT("no timetable or station");
		return false;
	}
	// Its stop at the anchor: the one before the stop it goes on to, else any stop there.
	const int32 Count = TimeTable->GetNumStops();
	int32 Stop = TimeTable->IsValidStop(State.ConsumerNextStop) ? (State.ConsumerNextStop + Count - 1) % Count : INDEX_NONE;
	for (int32 Index = 0; Index < Count && (Stop == INDEX_NONE || TimeTable->GetStop(Stop).Station.Get() != Station); ++Index)
	{
		Stop = Index;
	}
	if (TimeTable->GetStop(Stop).Station.Get() != Station)
	{
		OutWhy = TEXT("its timetable has no stop there");
		return false;
	}
	// The locomotive standing at the station's stop point, facing its connection, leads (as when it arrived).
	AFGLocomotive* Lead = nullptr;
	UFGRailroadTrackConnectionComponent* Ahead = nullptr;
	FString Seen;
	for (AFGLocomotive* Locomotive : STLayout::GetPossibleDockingLocomotives(Train))
	{
		const FRailroadTrackPosition& Position = Locomotive->GetTrackPosition();
		UFGRailroadTrackConnectionComponent* Connection = Position.GetForwardConnection();
		const float Off = FMath::Abs(Position.GetReverseOffset() - TrainConstants::DOCK_STOP_OFFSET);
		Seen += FString::Printf(TEXT("%s%s %.0f cm from the stop point%s"), Seen.IsEmpty() ? TEXT("") : TEXT("; "), *GetNameSafe(Locomotive), Off,
			Connection && Connection->GetStation() == Building ? TEXT("") : TEXT(", not facing the station"));
		if (!Lead && Connection && Connection->GetStation() == Building && Off < TrainConstants::DOCK_DISTANCE)
		{
			Lead = Locomotive;
			Ahead = Connection;
		}
	}
	if (!Lead)
	{
		OutWhy = Seen.IsEmpty() ? FString(TEXT("no locomotive leads")) : Seen;
		return false;
	}
	TimeTable->SetCurrentStop(Stop);
	if (!FSTPlatformAccess::DockWhereItStands(Train, Lead, Ahead, Building))
	{
		OutWhy = TEXT("the game refused the path");
		return false;
	}
	return true;
}

//~ Skipping a stop (Docs/Architecture.md, "Skipping a stop")

bool ASTSubsystem::IsPickupCovered(const FSTTrainState& State, const FSTCarWork& Load, const FSTCarWork& Unload, double Seconds, FString& OutWhy) const
{
	OutWhy.Reset();
	const AFGBuildableTrainPlatformCargo* Platform = Unload.Platform.Get();
	const UFGInventoryComponent* Inventory = Platform ? Platform->GetInventory() : nullptr;
	if (!Inventory || !Load.Item)
	{
		return false;
	}
	const int32 Held = CountInCar(Load.Car, Load.Item);
	if (mSettings.bWaitForFullCars)
	{
		// Waiting for full cars, only a full car passes its pickup.
		const AFGFreightWagon* Car = Cast<AFGFreightWagon>(Load.Car.Get());
		const double Fill = Car ? STLayout::GetCarFill(Car) : 0.0;
		OutWhy = FString::Printf(TEXT("its car is %.0f %% full"), 100.0 * Fill);
		return Fill >= 1.0 - KINDA_SMALL_NUMBER;
	}
	// The factory's top rate from this platform; not known, the platform may be empty by then.
	const double PerSecond = GetConsumerRate(Platform, Load.Item.Get());
	const double Capacity = STLayout::GetCapacity(Inventory, Load.Item);
	const double OnPlatform = Inventory->GetNumItems(Load.Item);
	const double Need = PerSecond < 0.0 ? Capacity : FMath::Min(Capacity, FMath::Max(0.0, Capacity - OnPlatform) + PerSecond * Seconds);
	OutWhy = FString::Printf(TEXT("holds %d %s, needs %.0f (platform %.0f of %.0f, %s for %.0f s)"), Held, *STNames::Item(Load.Item), Need, OnPlatform, Capacity,
		PerSecond < 0.0 ? TEXT("rate not known") : *FString::Printf(TEXT("%.2f/s"), PerSecond), Seconds);
	return STServiceMath::IsPickupCovered(Held, Capacity, OnPlatform, PerSecond, Seconds);
}

void ASTSubsystem::SkipIdleStops(FSTTrainState& State, const AFGTrainStationIdentifier* From)
{
	AFGTrain* Train = State.Train;
	AFGRailroadTimeTable* TimeTable = IsValid(Train) ? Train->GetTimeTable() : nullptr;
	if (!TimeTable || !State.bManaged || mSettings.bObserveOnly || State.bHeld || State.bDepot || !State.bHasJob || State.Job.Kind != ESTJobKind::Loop
		|| State.Job.Legs.Num() < 2 || !From)
	{
		return;
	}
	const int32 Last = State.Job.Legs.Num() - 1;
	const AFGTrainStationIdentifier* Left = From;
	bool bSkipped = false;
	while (State.Job.Leg < Last)
	{
		const FSTJobLeg& Leg = State.Job.Legs[State.Job.Leg];
		// Never back to the station it just left: a train leaving its anchor would dock there again at once.
		if (State.Job.Legs[State.Job.Leg + 1].Station == Left)
		{
			break;
		}
		// The timetable must be heading for this stop, or passing it would put the two out of step.
		const int32 Current = TimeTable->GetCurrentStop();
		if (!TimeTable->IsValidStop(Current) || TimeTable->GetStop(Current).Station.Get() != Leg.Station || !Leg.HasWork())
		{
			break;
		}
		TArray<FString> Idle;
		bool bAll = true;
		for (const FSTCarWork& Work : Leg.Work)
		{
			FString Why;
			if (Work.bLoad)
			{
				// A load counts as done when its car already holds enough for the consumer platform it unloads at next, as
				// that platform will be when it gets there: the legs after this one, with their stays.
				const FSTCarWork* Unload = nullptr;
				double Seconds = 0.0;
				const AFGTrainStationIdentifier* At = From;
				for (int32 Step = 1; Step <= Last + 1 && !Unload && Seconds >= 0.0; ++Step)
				{
					const FSTJobLeg& Next = State.Job.Legs[(State.Job.Leg + Step) % (Last + 1)];
					const float Travel = EstimateTravelSeconds(At, Next.Station, IsPushPull(Train));
					Unload = Next.Work.FindByPredicate([&Work](const FSTCarWork& Each) { return !Each.bLoad && Each.Car == Work.Car && Each.Item == Work.Item; });
					Seconds = Travel < 0.f ? -1.0 : Seconds + Travel + (Unload ? 0.0 : EstimateStaySeconds(Next.Station));
					At = Next.Station;
				}
				bAll = bAll && Unload && Seconds >= 0.0 && IsPickupCovered(State, Work, *Unload, Seconds, Why);
			}
			else
			{
				// An unload counts as done when its car holds none of the item.
				const int32 Held = CountInCar(Work.Car, Work.Item);
				bAll = bAll && Held <= 0;
				Why = FString::Printf(TEXT("car %d holds no %s"), STLayout::GetCars(Train).IndexOfByKey(Cast<AFGFreightWagon>(Work.Car.Get())) + 1, *STNames::Item(Work.Item));
			}
			Idle.Add(Why);
		}
		if (!bAll)
		{
			break;
		}
		ST_LOG(Log, TEXT("SKIP %s passes %s, stop %d of %d: %s"), *STLayout::Name(Train), *STLayout::Name(Leg.Station), State.Job.Leg + 1, State.Job.Legs.Num(),
			*FString::Join(Idle, TEXT("; ")));
		From = Leg.Station;
		TimeTable->SetCurrentStop((Current + 1) % TimeTable->GetNumStops());
		++State.Job.Leg;
		bSkipped = true;
	}
	if (bSkipped)
	{
		State.Job.LegStartedAt = Now();
		STAt::TimeTableChanged(GetWorld(), Train);
		UpdateTrainName(State);
	}
}

void ASTSubsystem::EndAnchorWait(FSTTrainState& State, const FString& Why, bool bDrive)
{
	AFGTrain* Train = State.Train;
	AFGTrainStationIdentifier* Station = State.ConsumerWaitStation;
	const bool bStood = State.bConsumerStanding;
	const int32 NextStop = State.ConsumerNextStop;
	State.bConsumerWait = false;
	State.bConsumerStanding = false;
	State.ConsumerWaitStation = nullptr;
	State.ConsumerNextStop = INDEX_NONE;
	State.ConsumerRedockAt = 0.0;
	const double Waited = Now() - State.ConsumerWaitSince;
	// A train that only moved its cargo goes unremarked; a wait is logged with how it ended.
	if (State.bConsumerWaitLogged)
	{
		ST_LOG(Log, TEXT("STAND %s goes on from %s after %.0f s: %s"), *STLayout::Name(Train), *STLayout::Name(Station), Waited, *Why);
	}
	else
	{
		ST_LOG(Verbose, TEXT("STAND %s goes on from %s after %.0f s: %s"), *STLayout::Name(Train), *STLayout::Name(Station), Waited, *Why);
	}
	if (!bStood || !IsValid(Train))
	{
		return;
	}
	// Its stop at the anchor ends now: the timetable goes on to the stop after it, and the leg is finished as on leaving.
	AFGRailroadTimeTable* TimeTable = Train->GetTimeTable();
	if (TimeTable && TimeTable->IsValidStop(NextStop))
	{
		TimeTable->SetCurrentStop(NextStop);
	}
	if (!Train->IsDocked())
	{
		State.bWasDocked = false;
		OnUndocked(State, Station, Now() - State.DockedAt);
	}
	if (bDrive && !State.bHeld && !State.bDepot && State.Phase != ESTTrainPhase::Parked && !Train->IsPlayerDriven() && !Train->IsSelfDrivingEnabled()
		&& !BeginLineWaitIfTaken(State, Station, State.Job.Leg))
	{
		Train->SetSelfDrivingEnabled(true);
	}
}

//~ One line (Docs/Architecture.md, "One line")

namespace
{
	// A pair's one-line check is worked out again after this long. [s]
	constexpr double LineCheckSeconds = 600.0;
	// Another station doing the same work counts only if it is no further than this many times its own, plus LineSlackSeconds.
	constexpr float LineFarther = 2.f;
	constexpr float LineSlackSeconds = 60.f;
	// A wait this long is logged as a warning, once. [s]
	constexpr double LineWarnSeconds = 600.0;
}

bool ASTSubsystem::IsOneLine(const AFGTrain* Train, const AFGTrainStationIdentifier* From, const AFGTrainStationIdentifier* To)
{
	if (!From || !To || From == To)
	{
		return false;
	}
	const bool bPushPull = IsPushPull(Train);
	const FString Key = FString::Printf(TEXT("%p>%p:%d"), From, To, bPushPull ? 1 : 0);
	const double Time = Now();
	if (const FLineCheck* Known = mLineChecks.Find(Key); Known && Time - Known->At < LineCheckSeconds)
	{
		return Known->bOneLine;
	}
	TArray<const void*> There;
	TArray<const void*> Back;
	for (const AFGBuildableRailroadTrack* Track : FSTTravel::FindWay(From, To, bPushPull))
	{
		There.Add(Track);
	}
	for (const AFGBuildableRailroadTrack* Track : FSTTravel::FindWay(To, From, bPushPull))
	{
		Back.Add(Track);
	}
	TSet<const void*> Own;
	for (const AFGTrainStationIdentifier* Station : { From, To })
	{
		for (const AFGBuildableRailroadTrack* Track : GetStationTracks(Station))
		{
			Own.Add(Track);
		}
	}
	FLineCheck& Check = mLineChecks.FindOrAdd(Key);
	const bool bWas = Check.At > 0.0 && Check.bOneLine;
	Check.bOneLine = STServiceMath::IsOneLine(There, Back, Own);
	Check.At = Time;
	Check.Between.Reset();
	for (const void* Track : There)
	{
		if (!Own.Contains(Track))
		{
			Check.Between.Add(static_cast<const AFGBuildableRailroadTrack*>(Track));
		}
	}
	if (Check.bOneLine && !bWas)
	{
		ST_LOG(Log, TEXT("LINE %s and %s are on one line (%d tracks between, no place to pass)%s"), *STLayout::Name(From), *STLayout::Name(To),
			There.Num(), bPushPull ? TEXT(" for push-pull trains") : TEXT(""));
	}
	return Check.bOneLine;
}

bool ASTSubsystem::IsStationFree(const AFGTrainStationIdentifier* Station, const AFGTrain* Self, FString* OutWho) const
{
	const TSet<const AFGBuildableRailroadTrack*> Tracks = GetStationTracks(Station);
	for (TActorIterator<AFGTrain> It(GetWorld()); It; ++It)
	{
		const AFGTrain* Each = *It;
		if (!IsValid(Each) || Each == Self)
		{
			continue;
		}
		for (const AFGRailroadVehicle* Vehicle : STLayout::GetVehicles(Each))
		{
			if (Vehicle && Tracks.Contains(Vehicle->GetTrackPosition().Track.Get()))
			{
				if (OutWho)
				{
					*OutWho = FString::Printf(TEXT("%s stands in it"), *STLayout::Name(Each));
				}
				return false;
			}
		}
		const AFGRailroadTimeTable* TimeTable = Each->GetTimeTable();
		const bool bHeading = Each->IsSelfDrivingEnabled() && !Each->IsDocked() && TimeTable && TimeTable->IsValidStop(TimeTable->GetCurrentStop())
			&& TimeTable->GetStop(TimeTable->GetCurrentStop()).Station.Get() == Station;
		if (bHeading)
		{
			if (OutWho)
			{
				*OutWho = FString::Printf(TEXT("%s is on its way there"), *STLayout::Name(Each));
			}
			return false;
		}
	}
	return true;
}

bool ASTSubsystem::MakeSameWork(const AFGTrain* Train, const FSTJobLeg& Leg, AFGTrainStationIdentifier* Station, FSTJobLeg& OutLeg) const
{
	OutLeg = Leg;
	OutLeg.Station = Station;
	if (!Station || !CanServe(Train, Station) || Leg.Work.Num() == 0)
	{
		return false;
	}
	const TArray<TArray<AFGRailroadVehicle*>> Maps = GetDockMaps(Train, Station);
	if (Maps.Num() == 0)
	{
		return false;
	}
	const TArray<AFGBuildableTrainPlatform*> Platforms = STLayout::GetPlatforms(Station->GetStation());
	for (FSTCarWork& Work : OutLeg.Work)
	{
		const int32 Position = Maps[0].IndexOfByKey(Work.Car.Get());
		AFGBuildableTrainPlatformCargo* Cargo = Platforms.IsValidIndex(Position) ? Cast<AFGBuildableTrainPlatformCargo>(Platforms[Position]) : nullptr;
		const FSTPlatformConfig* Config = FindPlatformConfig(Cargo);
		if (!Config || Config->Role != (Work.bLoad ? ESTRole::Supply : ESTRole::Demand) || !Config->FindRule(Work.Item.Get()))
		{
			return false;
		}
		Work.Platform = Cargo;
	}
	return true;
}

TArray<AFGTrainStationIdentifier*> ASTSubsystem::GetLineStops(const FSTTrainState& State, const AFGTrainStationIdentifier* From, int32 Leg)
{
	TArray<AFGTrainStationIdentifier*> Stops;
	const AFGTrain* Train = State.Train;
	if (!State.bHasJob || !State.Job.Legs.IsValidIndex(Leg) || !From)
	{
		return Stops;
	}
	const FSTJobLeg& Planned = State.Job.Legs[Leg];
	AFGTrainStationIdentifier* Own = Planned.GetPlannedStation();
	if (!IsOneLine(Train, From, Own))
	{
		return Stops;
	}
	Stops.Add(Own);
	// Others doing the same work: pickups among the suppliers, a delivery among the consumers.
	TArray<AFGTrainStationIdentifier*> Others;
	const bool bLoads = Planned.Work.ContainsByPredicate([](const FSTCarWork& Work) { return Work.bLoad; });
	const bool bUnloads = Planned.Work.ContainsByPredicate([](const FSTCarWork& Work) { return !Work.bLoad; });
	if (bLoads)
	{
		for (const FSTSupplier& Supplier : mSuppliers)
		{
			Others.AddUnique(Supplier.Station.Get());
		}
	}
	if (bUnloads)
	{
		for (const FSTDemand& Demand : mDemands)
		{
			Others.AddUnique(Demand.Station.Get());
		}
	}
	const bool bPushPull = IsPushPull(Train);
	const float OwnTravel = EstimateTravelSeconds(From, Own, bPushPull);
	TArray<TPair<float, AFGTrainStationIdentifier*>> Found;
	for (AFGTrainStationIdentifier* Other : Others)
	{
		FSTJobLeg Same;
		const float Travel = Other ? EstimateTravelSeconds(From, Other, bPushPull) : -1.f;
		if (!Other || Other == Own || Other == From || Travel < 0.f || (OwnTravel >= 0.f && Travel > OwnTravel * LineFarther + LineSlackSeconds)
			|| !MakeSameWork(Train, Planned, Other, Same) || !IsOneLine(Train, From, Other))
		{
			continue;
		}
		Found.Add(TPair<float, AFGTrainStationIdentifier*>(Travel, Other));
	}
	Found.StableSort([](const TPair<float, AFGTrainStationIdentifier*>& A, const TPair<float, AFGTrainStationIdentifier*>& B) { return A.Key < B.Key; });
	for (const TPair<float, AFGTrainStationIdentifier*>& Each : Found)
	{
		Stops.Add(Each.Value);
	}
	return Stops;
}

const AFGTrain* ASTSubsystem::FindOncoming(const AFGTrain* Train, const AFGTrainStationIdentifier* From, const TArray<AFGTrainStationIdentifier*>& Stops)
{
	if (Stops.Num() == 0 || !IsOneLine(Train, From, Stops[0]))
	{
		return nullptr;
	}
	const FLineCheck* Check = mLineChecks.Find(FString::Printf(TEXT("%p>%p:%d"), From, Stops[0], IsPushPull(Train) ? 1 : 0));
	TSet<const AFGBuildableRailroadTrack*> Watched = Check ? Check->Between : TSet<const AFGBuildableRailroadTrack*>();
	for (const AFGTrainStationIdentifier* Stop : Stops)
	{
		Watched.Append(GetStationTracks(Stop));
	}
	for (TActorIterator<AFGTrain> It(GetWorld()); It; ++It)
	{
		const AFGTrain* Each = *It;
		if (!IsValid(Each) || Each == Train || !Each->IsSelfDrivingEnabled() || Each->IsDocked())
		{
			continue;
		}
		const AFGRailroadTimeTable* TimeTable = Each->GetTimeTable();
		const AFGTrainStationIdentifier* Next = TimeTable && TimeTable->IsValidStop(TimeTable->GetCurrentStop())
			? TimeTable->GetStop(TimeTable->GetCurrentStop()).Station.Get() : nullptr;
		if (!Next || Next == From || Stops.Contains(Next))
		{
			continue;
		}
		for (const AFGRailroadVehicle* Vehicle : STLayout::GetVehicles(Each))
		{
			if (Vehicle && Watched.Contains(Vehicle->GetTrackPosition().Track.Get()))
			{
				return Each;
			}
		}
	}
	return nullptr;
}

AFGTrainStationIdentifier* ASTSubsystem::PickLineStop(const FSTTrainState& State, const AFGTrainStationIdentifier* From, const TArray<AFGTrainStationIdentifier*>& Stops,
	FString& OutWhy)
{
	if (const AFGTrain* Oncoming = FindOncoming(State.Train, From, Stops))
	{
		OutWhy = FString::Printf(TEXT("%s comes the other way along the line"), *STLayout::Name(Oncoming));
		return nullptr;
	}
	TArray<bool> Free;
	TArray<bool> WantedEarlier;
	TArray<FString> Taken;
	const double Since = State.bLineWait ? State.LineWaitSince : Now();
	for (AFGTrainStationIdentifier* Stop : Stops)
	{
		FString Who;
		Free.Add(IsStationFree(Stop, State.Train, &Who));
		// Trains waiting longer for it go first.
		const FSTTrainState* Earlier = mTrains.FindByPredicate([&](const FSTTrainState& Other)
		{
			return &Other != &State && Other.bLineWait && IsValid(Other.Train) && Other.LineWaitSince < Since
				&& Other.LineWaitFor.ContainsByPredicate([Stop](const TWeakObjectPtr<AFGTrainStationIdentifier>& Each) { return Each.Get() == Stop; });
		});
		WantedEarlier.Add(Earlier != nullptr);
		if (!Free.Last())
		{
			Taken.Add(FString::Printf(TEXT("%s (%s)"), *STLayout::Name(Stop), *Who));
		}
		else if (Earlier)
		{
			Taken.Add(FString::Printf(TEXT("%s (%s waits for it longer)"), *STLayout::Name(Stop), *STLayout::Name(Earlier->Train)));
		}
	}
	OutWhy = FString::Join(Taken, TEXT(", "));
	const int32 Pick = STServiceMath::PickFreeStop(Free, WantedEarlier);
	return Stops.IsValidIndex(Pick) ? Stops[Pick] : nullptr;
}

bool ASTSubsystem::BeginLineWaitIfTaken(FSTTrainState& State, AFGTrainStationIdentifier* From, int32 Leg)
{
	AFGTrain* Train = State.Train;
	if (!State.bManaged || mSettings.bObserveOnly || State.bHeld || State.bDepot || State.bLineWait || !State.bHasJob || State.Job.Kind != ESTJobKind::Loop
		|| !State.Job.Legs.IsValidIndex(Leg) || !From || !IsValid(Train) || Train->IsPlayerDriven())
	{
		return false;
	}
	const TArray<AFGTrainStationIdentifier*> Stops = GetLineStops(State, From, Leg);
	if (Stops.Num() == 0)
	{
		return false;
	}
	FString Why;
	AFGTrainStationIdentifier* Pick = PickLineStop(State, From, Stops, Why);
	if (Pick && Pick == State.Job.Legs[Leg].Station)
	{
		return false;
	}
	State.bLineWait = true;
	State.LineWaitSince = Now();
	State.LineWaitFor.Reset();
	for (AFGTrainStationIdentifier* Stop : Stops)
	{
		State.LineWaitFor.Add(Stop);
	}
	State.bLineWaitLogged = false;
	State.bLineWaitWarned = false;
	if (Train->IsSelfDrivingEnabled())
	{
		Train->SetSelfDrivingEnabled(false);
	}
	ST_LOG(Verbose, TEXT("LINE %s stops in %s before going on to %s: %s"), *STLayout::Name(Train), *STLayout::Name(From),
		Pick ? *FString::Printf(TEXT("%s instead"), *STLayout::Name(Pick)) : TEXT("a free station"), Why.IsEmpty() ? TEXT("its stop is another's") : *Why);
	UpdateTrainName(State);
	return true;
}

void ASTSubsystem::CheckLineWait(FSTTrainState& State)
{
	AFGTrain* Train = State.Train;
	if (!IsValid(Train))
	{
		State.bLineWait = false;
		State.LineWaitFor.Reset();
		return;
	}
	// A player in the driver's seat: the wait holds while the train is in the station it left; driving it out ends it.
	if (Train->IsPlayerDriven() && !Train->IsSelfDrivingEnabled())
	{
		if (!STLayout::IsTrainAt(Train, State.LastStation.Get()))
		{
			EndLineWait(State, TEXT("a player drove it out of the station"), false);
		}
		return;
	}
	if (Train->IsSelfDrivingEnabled())
	{
		EndLineWait(State, TEXT("a player switched its autopilot on"), false);
		return;
	}
	if (State.bHeld || State.bDepot || State.Phase == ESTTrainPhase::Parked || !State.bHasJob)
	{
		EndLineWait(State, TEXT("it was held, parked or has no job"), false);
		return;
	}
	if (State.Job.Kind != ESTJobKind::Loop)
	{
		EndLineWait(State, TEXT("its job is no service now"), true);
		return;
	}
	// Its dock is over but not yet counted (the job moves on to the next leg when it is).
	if (Train->IsDocked() || State.bWasDocked)
	{
		return;
	}
	AFGTrainStationIdentifier* From = State.LastStation.Get();
	if (!From || !STLayout::IsTrainAt(Train, From))
	{
		EndLineWait(State, TEXT("it doesn't stand in the station it left"), true);
		return;
	}
	const int32 Leg = State.Job.Leg;
	const TArray<AFGTrainStationIdentifier*> Stops = GetLineStops(State, From, Leg);
	if (Stops.Num() == 0)
	{
		EndLineWait(State, TEXT("its next stop isn't on one line with this station now"), true);
		return;
	}
	State.LineWaitFor.Reset();
	for (AFGTrainStationIdentifier* Stop : Stops)
	{
		State.LineWaitFor.Add(Stop);
	}
	FString Why;
	AFGTrainStationIdentifier* Pick = PickLineStop(State, From, Stops, Why);
	const double Waited = Now() - State.LineWaitSince;
	if (!Pick)
	{
		if (!State.bLineWaitLogged)
		{
			State.bLineWaitLogged = true;
			ST_LOG(Log, TEXT("LINE %s waits in %s, standing with its autopilot off, until a station for its next stop is free on the one line: %s"),
				*STLayout::Name(Train), *STLayout::Name(From), *Why);
		}
		if (!State.bLineWaitWarned && Waited >= LineWarnSeconds)
		{
			State.bLineWaitWarned = true;
			ST_LOG(Warning, TEXT("LINE %s has waited %.0f s in %s for %s. If every station on this line holds a train that waits for another of them, the line has as many trains as stations: it needs at least one station more than the trains running on it."),
				*STLayout::Name(Train), Waited, *STLayout::Name(From), *Why);
		}
		return;
	}
	FSTJobLeg& Current = State.Job.Legs[Leg];
	if (Pick != Current.Station)
	{
		FSTJobLeg Same;
		if (!MakeSameWork(Train, Current, Pick, Same))
		{
			EndLineWait(State, FString::Printf(TEXT("%s can't do its stop's work after all"), *STLayout::Name(Pick)), true);
			return;
		}
		AFGTrainStationIdentifier* Own = Current.GetPlannedStation();
		Same.PlannedStation = Pick == Own ? nullptr : Own;
		ST_LOG(Log, TEXT("LINE %s goes to %s for stop %d of job %d%s"), *STLayout::Name(Train), *STLayout::Name(Pick), Leg + 1, State.Job.Id,
			Pick == Own ? TEXT(", its own station again") : *FString::Printf(TEXT(" instead of %s (%s)"), *STLayout::Name(Own), *Why));
		Current = MoveTemp(Same);
		State.Job.Summary = SummarizeLegs(State.Job.Legs);
		WriteJob(State, TEXT("a free station on one line"));
	}
	EndLineWait(State, FString::Printf(TEXT("%s is free"), *STLayout::Name(Pick)), true);
}

void ASTSubsystem::EndLineWait(FSTTrainState& State, const FString& Why, bool bDrive)
{
	if (!State.bLineWait)
	{
		return;
	}
	AFGTrain* Train = State.Train;
	State.bLineWait = false;
	State.LineWaitFor.Reset();
	const double Waited = Now() - State.LineWaitSince;
	if (State.bLineWaitLogged)
	{
		ST_LOG(Log, TEXT("LINE %s goes on from %s after %.0f s: %s"), *STLayout::Name(Train), *STLayout::Name(State.LastStation.Get()), Waited, *Why);
	}
	else
	{
		ST_LOG(Verbose, TEXT("LINE %s goes on from %s after %.0f s: %s"), *STLayout::Name(Train), *STLayout::Name(State.LastStation.Get()), Waited, *Why);
	}
	if (bDrive && IsValid(Train) && State.bHasJob && !State.bHeld && !State.bDepot && State.Phase != ESTTrainPhase::Parked && !Train->IsPlayerDriven() && !Train->IsSelfDrivingEnabled())
	{
		Train->SetSelfDrivingEnabled(true);
	}
	UpdateTrainName(State);
}
