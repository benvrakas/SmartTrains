#pragma once

#include "CoreMinimal.h"
#include "STTypes.h"
#include "Resources/FGItemDescriptor.h"
#include "STViews.generated.h"

class AFGBuildableTrainPlatformCargo;
class AFGTrain;
class AFGTrainStationIdentifier;

// One vehicle of a train in train order, as the UI draws it: a locomotive, or a freight car with the item it carries
// on its service (else what it holds), what it holds of it, how much fits and where it loads and unloads.
USTRUCT()
struct SMARTTRAINS_API FSTCarView
{
	GENERATED_BODY()

	UPROPERTY()
	bool bLocomotive = false;

	// Freight cars from the front, as the log names them ("car 2"); 0 for a locomotive.
	UPROPERTY()
	int32 Number = 0;

	// None: a car its service doesn't use that holds nothing. A sushi car shows its cargo's first item, and ItemCount its
	// items (STNames::Cargo).
	UPROPERTY()
	TSubclassOf<UFGItemDescriptor> Item;

	UPROPERTY()
	int32 ItemCount = 1;

	UPROPERTY()
	int32 Amount = 0;

	UPROPERTY()
	int32 Capacity = 0;

	UPROPERTY()
	bool bFluid = false;

	// Its cargo moves now (docked where it loads or unloads).
	UPROPERTY()
	bool bActive = false;

	// Its stops by number in the service list: "Loads at 1 · unloads at 3"; empty when its service doesn't use it.
	UPROPERTY()
	FString Work;
};

// One stop of a train's service.
USTRUCT()
struct SMARTTRAINS_API FSTStopView
{
	GENERATED_BODY()

	UPROPERTY()
	FString Station;

	// 0 picks up, 1 delivers, 2 drives there.
	UPROPERTY()
	uint8 Kind = 0;

	UPROPERTY()
	TArray<TSubclassOf<UFGItemDescriptor>> Items;

	UPROPERTY()
	bool bCurrent = false;

	UPROPERTY()
	bool bDocked = false;
};

// One platform of a station, in order from the station.
USTRUCT()
struct SMARTTRAINS_API FSTPlatformChip
{
	GENERATED_BODY()

	UPROPERTY()
	int32 Index = 0;

	UPROPERTY()
	ESTRole Role = ESTRole::Off;

	// Its cargo's items (FSTCargo order): several are a sushi group, shown as one (STNames::Cargo).
	UPROPERTY()
	TArray<TSubclassOf<UFGItemDescriptor>> Items;

	UPROPERTY()
	bool bFluid = false;

	// Demand platforms: its priority, and the one it runs at (FSTServiceSlot::Effective).
	UPROPERTY()
	ESTPriority Priority = ESTPriority::Medium;

	UPROPERTY()
	ESTPriority Effective = ESTPriority::Medium;
};

// Where a consumer's cargo comes from, or what a supplier station offers of one cargo.
USTRUCT()
struct SMARTTRAINS_API FSTSourceView
{
	GENERATED_BODY()

	UPROPERTY()
	FString Station;

	// Its cargo's first item, and ItemCount its items (STNames::Cargo).
	UPROPERTY()
	TSubclassOf<UFGItemDescriptor> Item;

	UPROPERTY()
	int32 ItemCount = 1;

	// Travel from there to the consumer, -1 if not known. [s]
	UPROPERTY()
	float Seconds = -1.f;

	// A supplier's most rate, -1 if not known, and what services take of it. [car loads/min]
	UPROPERTY()
	float Rate = -1.f;

	// A supplier's share of its most rate it can make now (FSTSupplier::Running).
	UPROPERTY()
	float Running = 1.f;

	UPROPERTY()
	float Taken = 0.f;

	// Trains on the consumer's service and how many of them wait at a depot, -1 where the row isn't a service.
	UPROPERTY()
	int32 Trains = -1;

	UPROPERTY()
	int32 AtDepot = 0;
};

// One stop of a due train on its way to the station: where it is and when the train docks there.
USTRUCT()
struct SMARTTRAINS_API FSTStopView
{
	GENERATED_BODY()

	UPROPERTY()
	FString Station;

