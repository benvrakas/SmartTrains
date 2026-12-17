#pragma once

#include "CoreMinimal.h"
#include "FGRailroadTimeTable.h"
#include "Templates/SubclassOf.h"
#include "STTypes.generated.h"

class AFGBuildableTrainPlatformCargo;
class AFGRailroadVehicle;
class AFGFreightWagon;
class AFGTrain;
class AFGTrainStationIdentifier;
class AFGLocomotive;
class UFGItemDescriptor;

// What a freight or fluid platform does for SmartTrains.
UENUM()
enum class ESTRole : uint8
{
	// Vanilla: the platform keeps its own load/unload setting and SmartTrains ignores it.
	Off,
	// The platform's items are picked up by managed trains.
	Supply,
	// Managed trains deliver the platform's items; its station's unloading platforms make a car pattern.
	Demand,
	// Managed trains switching patterns unload cargo here that their old consumer had no room for; any item.
	Sink,
};

// How a service gets trains when there aren't enough for every service's full need (Docs/Architecture.md, "Priority").
// Set per Demand platform; a service runs at its platforms' highest, raised by what the factories they feed need.
UENUM()
enum class ESTPriority : uint8
{
	// Trains only once every Medium and High service has its full need.
	Low,
	// The default: shares what High services leave, by need.
	Medium,
	// Takes trains from Medium and Low services until it has its full need.
	High,
};

// What a managed train is doing.
UENUM()
enum class ESTTrainPhase : uint8
{
	// No service: its timetable as it was (driving on to its next station, where it is stopped).
	Idle,
	// Following its job's stops.
	Working,
	// Standing still with self-driving switched off by SmartTrains (held, or no consumer it fits).
	Parked,
};

// What a job is for.
UENUM()
enum class ESTJobKind : uint8
{
	// The train's service: its suppliers, then its consumer, repeated by its timetable.
	Loop,
	// Switching patterns: what it holds goes to the consumer it served before.
	Deliver,
	// Switching patterns: what its old consumer had no room for goes to a Sink platform.
	Sink,
};

namespace STNames
{
	SMARTTRAINS_API const TCHAR* Role(ESTRole Role);
	SMARTTRAINS_API const TCHAR* Priority(ESTPriority Priority);
	// True for roles whose platforms managed trains unload at (Demand, Sink).
	SMARTTRAINS_API bool Unloads(ESTRole Role);
	SMARTTRAINS_API const TCHAR* Phase(ESTTrainPhase Phase);
	SMARTTRAINS_API const TCHAR* JobKind(ESTJobKind Kind);
	SMARTTRAINS_API TOptional<ESTRole> ParseRole(const FString& Text);
	// Reads "low", "medium" or "high" (any case).
	SMARTTRAINS_API TOptional<ESTPriority> ParsePriority(const FString& Text);
	// Returns the item's display name, or "any item" for null.
	SMARTTRAINS_API FString Item(TSubclassOf<UFGItemDescriptor> Item);
	// Returns true for liquids and gases.
	SMARTTRAINS_API bool IsFluid(TSubclassOf<UFGItemDescriptor> Item);
	// Formats an amount in the item's unit: items, or m³ for fluids (inventories count fluids in litres).
	SMARTTRAINS_API FString Amount(TSubclassOf<UFGItemDescriptor> Item, double Amount);
	// " (25 % now)" after a supplier's most rate while it can make only that share of it now (FSTSupplier::Running);
	// empty at its full rate.
	SMARTTRAINS_API FString Now(double Running);
	// A rate in car loads per minute, with two significant digits below 0.1 so a small rate never reads 0.00.
	SMARTTRAINS_API FString Loads(double PerMinute);
	// A rate a player reads: items (or m3) per minute for one item, else car loads per minute (a mix of items).
	SMARTTRAINS_API FString Rate(TSubclassOf<UFGItemDescriptor> Item, int32 ItemCount, double CarLoadsPerMinute);
	// Trains on a service against its share: "2 of 3", or "3 (2 needed)" while it has more than its share.
	SMARTTRAINS_API FString TrainCount(int32 Trains, int32 Target);
}

// One item a platform supplies or demands. A Sink platform has one rule with no item (it takes anything).
USTRUCT()
struct SMARTTRAINS_API FSTItemRule
{
	GENERATED_BODY()

	UPROPERTY(SaveGame)
	TSubclassOf<UFGItemDescriptor> Item;
};