	// The station building's location. [cm]
	UPROPERTY()
	FVector Where = FVector::ZeroVector;

	// Until it docks there: 0 docked now, -1 not known. [s]
	UPROPERTY()
	float Seconds = -1.f;
};

// A train due at a station or platform: docked there now, on its way, or due after other stops of its job.
USTRUCT()
struct SMARTTRAINS_API FSTArrivalView
{
	GENERATED_BODY()

	UPROPERTY()
	FString Train;

	// Until it docks here: 0 docked now, -1 not known (it stops at After first and how long isn't known). [s]
	UPROPERTY()
	float Seconds = -1.f;

	// The station it stops at before this one, empty when it is docked here or on its way here.
	UPROPERTY()
	FString After;

	// What it does here: "loads Silica", "unloads Coal, Iron Ore".
	UPROPERTY()
	FString Doing;

	// Its front vehicle's location [cm] and speed [km/h].
	UPROPERTY()
	FVector Where = FVector::ZeroVector;

	UPROPERTY()
	float Speed = 0.f;

	// This station's location. [cm]
	UPROPERTY()
	FVector Here = FVector::ZeroVector;

	// Its stops from the current one up to this station (the last), empty when its stops aren't known yet.
	UPROPERTY()
	TArray<FSTStopView> Stops;
};

// What the server sends a player's menu about one platform (Docs/Architecture.md, "UI").
USTRUCT()
struct SMARTTRAINS_API FSTPlatformView
{
	GENERATED_BODY()

	UPROPERTY()
	TObjectPtr<AFGBuildableTrainPlatformCargo> Platform = nullptr;

	// "Freight platform 2 of Iron Hub".
	UPROPERTY()
	FString Title;

	UPROPERTY()
	bool bOnStation = false;

	UPROPERTY()
	bool bFluid = false;

	UPROPERTY()
	ESTRole Role = ESTRole::Off;

	UPROPERTY()
	TArray<FSTItemRule> Items;

	// Demand platforms: its priority, and when it runs at a higher one, why ("Runs as High: ...").
	UPROPERTY()
	ESTPriority Priority = ESTPriority::Medium;

	UPROPERTY()
	FString PriorityNote;

	// One readout per entry of Items: stock, rate, batch or target.
	UPROPERTY()
	TArray<FString> ItemLines;

	// Trains on the way, recent jobs, and why nothing is coming.
	UPROPERTY()
	TArray<FString> Lines;

	UPROPERTY()
	FString EditedBy;

	UPROPERTY()
	bool bFcc = false;

	// Its item's most rate here (supplied, or used by the consumer), -1 if not known. [per minute]
	UPROPERTY()
	float RatePerMinute = -1.f;

	// Services taking from it (Supply) or trains on the services bringing its items (Demand).
	UPROPERTY()
	int32 Services = 0;

	// Supply: each service taking one of its items from its station (Station is the service's name, Taken that service's
	// take from this station, Rate what the service carries of the item). Demand: each supplier of its items
	// (ASTSubsystem::FindSuppliersOf).
	UPROPERTY()
	TArray<FSTSourceView> Links;

	// Trains due to load or unload at this platform: docked first, then soonest first, those with no time last.
	UPROPERTY()
	TArray<FSTArrivalView> Arrivals;

	// Last edit number of this player the server had applied when it made the view.
	UPROPERTY()
	int32 AppliedEdit = 0;
};

// A platform's settings as players copy them (copy to the station, the clipboard): a player's clipboard keeps one per
// cargo form, as the game keeps one per building kind.
USTRUCT()
struct SMARTTRAINS_API FSTPlatformSettings
{
	GENERATED_BODY()

	UPROPERTY()
	bool bValid = false;

	UPROPERTY()
	ESTRole Role = ESTRole::Off;

	UPROPERTY()
	TArray<FSTItemRule> Items;

	UPROPERTY()
	ESTPriority Priority = ESTPriority::Medium;
};

// What the server sends the locomotive menu about one train.
USTRUCT()
struct SMARTTRAINS_API FSTTrainView
{
	GENERATED_BODY()

	UPROPERTY()
	TObjectPtr<AFGTrain> Train = nullptr;

	UPROPERTY()
	bool bManaged = false;

	UPROPERTY()
	bool bKeepVanilla = false;

	// Held by a player (Hold / Resume), and whether it has a job to cancel.
	UPROPERTY()
	bool bHeld = false;

	UPROPERTY()
	bool bHasJob = false;

	// Why it can't be managed, empty if it can.
	UPROPERTY()
	FString CannotManage;

	// One line: phase and job.
	UPROPERTY()
	FString Status;

	// Job legs and cargo.
	UPROPERTY()
	TArray<FString> Lines;

	// 0 not managed, 1 on its service, 2 switching patterns, 3 held, 4 no service, 5 at or heading to a depot signal.
	UPROPERTY()
	uint8 State = 0;

	// Its consumer, empty without one.
	UPROPERTY()
	FString Consumer;

	UPROPERTY()
	TArray<FSTCarView> Cars;

	UPROPERTY()
	TArray<FSTStopView> Stops;

	// Its consumer's service: trains on it, the share it should have, how many wait at a depot signal now.
	UPROPERTY()
	int32 PatternTrains = 0;

	UPROPERTY()
	int32 PatternTarget = 0;

	UPROPERTY()
	int32 PatternAtDepot = 0;

	// Its consumer's most rate [car loads/min], the service's round trip [s] and the share of its machines wanting input.
	UPROPERTY()
	float Rate = 0.f;

	UPROPERTY()
	float RoundTrip = 0.f;

	UPROPERTY()
	float Use = 1.f;

	// Until it gets to its current stop, -1 if not known, 0 docked there. [s]
	UPROPERTY()
	float NextSeconds = -1.f;

	UPROPERTY()
	int32 AppliedEdit = 0;
};

// A service a station takes part in, for the station menu (Docs/Architecture.md, "Station menu"): its own (it is the
// service's consumer) or one loading or unloading there.
USTRUCT()
struct SMARTTRAINS_API FSTServiceView
{
	GENERATED_BODY()

	// Its consumers' names, "A + B".
	UPROPERTY()
	FString Name;

	// The station is one of its consumers; else the station loads Items on it, Taken in all. [car loads/min]
	UPROPERTY()
	bool bOwn = false;

	// The cargos' names.
	UPROPERTY()
	TArray<FString> Items;

	UPROPERTY()
	float Taken = 0.f;

	// Its stations in the order its trains run them, from where they stand between rounds.
	UPROPERTY()
	TArray<FString> Route;

	// A car per platform position (a shared car once), by its cargo's first item.
	UPROPERTY()
	TArray<TSubclassOf<UFGItemDescriptor>> Cars;

	UPROPERTY()
	int32 Trains = 0;

	UPROPERTY()
	int32 Target = 0;

	UPROPERTY()
	int32 AtDepot = 0;

	// Its priority, and why it runs above its platforms' own (FSTService::DescribeRaise).
	UPROPERTY()
	ESTPriority Priority = ESTPriority::Medium;

	UPROPERTY()
	FString PriorityNote;

	// Its busiest slot's rate [car loads/min], its round trip [s], and its share of all managed trains' need (-1 if it
	// has none). [0..1]
	UPROPERTY()
	float Rate = 0.f;

	UPROPERTY()
	float RoundTrip = 0.f;

	UPROPERTY()
	float Share = -1.f;

	// Share of its machines that want input now. [0..1]
	UPROPERTY()
	float Use = 1.f;

	UPROPERTY()
	FString Problem;

	// A relay running below its full rate: "Runs at 40 %: ..." (Docs/Architecture.md, "Relays").
	UPROPERTY()
	FString RunNote;

	// A relay no service needs the output of now: it gets no trains, and that is right.
	UPROPERTY()
	bool bIdle = false;
};

// What the server sends the station menu about one station and the network.
USTRUCT()
struct SMARTTRAINS_API FSTStationView
{
	GENERATED_BODY()

	UPROPERTY()
	TObjectPtr<AFGTrainStationIdentifier> Station = nullptr;


	// Layout and platform roles.
	UPROPERTY()
	TArray<FString> Lines;