// What a car carries (Docs/Architecture.md, "Cargo"): one item, or a sushi group, the items one platform is set to
// together. A group is a cargo of its own, as if it were an item not in the game: only platforms set to exactly its items
// supply or take it.
struct SMARTTRAINS_API FSTCargo
{
	// Sorted by class name, each once.
	TArray<TWeakObjectPtr<UClass>> Items;

	// The cargo of a platform's rules (an any-item rule adds nothing).
	static FSTCargo Of(const TArray<FSTItemRule>& Rules);
	static FSTCargo Of(UClass* Item);
	bool IsSet() const { return Items.Num() > 0; }
	bool IsGroup() const { return Items.Num() > 1; }
	bool Contains(const UClass* Item) const;
	// The item shown for it (its icon): its first item.
	UClass* GetFirst() const { return Items.Num() > 0 ? Items[0].Get() : nullptr; }
	bool operator==(const FSTCargo& Other) const { return Items == Other.Items; }
	bool operator!=(const FSTCargo& Other) const { return !(*this == Other); }
	friend uint32 GetTypeHash(const FSTCargo& Cargo)
	{
		uint32 Hash = 0;
		for (const TWeakObjectPtr<UClass>& Item : Cargo.Items)
		{
			Hash = HashCombine(Hash, GetTypeHash(Item));
		}
		return Hash;
	}
};

namespace STNames
{
	// Returns a one-line summary such as "Supply: Iron Plate", "Demand: Sushi: Fused Modular Frame + 6", or "Off".
	SMARTTRAINS_API FString Settings(ESTRole InRole, const TArray<FSTItemRule>& InItems);
	// A cargo's name: its item's, or for a sushi group of Count items whose first is First "Sushi: First + (Count - 1)".
	SMARTTRAINS_API FString Cargo(TSubclassOf<UFGItemDescriptor> First, int32 Count);
	SMARTTRAINS_API FString Cargo(const FSTCargo& Cargo);
}

// A platform's SmartTrains settings.
USTRUCT()
struct SMARTTRAINS_API FSTPlatformConfig
{
	GENERATED_BODY()

	UPROPERTY(SaveGame)
	TObjectPtr<AFGBuildableTrainPlatformCargo> Platform = nullptr;

	UPROPERTY(SaveGame)
	ESTRole Role = ESTRole::Off;

	// Several items make a sushi group: one cargo, carried mixed (FSTCargo).
	UPROPERTY(SaveGame)
	TArray<FSTItemRule> Items;

	// Demand platforms: how the service unloading here gets trains (ESTPriority).
	UPROPERTY(SaveGame)
	ESTPriority Priority = ESTPriority::Medium;

	// Load/unload setting the platform had before it got a role, put back when the role is removed.
	UPROPERTY(SaveGame)
	bool bOriginalLoadMode = false;

	UPROPERTY(SaveGame)
	bool bHasOriginalLoadMode = false;

	// The machines its belts or pipes reached when it was last set up from them (Autodetect, station set-up or the
	// migration): their recipes give its rate when the factory scan gives none.
	UPROPERTY(SaveGame)
	TArray<TObjectPtr<AActor>> Machines;

	// Who last changed the settings, for the log and readouts.
	UPROPERTY(SaveGame)
	FString EditedBy;

	// Returns the rule for Item, or the any-item rule of a sink, or nullptr.
	const FSTItemRule* FindRule(TSubclassOf<UFGItemDescriptor> Item) const;
};

// A station's priority as builds before 0.81.0 keep it (FSTPlatformConfig::Priority since).
USTRUCT()
struct SMARTTRAINS_API FSTStationConfig
{
	GENERATED_BODY()

	UPROPERTY(SaveGame)
	TObjectPtr<AFGTrainStationIdentifier> Station = nullptr;

	// Written on save as its Demand platforms' highest; read once when loading a save from before 0.81.0.
	UPROPERTY(SaveGame)
	ESTPriority Priority = ESTPriority::Medium;
};

// How the station set-up names stations (Docs/Architecture.md, "Station set-up"), per world. {area}, {product}, {for},
// {role}, {n} and {rate} are filled in ({for}: what the factory makes from the one item a station unloads); empty ones and
// their brackets drop out.
USTRUCT()
struct SMARTTRAINS_API FSTNamingConfig
{
	GENERATED_BODY()

	UPROPERTY(SaveGame)
	FString Format = TEXT("{area} {product} {for} {role} {n} ({rate})");

	// {role} for a station that only loads, one that unloads several items (a factory's inputs), one that unloads one
	// item, and one that does both.
	UPROPERTY(SaveGame)
	FString SupplyWord = TEXT("Out");

	UPROPERTY(SaveGame)
	FString FactoryWord = TEXT("In");

	UPROPERTY(SaveGame)
	FString ConsumerWord = TEXT("In");

	UPROPERTY(SaveGame)
	FString MixedWord;

	// {product} for a station whose cargo platforms are all Sinks (it has no {role} or {rate}).
	UPROPERTY(SaveGame)
	FString SinkWord = TEXT("Sink");
};

// What one car loads or unloads at one stop of a job.
USTRUCT()
struct SMARTTRAINS_API FSTCarWork
{
	GENERATED_BODY()

	UPROPERTY(SaveGame)
	TObjectPtr<AFGRailroadVehicle> Car = nullptr;

	UPROPERTY(SaveGame)
	TSubclassOf<UFGItemDescriptor> Item;

	UPROPERTY(SaveGame)
	bool bLoad = false;

	// A full car of the item.
	UPROPERTY(SaveGame)
	int32 PlannedAmount = 0;

	// The platform the car stands beside there.
	UPROPERTY(SaveGame)
	TObjectPtr<AFGBuildableTrainPlatformCargo> Platform = nullptr;

	// Amount actually moved at the last visit, filled in when the train leaves.
	UPROPERTY(SaveGame)
	int32 MovedAmount = 0;
};

// One stop of a job.
USTRUCT()
struct SMARTTRAINS_API FSTJobLeg
{
	GENERATED_BODY()

	UPROPERTY(SaveGame)
	TObjectPtr<AFGTrainStationIdentifier> Station = nullptr;

	// Per car: what it loads or unloads here.
	UPROPERTY(SaveGame)
	TArray<FSTCarWork> Work;

	// Cars told to skip this stop through Freight Car Control.
	UPROPERTY(SaveGame)
	TArray<TObjectPtr<AFGRailroadVehicle>> SkipCars;

	// The service's own station for this stop while the train goes to another doing the same work, because its own was
	// taken on one line (Docs/Architecture.md, "One line"); null otherwise.
	UPROPERTY(SaveGame)
	TObjectPtr<AFGTrainStationIdentifier> PlannedStation = nullptr;

	// The service's own station for this stop: PlannedStation while the train goes to another, else Station.
	AFGTrainStationIdentifier* GetPlannedStation() const;
	// Items loaded (bLoad) or unloaded here, each once.
	TArray<UClass*> GetItems(bool bWantLoad) const;
	// Total planned or moved amount of the loads or unloads here.
	int32 GetPlanned(bool bWantLoad) const;
	int32 GetMoved(bool bWantLoad) const;
	bool HasWork() const { return Work.Num() > 0; }
};

// The items one freight car carries in its train's pattern (empty: none).
USTRUCT()
struct SMARTTRAINS_API FSTCarItems
{
	GENERATED_BODY()

	UPROPERTY(SaveGame)
	TArray<TSubclassOf<UFGItemDescriptor>> Items;
};

// Which service a train runs (Docs/Architecture.md, "Services"): the consumer stations whose flows make it. A train
// keeps its service by it from one service plan to the next.
USTRUCT()
struct SMARTTRAINS_API FSTLoopKey
{
	GENERATED_BODY()

	// Its consumer stations, in no set order (a merged service has several).
	UPROPERTY(SaveGame)
	TArray<TObjectPtr<AFGTrainStationIdentifier>> Pulls;

	// The supplier station of a push service, which 0.83.0 to 0.85.0 had; a key with one names no service now.
	UPROPERTY(SaveGame)
	TArray<TObjectPtr<AFGTrainStationIdentifier>> Pushes;

	bool IsEmpty() const { return Pulls.Num() == 0 && Pushes.Num() == 0; }
	// Its first consumer station, or null.
	AFGTrainStationIdentifier* GetFirst() const;
	// Whether Station is one of its consumers.
	bool Contains(const AFGTrainStationIdentifier* Station) const;
	// Its consumers' names, "A + B".
	FString GetName() const;
	// The same stations, in any order.
	bool operator==(const FSTLoopKey& Other) const;
	bool operator!=(const FSTLoopKey& Other) const { return !(*this == Other); }
};