	// Fleet status and advice.
	UPROPERTY()
	TArray<FString> NetworkLines;

	// Station set-up: the last preview, or what the last apply changed.
	UPROPERTY()
	TArray<FString> SetupLines;

	// A preview was made in the last two minutes and can be applied as shown: 1 the name, 2 the platforms.
	UPROPERTY()
	uint8 SetupReady = 0;

	UPROPERTY()
	bool bBetaTools = false;

	UPROPERTY()
	TArray<FSTPlatformChip> Platforms;

	// Its Demand platforms' priority; bPriorityMixed when they differ (Priority is then the highest).
	UPROPERTY()
	ESTPriority Priority = ESTPriority::Medium;

	UPROPERTY()
	bool bPriorityMixed = false;

	// Every service it takes part in: its own first (a consumer), then those loading here, most taken first.
	UPROPERTY()
	TArray<FSTServiceView> Services;

	// The suppliers bringing its Demand platforms their items, one per supplier and item (ASTSubsystem::FindSuppliersOf).
	UPROPERTY()
	TArray<FSTSourceView> Suppliers;

	// What it offers, one per item: its most rate and what services take of it.
	UPROPERTY()
	TArray<FSTSourceView> Supplies;

	// Trains due to load or unload at any of its platforms, as FSTPlatformView::Arrivals.
	UPROPERTY()
	TArray<FSTArrivalView> Arrivals;

	UPROPERTY()
	int32 AppliedEdit = 0;

	// Its own service (Services' first when it is a consumer), or null.
	const FSTServiceView* GetOwnService() const { return Services.Num() > 0 && Services[0].bOwn ? &Services[0] : nullptr; }
};

// One platform of a station in a migration preview.
USTRUCT()
struct SMARTTRAINS_API FSTMigrationPlatformRow
{
	GENERATED_BODY()

	// Position in the station, counted from 1.
	UPROPERTY()
	int32 Number = 0;

	UPROPERTY()
	ESTRole Role = ESTRole::Off;

	UPROPERTY()
	TArray<TSubclassOf<UFGItemDescriptor>> Items;

	// high, medium, low or unclear; empty for platforms without a role.
	UPROPERTY()
	FString Confidence;

	// Where the items came from and what else was found.
	UPROPERTY()
	FString Note;

	// Why the platform needs a look, if it does.
	UPROPERTY()
	FString Conflict;

	// A fluid platform (liquids and gases), for the item picker.
	UPROPERTY()
	bool bFluid = false;

	// False for a piece that can't move freight or fluid: shown, not settable.
	UPROPERTY()
	bool bCargo = true;
};

// One station or train of a migration preview.
USTRUCT()
struct SMARTTRAINS_API FSTMigrationRow
{
	GENERATED_BODY()

	UPROPERTY()
	bool bStation = true;

	// Number in the preview, counted from 1.
	UPROPERTY()
	int32 Number = 0;

	// One line, as chat shows it.
	UPROPERTY()
	FString Text;

	// The station or train name.
	UPROPERTY()
	FString Title;

	// One line per platform (stations) or the route and note (trains).
	UPROPERTY()
	TArray<FString> Details;

	// Why a station isn't ticked by default, if it isn't.
	UPROPERTY()
	FString Flag;

	// Ticked by default: a station without a flag, or a train the preview proposes to manage.
	UPROPERTY()
	bool bProposed = false;

	// Stations: their platforms.
	UPROPERTY()
	TArray<FSTMigrationPlatformRow> Platforms;

	// Stations: the trains or groups that use them. Trains: their route.
	UPROPERTY()
	FString Users;

	// Stations: the station set-up name (empty: kept), used when Rename stations is on.
	UPROPERTY()
	FString NewName;

	// Stations: platforms applying would set (those not already set up with a role).
	UPROPERTY()
	int32 PlatformChanges = 0;

	// Stations: the set-up name is worked out (NewName empty then means the name stays).
	UPROPERTY()
	bool bNameKnown = false;

	// Trains: why they are ticked or not.
	UPROPERTY()
	FString Note;
};

// The migration window's content.
USTRUCT()
struct SMARTTRAINS_API FSTMigrationView
{
	GENERATED_BODY()