// A managed train's work: stops in order, written into its timetable. A service job (ESTJobKind::Loop) repeats; Deliver
// and Sink end after their last stop.
USTRUCT()
struct SMARTTRAINS_API FSTJob
{
	GENERATED_BODY()

	UPROPERTY(SaveGame)
	int32 Id = 0;

	UPROPERTY(SaveGame)
	ESTJobKind Kind = ESTJobKind::Loop;

	UPROPERTY(SaveGame)
	TArray<FSTJobLeg> Legs;

	// Index of the leg the train is heading to or docked at.
	UPROPERTY(SaveGame)
	int32 Leg = 0;

	UPROPERTY(SaveGame)
	double StartedAt = 0.0;

	UPROPERTY(SaveGame)
	double LegStartedAt = 0.0;

	// The station it is for: its service's anchor, its consumer or its supplier (service job), where the cargo goes back
	// to (Deliver) or is sunk (Sink).
	UPROPERTY(SaveGame)
	TObjectPtr<AFGTrainStationIdentifier> AnchorStation = nullptr;

	// Service job: the service it runs.
	UPROPERTY(SaveGame)
	FSTLoopKey Loop;

	// Rounds run so far.
	UPROPERTY(SaveGame)
	int32 Rounds = 0;

	// One line for logs and readouts.
	UPROPERTY(SaveGame)
	FString Summary;

	// The first leg that loads (bLoad) or unloads anything; INDEX_NONE if none.
	int32 GetFirstLeg(bool bLoad) const;
};

// SmartTrains' state for one train.
USTRUCT()
struct SMARTTRAINS_API FSTTrainState
{
	GENERATED_BODY()

	// CarSets as plain classes, one list per car.
	TArray<TArray<UClass*>> GetPattern() const
	{
		TArray<TArray<UClass*>> Out;
		for (const FSTCarItems& Car : CarSets)
		{
			TArray<UClass*>& Items = Out.AddDefaulted_GetRef();
			for (const TSubclassOf<UFGItemDescriptor>& Item : Car.Items)
			{
				Items.Add(Item.Get());
			}
		}
		return Out;
	}
	// True when no car has items given.
	bool IsPatternOpen() const
	{
		return !CarSets.ContainsByPredicate([](const FSTCarItems& Car) { return Car.Items.Num() > 0; });
	}
	// "Iron Plate | Wire | - | Wire", or "open" when no car has items.
	FString DescribePattern() const
	{
		TArray<FString> Parts;
		for (const FSTCarItems& Car : CarSets)
		{
			TArray<FString> Names;
			for (const TSubclassOf<UFGItemDescriptor>& Item : Car.Items)
			{
				Names.Add(STNames::Item(Item));
			}
			Parts.Add(Names.Num() > 0 ? FString::Join(Names, TEXT(" + ")) : FString(TEXT("-")));
		}
		return IsPatternOpen() ? FString(TEXT("open")) : FString::Join(Parts, TEXT(" | "));
	}
	// True if Station is the one the train last left and it hasn't docked anywhere since: a job starting there turns it
	// round (Docs/Architecture.md, "No way back").
	bool HasJustLeft(const AFGTrainStationIdentifier* Station) const;

	UPROPERTY(SaveGame)
	TObjectPtr<AFGTrain> Train = nullptr;

	UPROPERTY(SaveGame)
	bool bManaged = false;

	// Never managed and never proposed by the migration tool.
	UPROPERTY(SaveGame)
	bool bKeepVanilla = false;

	UPROPERTY(SaveGame)
	ESTTrainPhase Phase = ESTTrainPhase::Idle;

	UPROPERTY(SaveGame)
	bool bHasJob = false;

	// Held by a player (locomotive menu Hold): autopilot off, no service given, until Resume.
	UPROPERTY(SaveGame)
	bool bHeld = false;

	UPROPERTY(SaveGame)
	FSTJob Job;

	// The service the train is given (Docs/Architecture.md, "Services"); empty if none.
	UPROPERTY(SaveGame)
	FSTLoopKey Loop;

	// Its service's first station, for builds before 0.80.0: written on save, read on load when Loop is empty.
	UPROPERTY(SaveGame)
	TObjectPtr<AFGTrainStationIdentifier> LoopConsumer = nullptr;