	UPROPERTY()
	bool bHasPreview = false;

	UPROPERTY()
	TArray<FSTMigrationRow> Rows;

	// Result of the last step, as the chat command would print it.
	UPROPERTY()
	TArray<FString> Lines;

	// No test copy or backup was made this session, so applying asks to confirm.
	UPROPERTY()
	bool bNeedsConfirm = false;

	UPROPERTY()
	bool bCanUndo = false;

	UPROPERTY()
	bool bBetaTools = false;

	// Counts the server's answers, so the window notices each new one.
	UPROPERTY()
	int32 Serial = 0;
};

// Steps the migration window asks for.
UENUM()
enum class ESTMigrationStep : uint8
{
	Refresh,
	Preview,
	Apply,
	Undo,
	TestCopy,
	Backup,
};

// Train changes the locomotive menu asks for.
UENUM()
enum class ESTTrainAction : uint8
{
	Manage,
	Unmanage,
	KeepVanillaOn,
	KeepVanillaOff,
	Hold,
	Resume,
};

// One row of the monitor: a consumer, supplier or train, or an overview tile.
USTRUCT()
struct SMARTTRAINS_API FSTMonitorRow
{
	GENERATED_BODY()

	// Station or train name; a tile's label.
	UPROPERTY()
	FString Title;

	// The item whose icon the row shows, if any.
	UPROPERTY()
	TSubclassOf<UFGItemDescriptor> Item;

	// Consumers: Served or Unserved. Suppliers: Used, Not used or Over its rate. Items: Short, No supplier, Balanced or
	// Unused output. Trains: their state. Tiles and health cards: the value.
	UPROPERTY()
	FString Verdict;

	// 0 fine, 1 worth a look, 2 needs a look.
	UPROPERTY()
	uint8 Severity = 0;

	// Table cells, in the order of the tab's column headings.
	UPROPERTY()
	TArray<FString> Columns;

	// The numbers the window sorts each column by, in the order of Columns; below 0 for a cell with none.
	UPROPERTY()
	TArray<float> Values;

	// What to do about it, if anything (shown in the overview).
	UPROPERTY()
	FString Advice;

	// What its More toggle opens. The server keeps them out of the view it sends; a client asks for one row's with
	// Server_RequestMonitorDetails.
	UPROPERTY()
	TArray<FString> Details;

	// True when the row has details to open.
	UPROPERTY()
	bool bHasDetails = false;

	// Consumers: their pattern (one item per slot), trains, target, how many wait at a depot signal and their use.
	UPROPERTY()
	TArray<TSubclassOf<UFGItemDescriptor>> Pattern;

	UPROPERTY()
	int32 Trains = 0;

	UPROPERTY()
	int32 Target = 0;

	UPROPERTY()
	int32 AtDepot = 0;

	UPROPERTY()
	float Use = 1.f;
};

// The monitor's content ("/st monitor"): the service plan as last worked out.
USTRUCT()
struct SMARTTRAINS_API FSTMonitorView
{
	GENERATED_BODY()

	// Overview tiles: label in Title, value in Verdict.
	UPROPERTY()
	TArray<FSTMonitorRow> Tiles;

	// Fleet lines.
	UPROPERTY()
	TArray<FString> Summary;

	// Consumer stations, unserved first. Columns: rate (car loads/min), round trip, share of the need, trains, share of
	// its use its suppliers can give.
	UPROPERTY()
	TArray<FSTMonitorRow> Consumers;

	// Supplier stations per item. Columns: item, makes, taken by services (items/min), taken per made.
	UPROPERTY()
	TArray<FSTMonitorRow> Suppliers;

	// The whole rail network per item, biggest shortage first. Columns: made, used (items/min), used per made,
	// balance, consumers short.
	UPROPERTY()
	TArray<FSTMonitorRow> Items;

	// The overview's health cards: label in Title, value in Verdict, what it means in Advice.
	UPROPERTY()
	TArray<FSTMonitorRow> Health;

	// Managed trains: state in Verdict, consumer in Columns, what it does in Details.
	UPROPERTY()
	TArray<FSTMonitorRow> Trains;
};