	// It left its service's consumer last time still holding cargo for it: the consumer had no room (not saved).
	bool bConsumerFull = false;

	// A player just managed it and it joined the nearest service (ASTSubsystem::JoinNearestService): while it settles
	// there it is one train over that service's target, so no other train moves for it (not saved).
	bool bJoined = false;

	// Its consumer's use doesn't need it now: it waits at a depot signal (or is on its way there), still on that service.
	UPROPERTY(SaveGame)
	bool bDepot = false;

	// Station the train last docked at, and when it left (game seconds).
	UPROPERTY(SaveGame)
	TObjectPtr<AFGTrainStationIdentifier> LastStation = nullptr;

	UPROPERTY(SaveGame)
	double LastDepartureAt = 0.0;

	// Switching patterns: when it started clearing cargo its new service doesn't carry (game seconds), -1 when not.
	UPROPERTY(SaveGame)
	double ClearingSince = -1.0;

	// Switching patterns: the consumers it delivered leftover cargo to since ClearingSince; it doesn't go back to them.
	TSet<TWeakObjectPtr<AFGTrainStationIdentifier>> ClearTried;

	// Timetable and autopilot the train had before it was managed, put back when management ends.
	UPROPERTY(SaveGame)
	TArray<FTimeTableStop> SavedStops;

	UPROPERTY(SaveGame)
	int32 SavedCurrentStop = 0;

	UPROPERTY(SaveGame)
	bool bSavedSelfDriving = false;

	UPROPERTY(SaveGame)
	bool bHasSaved = false;

	// Name before SmartTrains showed its service in it.
	UPROPERTY(SaveGame)
	FText OriginalName;

	UPROPERTY(SaveGame)
	bool bRenamed = false;

	// Stations of the timetable SmartTrains last wrote, to notice changes made by others.
	UPROPERTY(SaveGame)
	TArray<TObjectPtr<AFGTrainStationIdentifier>> WrittenStations;

	// The items each freight car carries on its service, front to back (Docs/Architecture.md, "Car patterns").
	UPROPERTY(SaveGame)
	TArray<FSTCarItems> CarSets;

	// Runtime only: the name SmartTrains last gave the train, to notice a player renaming it.
	FString LastWrittenName;
	// Runtime only: one key per stop SmartTrains last wrote (station, rules, skipped cars), to skip rewriting the same.
	TArray<FString> WrittenStopKeys;
	// Runtime only: when it was given its service's consumer; within one round trip of that it isn't moved again.
	double ServiceSince = 0.0;
	// Runtime only: docking state at the last check, when the current dock began, and where.
	bool bWasDocked = false;
	double DockedAt = 0.0;
	TWeakObjectPtr<AFGTrainStationIdentifier> DockedStation;
	// Runtime only: the cars that skip the stop the train is docked at, to write that stop again ahead of a new job.
	TArray<TObjectPtr<AFGRailroadVehicle>> DockedSkipCars;
	// Runtime only: when SmartTrains last told the train to drive, for the stuck report.
	double LastCommandAt = 0.0;
	// Runtime only: the game's self-driving error now, since when, and the one last logged (0 = none).
	uint8 SelfDrivingError = 0;
	double SelfDrivingErrorSince = 0.0;
	uint8 LastSelfDrivingError = 0;
	// Runtime only: a lasting invalid-stop error was acted on (its timetable written again).
	bool bInvalidStopHandled = false;
	// Runtime only: a player in the driver's seat at the last check (0 none, 1 with autopilot on, 2 driving by hand).
	uint8 PlayerAboard = 0;
	// Runtime only: timetable changes by others this minute, and when the count started.
	int32 ExternalChanges = 0;
	double ExternalChangesSince = 0.0;
	// Runtime only: why it has no service, for readouts; empty when it has one.
	FString IdleReason;
	// Runtime only: without a service, it drives on to its timetable's next station and stops there, never on the line.
	bool bStopAtStation = false;
	// It stands in its service's anchor station (a consumer, or a push service's supplier) with its autopilot off between
	// docks (Docs/Architecture.md, "Leaving the anchor"), where, and the timetable stop it goes on to. Named for
	// consumers, as saves keep them by name.
	UPROPERTY(SaveGame)
	bool bConsumerStanding = false;
	UPROPERTY(SaveGame)
	TObjectPtr<AFGTrainStationIdentifier> ConsumerWaitStation = nullptr;
	UPROPERTY(SaveGame)
	int32 ConsumerNextStop = INDEX_NONE;
	// Runtime only: it is at its service's anchor and SmartTrains decides when it leaves; since when, when it was last
	// checked, and whether its wait was logged.
	bool bConsumerWait = false;
	double ConsumerWaitSince = 0.0;
	double ConsumerCheckedAt = 0.0;
	bool bConsumerWaitLogged = false;
	// Runtime only: why it waits there, for readouts.
	FString ConsumerWaitWhy;
	// Runtime only: when it was set to dock again where it stands (autopilot on until that dock is over); 0 if not.
	double ConsumerRedockAt = 0.0;
	// It stands in a station with its autopilot off until a station for its next stop is free on the one line between
	// them (Docs/Architecture.md, "One line").
	UPROPERTY(SaveGame)
	bool bLineWait = false;
	// Runtime only: since when, the stations it may go on to (its own first), and whether the wait and a long wait were
	// logged.
	double LineWaitSince = 0.0;
	TArray<TWeakObjectPtr<AFGTrainStationIdentifier>> LineWaitFor;
	bool bLineWaitLogged = false;
	bool bLineWaitWarned = false;
};

// Which vehicle stood beside each platform of a station the last time a train docked there.
USTRUCT()
struct SMARTTRAINS_API FSTDockMap
{
	GENERATED_BODY()

	UPROPERTY(SaveGame)
	TObjectPtr<AFGTrain> Train = nullptr;

	UPROPERTY(SaveGame)
	TObjectPtr<AFGTrainStationIdentifier> Station = nullptr;

	// Index = position of the platform counted from the station (0 = next to it); null where no vehicle docked.
	UPROPERTY(SaveGame)
	TArray<TObjectPtr<AFGRailroadVehicle>> Vehicles;

	// The train's vehicles in order when it was seen; the map is only used while they are the same. Empty in maps
	// from 0.1.0 to 0.3.0 saves, which are checked by vehicle set only.
	UPROPERTY(SaveGame)
	TArray<TObjectPtr<AFGRailroadVehicle>> Consist;

	// The locomotive that docked (the train's lead), which says which way round the train stood. Null in maps from
	// saves before 0.4.0, which are told apart by the first docked vehicle.
	UPROPERTY(SaveGame)
	TObjectPtr<AFGLocomotive> Locomotive = nullptr;
};

// Learned travel time between two stations.
USTRUCT()
struct SMARTTRAINS_API FSTTripTime
{
	GENERATED_BODY()

	UPROPERTY(SaveGame)
	TObjectPtr<AFGTrainStationIdentifier> From = nullptr;

	UPROPERTY(SaveGame)
	TObjectPtr<AFGTrainStationIdentifier> To = nullptr;

	// The trip on a clear way: the second fastest of Recent (LearnTrip).
	UPROPERTY(SaveGame)
	float Seconds = 0.f;

	UPROPERTY(SaveGame)
	int32 Samples = 0;

	// The last trips' times, oldest first. [s]
	UPROPERTY(SaveGame)
	TArray<float> Recent;
};

// Learned stay at a station.
USTRUCT()
struct SMARTTRAINS_API FSTDwellTime
{
	GENERATED_BODY()

	UPROPERTY(SaveGame)
	TObjectPtr<AFGTrainStationIdentifier> Station = nullptr;

	UPROPERTY(SaveGame)
	float Seconds = 0.f;

	UPROPERTY(SaveGame)
	int32 Samples = 0;
};

// What the last migration changed, so it can be undone.
USTRUCT()
struct SMARTTRAINS_API FSTMigrationUndo
{
	GENERATED_BODY()

	UPROPERTY(SaveGame)
	bool bValid = false;

	// Platform settings before the migration (Role Off where there were none).
	UPROPERTY(SaveGame)
	TArray<FSTPlatformConfig> Platforms;

	// Trains the migration put under management.
	UPROPERTY(SaveGame)
	TArray<TObjectPtr<AFGTrain>> Trains;

	// Stations the migration renamed, and their names before.
	UPROPERTY(SaveGame)
	TArray<TObjectPtr<AFGTrainStationIdentifier>> RenamedStations;

	UPROPERTY(SaveGame)
	TArray<FString> OldNames;

	UPROPERTY(SaveGame)
	FString AppliedBy;
};
