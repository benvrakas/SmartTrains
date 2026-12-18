#pragma once

#include "CoreMinimal.h"
#include "FGSaveInterface.h"
#include "STConfig.h"
#include "STTypes.h"
#include "STDepotSignal.h"
#include "STServiceModel.h"
#include "STViews.h"
#include "Subsystem/ModSubsystem.h"
#include "STSubsystem.generated.h"

class AFGBuildableRailroadStation;
class AFGBuildableRailroadTrack;
class AFGLocomotive;
class AFGBuildableTrainPlatformCargo;
class AFGFreightWagon;
class AFGRailroadVehicle;
class AFGTrain;
class AFGTrainStationIdentifier;
class FSTTravel;
class UFGRailroadTrackConnectionComponent;
class UFGItemDescriptor;

// Holds SmartTrains' settings and learned data, saves them with the world, and gives managed trains their services
// (server).
// A train's route to its current stop as the game's pathfinder finds it, ignoring other trains.
struct FSTGameRoute
{
	TWeakObjectPtr<AFGTrainStationIdentifier> To;
	// The locomotive the route starts at, and its tracks in driving order.
	TWeakObjectPtr<const AFGLocomotive> From;
	TArray<TWeakObjectPtr<const AFGBuildableRailroadTrack>> Tracks;
	double At = 0.0;
};

// How far each locomotive at an end of a push-pull train reaches from where it stood (GetArrivingLocomotive).
struct FSTArrivalSearch
{
	TArray<TWeakObjectPtr<const AFGLocomotive>> Locomotives;
	// The exit ahead of each, and the track exits its search reached with their distances. [cm]
	TArray<UFGRailroadTrackConnectionComponent*> Fronts;
	TArray<TMap<const UFGRailroadTrackConnectionComponent*, float>> Reached;
};

UCLASS()
class SMARTTRAINS_API ASTSubsystem : public AModSubsystem, public IFGSaveInterface
{
	GENERATED_BODY()
	friend struct FSTTestAccess;

public:
	ASTSubsystem();
	virtual ~ASTSubsystem() override;

	static ASTSubsystem* Get(const UObject* WorldContext);

	// Called by the dock hook when Train starts docking at Station (server), so even docks of a few frames are seen.
	void NoteDockStarted(AFGTrain* Train, AFGTrainStationIdentifier* Station);
	// From the dock hook: a dock is over, before the train drives on.
	void NoteDockingComplete(AFGTrain* Train);

	//~ Settings, server only. Cause names the player or tool for the log.
	FSTPlatformConfig* FindPlatformConfig(const AFGBuildableTrainPlatformCargo* Platform);
	const FSTPlatformConfig* FindPlatformConfig(const AFGBuildableTrainPlatformCargo* Platform) const;
	FSTTrainState* FindTrainState(const AFGTrain* Train);
	const FSTTrainState* FindTrainState(const AFGTrain* Train) const;
	FSTTrainState& FindOrAddTrainState(AFGTrain* Train);

	// Sets Platform's role and items, switching its load/unload setting to match; Off puts its own setting back.
	void SetPlatformConfig(AFGBuildableTrainPlatformCargo* Platform, ESTRole NewRole, const TArray<FSTItemRule>& Items, const FString& Cause);
	// Sets a platform's priority (kept whatever its role; it counts on Demand platforms). False if it had it already or
	// has no settings.
	bool SetPlatformPriority(AFGBuildableTrainPlatformCargo* Platform, ESTPriority Priority, const FString& Cause);
	// Sets the priority of every Demand platform of Station; returns how many changed.
	int32 SetStationPriority(AFGTrainStationIdentifier* Station, ESTPriority Priority, const FString& Cause);
	// Keeps the machines Platform's trace reached (for its recipe rate); only Autodetect, station set-up and the
	// migration trace platforms.
	void SetPlatformMachines(AFGBuildableTrainPlatformCargo* Platform, const TArray<TWeakObjectPtr<const AActor>>& Machines);

	// Starts or ends management of Train. Starting saves its timetable; ending puts it back and lets it drive on.
	// bJoinNearest: it starts on the nearest service it fits within the join radius (JoinNearestService). Returns
	// false with OutWhy set if it can't be managed (kept vanilla, no locomotive).
	bool SetTrainManaged(AFGTrain* Train, bool bManaged, const FString& Cause, FString& OutWhy, bool bJoinNearest = false);
	// Deletes everything in Train's freight cars. Returns the items removed (fluids in m3).
	int32 EmptyTrainCars(AFGTrain* Train, const FString& Cause);
	// Adds the AWESOME Sink points of Amount of Item (fluids in inventory units, credited as their packaged item), as if a
	// Sink had taken it. Returns the points; OutNote says what was credited or why nothing was.
	int64 CreditSinkPoints(TSubclassOf<UFGItemDescriptor> Item, int32 Amount, FString& OutNote);
	// Managed trains, for commands that act on all of them.
	TArray<AFGTrain*> GetManagedTrains() const;
	void SetTrainKeepVanilla(AFGTrain* Train, bool bKeepVanilla, const FString& Cause);
	// Hold: autopilot off and no service until Resume, which writes its job again.
	bool SetTrainHeld(AFGTrain* Train, bool bHold, const FString& Cause);

	// Gives every other platform of the same cargo type in Platform's station Platform's settings. Returns how many
	// were changed, or -1 with OutResult saying why nothing was.
	int32 CopyPlatformToStation(AFGBuildableTrainPlatformCargo* Platform, const FString& Cause, FString& OutResult);
	// A platform's settings as players copy them (Off without settings), and puts such settings on a platform.
	FSTPlatformSettings GetPlatformSettings(const AFGBuildableTrainPlatformCargo* Platform) const;
	void ApplyPlatformSettings(AFGBuildableTrainPlatformCargo* Platform, const FSTPlatformSettings& Settings, const FString& Cause);

	//~ Readouts for the menus (sent through USTRemoteCallObject). AppliedEdit is echoed for the receiving player.
	FSTPlatformView MakePlatformView(const AFGBuildableTrainPlatformCargo* Platform, int32 AppliedEdit) const;
	FSTTrainView MakeTrainView(const AFGTrain* Train, int32 AppliedEdit) const;
	// The train view's cars, stops, state and its service's numbers (UI).
	void FillTrainLayout(const FSTTrainState* State, FSTTrainView& View) const;
	// Seconds until State's train gets to its current stop: 0 docked there, -1 if not known.
	float SecondsToStop(const FSTTrainState& State) const;
	// Seconds until State's train docks for its job's leg Leg: 0 docked there, -1 if not known. OutAfter: the stop it makes
	// first, empty when Leg is its current stop.
	float SecondsToLeg(const FSTTrainState& State, int32 Leg, FString& OutAfter) const;
	// Trains whose jobs load or unload at Station (only at Platform, when given), each at its next visit there; docked
	// first, then soonest first, those with no time last.
	TArray<FSTArrivalView> FindArrivals(const AFGTrainStationIdentifier* Station, const AFGBuildableTrainPlatformCargo* Platform) const;
	// The services taking Cargo from Station, one row per service and cargo, most taken first (FSTPlatformView::Links).
	// Null Cargo: any cargo.
	TArray<FSTSourceView> FindServicesTaking(const AFGTrainStationIdentifier* Station, const FSTCargo* Cargo) const;
	// The suppliers bringing Station's Demand platforms their cargo (only Platform's, if given), one row per supplier,
	// most taken first (FSTStationView::Suppliers).
	TArray<FSTSourceView> FindSuppliersOf(const AFGTrainStationIdentifier* Station, const AFGBuildableTrainPlatformCargo* Platform) const;
	// A service's card for the station menu; TotalNeed: GetTotalNeed.
	FSTServiceView MakeServiceView(const FSTService& Service, double TotalNeed) const;
	FSTStationView MakeStationView(const AFGTrainStationIdentifier* Station, int32 AppliedEdit) const;

	//~ Readouts for chat and the migration report (STSubsystem.cpp; the plan's in STMonitor.cpp).
	TArray<FString> DescribePlatform(const AFGBuildableTrainPlatformCargo* Platform) const;
	TArray<FString> DescribeStation(const AFGTrainStationIdentifier* Station) const;
	TArray<FString> DescribeTrain(const AFGTrain* Train) const;
	TArray<FString> DescribeStatus() const;
	// Services, suppliers, items and trains of the service plan ("/st monitor").
	FSTMonitorView MakeMonitorView() const;
	TArray<FString> DescribeMonitor() const;
	TArray<FString> DescribeJobs() const;
	// Which services Train fits and why not the others.
	TArray<FString> DescribeFit(const AFGTrain* Train) const;
	// /st patterns: every service's pattern and its trains.
	TArray<FString> DescribePatterns() const;

	// Vehicles beside each platform of Station when Train docks there: learned if seen, else predicted. bLearned is set
	// when it was seen. Several maps come back when the train may arrive either way round and hasn't been seen.
	TArray<TArray<AFGRailroadVehicle*>> GetDockMaps(const AFGTrain* Train, const AFGTrainStationIdentifier* Station, bool* bLearned = nullptr) const;
	// Which of Locomotives (Train's, one at each end) docks at Station when Train drives there from where it stands
	// (FSTTravel::FindDockingEnd); null if neither reaches it. The searches are kept until the train next docks.
	const AFGLocomotive* GetArrivingLocomotive(const AFGTrain* Train, const AFGTrainStationIdentifier* Station, const TArray<const AFGLocomotive*>& Locomotives) const;

	// Estimated travel time from From to To. [s]
	// bPushPull: the train has a locomotive at each end, so it may reverse out and arrive from a station's far end.
	float EstimateTravelSeconds(const AFGTrainStationIdentifier* From, const AFGTrainStationIdentifier* To, bool bPushPull = false) const;
	// True if Train has locomotives that can dock facing both ways.
	static bool IsPushPull(const AFGTrain* Train);
	float EstimateStaySeconds(const AFGTrainStationIdentifier* Station) const;
	// Stops in the order of the shortest round from Anchor through all of them and back (STServiceMath::OrderRound);
	// OutSeconds, if given, gets that round's travel time.
	TArray<AFGTrainStationIdentifier*> OrderStops(AFGTrainStationIdentifier* Anchor, const TArray<AFGTrainStationIdentifier*>& Stops, bool bPushPull,
		double* OutSeconds = nullptr) const;

	const FSTSettings& GetSettings() const { return mSettings; }

	// "car 1 unloads 1,200 Copper Ingot, car 3 unloads 600 Wire"; with bMoved, the moved amount of the planned one.
	FString DescribeLeg(const AFGTrain* Train, const FSTJobLeg& Leg, bool bMoved) const;

	// Items of Item in Car's freight inventory.
	static int32 CountInCar(const AFGRailroadVehicle* Car, TSubclassOf<UFGItemDescriptor> Item);
	bool IsFccAvailable() const;

	//~ Migration support.
	const TArray<FSTPlatformConfig>& GetPlatformConfigs() const { return mPlatforms; }
	const TArray<FSTTrainState>& GetTrainStates() const { return mTrains; }
	FSTMigrationUndo& GetMigrationUndo() { return mMigrationUndo; }
	// Set when /st testcopy or /st backup ran this session.
	bool bMadeBackupThisSession = false;

	//~ Station set-up (STStationSetup.cpp).
	// How stations are named, saved with the world.
	UPROPERTY(SaveGame)
	FSTNamingConfig mNaming;
	// Runtime only: the last set-up preview per station and what it covered (1 name, 2 platforms, 3 both).
	TMap<TWeakObjectPtr<AFGTrainStationIdentifier>, double> mSetupPreviewAt;
	TMap<TWeakObjectPtr<AFGTrainStationIdentifier>, uint8> mSetupPreviewMode;
	// Steps the staged station naming of the migration preview and of /st setup all.
	FTimerHandle mSetupTimer;
	// Lines for the station menu's set-up section: a preview, or what the last apply did.
	TMap<TWeakObjectPtr<AFGTrainStationIdentifier>, TArray<FString>> mSetupLines;
	// Preview (bApply false) or apply the set-up of Station: its name (bRename) and/or its platforms. Returns lines.
	TArray<FString> SetUpStation(AFGTrainStationIdentifier* Station, bool bApply, bool bRename, bool bPlatforms, const FString& Cause);
	// Sets one platform's role and items from what it is connected to. Returns what it did.
	FString AutodetectPlatform(AFGBuildableTrainPlatformCargo* Platform, const FString& Cause);
	// Autodetect for every cargo platform of Station, set up already or not (station menu). Returns what it did.
	FString AutodetectStation(AFGTrainStationIdentifier* Station, const FString& Cause);
	// Makes every cargo platform of Station a Sink (bSink), or turns them all off. Returns a line for the player.
	FString SetStationSink(AFGTrainStationIdentifier* Station, bool bSink, const FString& Cause);
	// Starts the set-up of every station with cargo platforms, a few per step; the report goes to
	// Saved/SmartTrains/StationSetup-*.csv. Returns chat lines.
	TArray<FString> SetUpAllStations(bool bApply, bool bRename, const FString& Cause);
	// One step of SetUpAllStations; true when it is done (or none runs).
	bool StepSetupAll(double BudgetMs);
	// Runs the staged set-up steps until they are done.
	void StartSetupSteps();
	// /st setup format|words: changes mNaming. Returns false with OutMessage on bad input.
	bool SetNaming(const TArray<FString>& Words, const FString& Cause, FString& OutMessage);

	//~ The service plan (STServicePlan.cpp), as last worked out.
	const TArray<FSTService>& GetServices() const { return mServices; }
	const TArray<FSTSupplier>& GetSuppliers() const { return mSuppliers; }
	const TArray<FSTDemand>& GetDemands() const { return mDemands; }
	// The service Key names, or nullptr.
	const FSTService* FindService(const FSTLoopKey& Key) const;
	FSTService* FindService(const FSTLoopKey& Key);
	// The service Station is a consumer of, or nullptr.
	const FSTService* FindPullService(const AFGTrainStationIdentifier* Station) const;
	// Station's Demand platforms, or nullptr.
	const FSTDemand* FindDemand(const AFGTrainStationIdentifier* Station) const;
	// The needs of the services with trains or a target together: a service's share of the trains is its need over this.
	double GetTotalNeed() const;
	// How far Train's consist is from Service's stations: cars it carries nothing in, plus how many vehicles (locomotives
	// included) it has more or fewer than the largest of its anchor stations with their platforms holds. 0 is an exact
	// match; the split gives trains to the services they match best first.
	int32 GetMismatch(const AFGTrain* Train, const FSTService& Service) const;
	// Whether Train's cars line up with Service's slots: a freight car beside every slot's platform, whatever it holds,
	// one car for slots only when they take the same items (a shared car), and without Freight Car Control no car beside
	// a Demand platform of a consumer that isn't its stop carrying an item unloaded there. OutCars gets the car beside
	// each slot, OutWhy why not, bOutCarsFit whether the slots' cars line up.
	bool FitsService(const AFGTrain* Train, const FSTService& Service, TArray<AFGFreightWagon*>& OutCars, FString& OutWhy, bool* bOutCarsFit = nullptr) const;

	//~ Begin AActor
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	//~ End AActor

	//~ Begin IFGSaveInterface
	virtual bool ShouldSave_Implementation() const override { return true; }
	virtual void PreSaveGame_Implementation(int32 SaveVersion, int32 GameVersion) override;
	virtual void PostLoadGame_Implementation(int32 SaveVersion, int32 GameVersion) override;
	//~ End IFGSaveInterface

private:
	// Fast checks of every managed train: docking, job progress, external timetable changes. [0.25 s]
	void MonitorTrains();
	//~ Leaving the anchor (STStops.cpp; Docs/Architecture.md, "Leaving the anchor").
	// When the train would reach each stop of its job leaving its anchor (the last stop) now, its anchor last: travel and
	// the stays before. [s] -1 from the first trip with no known way.
	TArray<double> GetArrivals(const FSTTrainState& State) const;
	// What its round before the anchor would move leaving now, as a share of a full load car by car: each working car's
	// loads or unloads, whichever is more, of what it holds full, averaged over the cars (every car counts alike, any item
	// or fluid). A load takes what its platform will hold when the train gets there, less what trains heading there first
	// take; an unload what its platform will have room for then. With Items, only the work on those items counts. -1 when
	// no car works on the round.
	double GetRoundShare(const FSTTrainState& State, const TSet<UClass*>* Items = nullptr) const;
	// What the machines behind supply platform Platform make of Item per second now (recipe rate times productivity),
	// a machine shared by several of the station's supply platforms counted in equal parts.
	double GetSupplyRateNow(const AFGBuildableTrainPlatformCargo* Platform, UClass* Item) const;
	// The items a consumer platform the train unloads at is due for: it would run out less than DueMarginSeconds after the
	// train got there leaving its anchor now (STServiceMath::SecondsToSpare): at its anchor what it loads again (its car
	// holds none left), elsewhere what its car holds. OutWhy says how much each such platform holds; OutNext names the
	// consumer that runs out soonest and when, for readouts.
	TSet<UClass*> FindDueItems(const FSTTrainState& State, FString& OutWhy, FString& OutNext) const;
	// The most per second the factory behind the Demand platform Platform takes of Item (its demand's slot); below 0 if
	// not known.
	double GetConsumerRate(const AFGBuildableTrainPlatformCargo* Platform, UClass* Item) const;
	// Another self-driving train that stops at Station next or whose game route to its next stop crosses Station's
	// tracks or the tracks under Docked (GetBodyTracks), or a train waiting for Station to be free on one line;
	// Docked and trains waiting at their anchors left out. Null if none.
	AFGTrain* FindTrainNeeding(const AFGTrainStationIdentifier* Station, const AFGTrain* Docked);
	// Holds a service train that docked at its anchor; CheckAnchorWait lets it go.
	void BeginAnchorWait(FSTTrainState& State, AFGTrainStationIdentifier* Station);
	// bDockOver: its dock just ended (stand or go now); else the regular look, every ConsumerCheckSeconds.
	void CheckAnchorWait(FSTTrainState& State, bool bDockOver = false);
	// True if cargo can move at its anchor now: a platform there has room for half a car of what the train holds for it
	// (or all of it), or holds half a car (or all its room) for a car loading there.
	bool HasAnchorWork(const FSTTrainState& State, FString& OutWhy) const;
	// Ends the wait; a train standing between docks finishes its stop there, and bDrive switches its autopilot on again.
	void EndAnchorWait(FSTTrainState& State, const FString& Why, bool bDrive);
	// Docks a train standing at its anchor again where it stands; false (and OutWhy) if it can't.
	bool DockAgain(FSTTrainState& State, AFGTrainStationIdentifier* Station, FString& OutWhy);
	//~ One line (Docs/Architecture.md, "One line"): a service train goes on to a station on one line with the one it
	// leaves only once that station is free.
	// Whether From and To are on one line for Train: the ways there and back run over the same tracks, so two trains
	// going opposite ways between them can't pass. Kept per pair for a while.
	bool IsOneLine(const AFGTrain* Train, const AFGTrainStationIdentifier* From, const AFGTrainStationIdentifier* To);
	// True if no train but Self stands in Station or is on its way there (self-driving, not docked, its next stop);
	// OutWho names the one that takes it.
	bool IsStationFree(const AFGTrainStationIdentifier* Station, const AFGTrain* Self, FString* OutWho = nullptr) const;
	// Leg's work at Station instead: OutLeg with Station's platforms beside the same cars, each giving (load) or taking
	// (unload) the same item. False if a car has no such platform there.
	bool MakeSameWork(const AFGTrain* Train, const FSTJobLeg& Leg, AFGTrainStationIdentifier* Station, FSTJobLeg& OutLeg) const;
	// The stations leg Leg may be done at, leaving From: its own first, then by travel time the others on one line with
	// From doing the same work, about as far. Empty when its own isn't on one line with From.
	TArray<AFGTrainStationIdentifier*> GetLineStops(const FSTTrainState& State, const AFGTrainStationIdentifier* From, int32 Leg);
	// Of Stops, the one to go to now leaving From: the first free one no train waiting longer wants; null to wait, also
	// while another train comes the other way along the line (FindOncoming). OutWhy says what takes the others.
	AFGTrainStationIdentifier* PickLineStop(const FSTTrainState& State, const AFGTrainStationIdentifier* From, const TArray<AFGTrainStationIdentifier*>& Stops,
		FString& OutWhy);
	// A train coming the other way along the line from From to Stops: self-driving and not docked, on the tracks between
	// or in a station of Stops, its next stop none of Stops. The two would meet head on (Docs/Architecture.md, "One
	// line").
	const AFGTrain* FindOncoming(const AFGTrain* Train, const AFGTrainStationIdentifier* From, const TArray<AFGTrainStationIdentifier*>& Stops);
	// A service train about to drive on from From toward leg Leg: true if it must first wait for a free station (it then
	// stands with its autopilot off, bLineWait), or go to another station than the leg names.
	bool BeginLineWaitIfTaken(FSTTrainState& State, AFGTrainStationIdentifier* From, int32 Leg);
	// Every monitor pass while it waits: it goes to the first free station, its leg made there if that isn't the leg's.
	void CheckLineWait(FSTTrainState& State);
	// Ends the wait; bDrive switches its autopilot on again.
	void EndLineWait(FSTTrainState& State, const FString& Why, bool bDrive);
	struct FLineCheck
	{
		bool bOneLine = false;
		double At = 0.0;
		// The tracks between the two stations (theirs left out).
		TSet<const AFGBuildableRailroadTrack*> Between;
	};
	TMap<FString, FLineCheck> mLineChecks;
	// The tracks of the game pathfinder's route from Train to Station, from the locomotive with the shortest one, as
	// the game would drive it with no other train on the network. False if there is none.
	static bool FindGameRoute(const AFGTrain* Train, const AFGBuildableRailroadStation* Station, TArray<const AFGBuildableRailroadTrack*>& OutTracks,
		const AFGLocomotive** OutFrom = nullptr);
	// Whether the game can drive Train from where it is to Station.
	static bool CanReachNow(const AFGTrain* Train, const AFGTrainStationIdentifier* Station);
	// Manage new trains (setting): new trains without a timetable, once their consist is settled. [5 s]
	void ManageNewTrains();
	// Ends State's job at once; the next service check gives the train its service again.
	void EndJob(FSTTrainState& State, const TCHAR* Why);

	//~ The plan (STServicePlan.cpp).
	// Every ServiceCheckSeconds once every station's factory has had its first scan: factory scans, the consumers and
	// suppliers, a new split when its inputs changed, and each managed train's job made to match.
	void CheckServices();
	// Scans the factories of the stations due (never scanned or changed first, then those scanned RateScanSeconds ago)
	// for about BudgetMs, at least one. Returns true once every station has had its first scan.
	bool StepRateScan(double BudgetMs);
	// What the factory behind Station uses and makes at most, and its machines (FStationRates, platform machines).
	void ScanStation(AFGTrainStationIdentifier* Station);
	// After a load: scans every station's factory a few per moment (StepRateScan), then lets the plan start.
	void StepFirstScan();
	FTimerHandle mFirstScanTimer;
	// When the first scan started. [FPlatformTime s, -1 before]
	double mFirstScanStarted = -1.0;
	// Every station's factory has had its first scan since the load: the services may be planned.
	bool bRatesReady = false;
	// The model: suppliers, demands, flows and services from the platform settings and the scanned rates.
	void BuildServiceModel();
	// A supplier per station and Supply item, and a demand per station with Demand platforms (biggest first), with their
	// rates: the scan's, else their machines' recipes.
	void BuildSupplyAndDemand();
	// Supplier scores (Docs/Architecture.md, "Relays").
	void ScoreSuppliers();
	// Stations a train on its own timetable stops at: what it takes there isn't counted (Relays).
	TSet<const AFGTrainStationIdentifier*> FindOwnTimetableStops() const;
	// The flows at the demands' run levels: each slot item from the suppliers of it on the same rail network, lowest score
	// first, then nearest, within their spare rate.
	void AllocateFlows();
	// Each relay's run level from what the flows take of its output (Relays); true if one moved by more than 0.01.
	bool UpdateRunLevels(const TSet<const AFGTrainStationIdentifier*>& OwnTimetables);
	// Each slot's effective priority (Docs/Architecture.md, "Priority"): its own, raised to that of every slot a flow from
	// its factory's supplier station feeds.
	void RaisePriorities();
	// The services from the flows: a consumer's flows make its service, and services that need fewer trains together
	// merge (Docs/Architecture.md, "Merging services"). Each gets its anchor, round trip, need, supply share, problem.
	void FormServices();
	// Splits the trains over the services by need and gives each train its service, moving as few as it can.
	void AssignTrains();
	// Puts a train just managed by a player on the service it fits whose station is nearest it, if within the
	// JoinRadiusMeters setting; it stays there for a round trip (settling) and moves no other train
	// (Docs/Architecture.md, "Joining a service").
	void JoinNearestService(FSTTrainState& State);

	//~ Jobs (STJobs.cpp).
	// Gives State's train the job its service calls for: its service, or first what switching patterns needs. After is
	// the kind of job it just finished (ESTJobKind::Loop: none): after a Deliver whatever it still holds goes to a Sink, after a
	// Sink it starts its service with what is left.
	void UpdateTrainJob(FSTTrainState& State, ESTJobKind After = ESTJobKind::Loop);
	// State's job on Service: its slots' cars, the supplier each car loads at, and the stops. bAsEmpty: planned as if its
	// cars held nothing (what switching patterns compares against). False with OutWhy if no stop could be made.
	bool MakeServiceJob(const FSTTrainState& State, const FSTService& Service, FSTJob& OutJob, FString& OutWhy, bool bAsEmpty = false) const;
	// What State's train holds that its new service doesn't carry in that car: false if nothing.
	bool HoldsOtherCargo(const FSTTrainState& State, const FSTJob& Service) const;
	// Unloads (once) what State's train holds at Station's unloading platforms of the right items (Deliver), or at its
	// Sink platforms (Sink), except what Keep (its service) carries in that car. False if no car of it stands beside such
	// a platform holding such cargo.
	bool MakeUnloadJob(const FSTTrainState& State, AFGTrainStationIdentifier* Station, ESTJobKind Kind, const FSTJob& Keep, FSTJob& OutJob) const;
	// The nearest station with a Sink platform State's cargo can go to, or null.
	// The nearest station with Sink platforms that take some of State's cargo Keep doesn't carry and that no other train
	// is heading to or docked at, or nullptr.
	AFGTrainStationIdentifier* FindSinkStation(const FSTTrainState& State, const FSTJob& Keep) const;
	// Whether any station's Sink platforms take some of State's cargo Keep doesn't carry, taken or not.
	bool HasSinkStation(const FSTTrainState& State, const FSTJob& Keep) const;

	// Gives State's train Job (or only logs it in observe-only mode).
	void CommitJob(FSTTrainState& State, FSTJob&& Job, const FString& Line);
	// Writes State's job into its train's timetable and lets it drive.
	void WriteJob(FSTTrainState& State, const TCHAR* Why);
	// Ends State's job after its last leg (Deliver, Sink); the train gets its next job at once.
	void FinishJob(FSTTrainState& State);
	// Switches the train's autopilot off where it stands, with Why kept for readouts.
	void Park(FSTTrainState& State, const TCHAR* Why);
	// A train without a service: parked if docked (or with nowhere to drive), else it drives on and is parked when it next
	// docks, so it never stands out on the line.
	void StopAtStation(FSTTrainState& State, const TCHAR* Why);

	//~ Depot signals (Docs/Architecture.md, "Depot signals"): trains a consumer's use doesn't need now wait there.
	// Measures each demand's Use and each supplier's machines that can make its item now (UpdateSupplyNow), sets each
	// service's Use and Wanted; wakes depot trains of services that need them back.
	void UpdateUse();
	// Each supplier's share of machines that can make its item now, averaged like a demand's Use (Docs/Architecture.md,
	// "Supply now"). Blend: how far this sample moves the averages.
	void UpdateSupplyNow(double Blend);
	// Its loads done, before its first delivery: a train its consumers' use doesn't need now parks full. Full, it drives
	// to a free depot signal; not yet full, it goes round its loads again (skipping its deliveries) while a depot signal
	// is free for it, unless it just left them. True if its plan changed.
	bool ParkIfSpare(FSTTrainState& State);
	// Whether every car its service loads is full (only those loading at leg OnlyLeg, when given); false if none loads.
	bool IsServiceFull(const FSTTrainState& State, int32 OnlyLeg = INDEX_NONE) const;
	// Sends State's train to the nearest free depot signal whose passing siding fits it. False if there is none or no
	// way to one. bCheckOnly: only whether a free one fits it.
	bool SendToDepotSignal(FSTTrainState& State, const TCHAR* Why, bool bCheckOnly = false);
	// Back to its service from a depot signal.
	void WakeFromDepot(FSTTrainState& State, const TCHAR* Why);
	// A train without a service parked in a station another train's job stops at drives out: to a free depot signal,
	// else to the nearest station no job uses (Docs/Architecture.md, "Moving out of the way"). True if it was sent.
	bool MoveOutOfTheWay(FSTTrainState& State);
	// When each train last moved out of the way (Now()); runtime only.
	TMap<TWeakObjectPtr<AFGTrain>, double> mMovedOutAt;
	// A depot train's drive: parked once it stands at its spot; a drive that ends elsewhere puts it back on its service.
	void CheckDepotDrive(FSTTrainState& State);
	struct FDepotTrip
	{
		TWeakObjectPtr<class ASTBuildableDepotSignal> Signal;
		double SentAt = 0.0;
		// Where its front stops, the way there (track exits in order) and the signal it stops before (STDepots::Check).
		TWeakObjectPtr<class UFGRailroadTrackConnectionComponent> Goal;
		TArray<TWeakObjectPtr<class UFGRailroadTrackConnectionComponent>> Route;
		TWeakObjectPtr<class AFGBuildableRailroadSignal> StopSignal;
		// SmartTrains drives it (no Auto Trains): along the game's signals, with StopSignal held at stop.
		bool bOwnDrive = false;
		// When SmartTrains last gave it the path (bOwnDrive).
		double PathSetAt = 0.0;
	};
	// Auto Trains drives the train when it is loaded, else SmartTrains along the game's signals. Start: false if it
	// can't. State: as Auto Trains reports it, or (own drive) arrived once it stands near the goal, the path given again if
	// the game dropped it. End: lets StopSignal go, and with bCancel stops an Auto Trains drive.
	bool StartDepotDrive(AFGTrain* Train, FDepotTrip& Trip);
	STDepots::EDriveState GetDepotDriveState(AFGTrain* Train, FDepotTrip& Trip);
	void EndDepotDrive(AFGTrain* Train, const FDepotTrip& Trip, bool bCancel);
	// A train parked on a depot spot with another train (or one heading there) ahead of it on its passing siding.
	bool IsBoxedInAtDepot(const FSTTrainState& State, const TArray<struct FSTDepotSpot>& Spots) const;
	TMap<TWeakObjectPtr<AFGTrain>, FDepotTrip> mDepotTrips;
	// Depot signals no way was found to for a train, and until when (Now()) they aren't offered to it again.
	TMap<TPair<const AFGTrain*, const class ASTBuildableDepotSignal*>, double> mDepotNoWay;
	// Each demand station's averaged use, kept across service models, and when it was last sampled. [Now()]
	TMap<TWeakObjectPtr<AFGTrainStationIdentifier>, double> mUse;
	double mUseSampledAt = -1.0;
	// A supplier's (station, item) share of machines that can make the item now: its average, the step of a quarter the
	// plan uses (FSTSupplier::Running), and why the others stand.
	struct FSupplyNow
	{
		double Average = 1.0;
		double Step = 1.0;
		FString StopWhy;
	};
	TMap<TPair<TWeakObjectPtr<AFGTrainStationIdentifier>, TWeakObjectPtr<UClass>>, FSupplyNow> mSupplyNow;
	FTimerHandle mUnlockTimer;

public:
	// One line per depot signal: its spot, or why it can't be used, and the train using it (/st depots).
	TArray<FString> DescribeDepots() const;

private:

	// Called when State's train docks at Station / leaves it.
	void BeginDock(FSTTrainState& State, AFGTrainStationIdentifier* Station);
	void OnDocked(FSTTrainState& State, AFGTrainStationIdentifier* Station);
	void OnUndocked(FSTTrainState& State, AFGTrainStationIdentifier* Station, double Stay);
	// The stop at Station is over after Stay seconds: what moved is counted and the job moves on to its next leg (a
	// service starts again, other jobs end).
	void FinishLeg(FSTTrainState& State, AFGTrainStationIdentifier* Station, double Stay);
	// A service train that just left From: passes each stop ahead before its anchor with nothing to do, where every car
	// loading already holds enough to fill its consumer platform on arrival and no car unloading holds any of its item
	// (Docs/Architecture.md, "Skipping a stop").
	void SkipIdleStops(FSTTrainState& State, const AFGTrainStationIdentifier* From);
	// Whether Load's car already holds enough to fill the consumer platform of Unload when it gets there in Seconds;
	// OutWhy says how much it holds and needs.
	bool IsPickupCovered(const FSTTrainState& State, const FSTCarWork& Load, const FSTCarWork& Unload, double Seconds, FString& OutWhy) const;
	// One line per cargo platform of Station: position, load or unload, role, slots used and what it holds. For logs.
	FString DescribeStationPlatforms(const AFGTrainStationIdentifier* Station) const;
	// Records which vehicle is beside each platform of Station now.
	void LearnDockMap(AFGTrain* Train, AFGTrainStationIdentifier* Station);
	void LearnTrip(AFGTrainStationIdentifier* From, AFGTrainStationIdentifier* To, float Seconds);
	void LearnStay(AFGTrainStationIdentifier* Station, float Seconds);
	// Adds a line to the station's recent job history.
	void AddHistory(const AFGTrainStationIdentifier* Station, const FString& Line);

	// One step of the travel distance search.
	void StepTravel();
	void ReadSettings();

	// Shows the service in the train's name (setting) or puts the original back.
	void UpdateTrainName(FSTTrainState& State);

	// Returns true if Train may serve Station (same rail network).
	bool CanServe(const AFGTrain* Train, const AFGTrainStationIdentifier* Station) const;

	// Items carried by Train's freight cars, by item class.
	static TMap<UClass*, int32> GetCargo(const AFGTrain* Train);
	// What a managed train does, for readouts: its service, its migration step, or why it has none.
	FString DescribeWork(const FSTTrainState& State) const;
	// Once a minute: every managed train in one category (FLEET line).
	void LogFleet();
	double mFleetLoggedAt = 0.0;
	// "Items: station -> station" for a job's name.
	static FString SummarizeLegs(const TArray<FSTJobLeg>& Legs);

	double Now() const;

	UPROPERTY(SaveGame)
	TArray<FSTPlatformConfig> mPlatforms;

	UPROPERTY(SaveGame)
	TArray<FSTStationConfig> mStationConfigs;

	UPROPERTY(SaveGame)
	TArray<FSTTrainState> mTrains;

	UPROPERTY(SaveGame)
	TArray<FSTDockMap> mDockMaps;

	// mDockMaps' indexes by train and station, for GetDockMaps: rebuilt when mDockMapsVersion (raised at every change of
	// mDockMaps) or its length moves on.
	mutable TMap<TPair<const AFGTrain*, const AFGTrainStationIdentifier*>, TArray<int32>> mDockMapIndex;
	mutable int32 mDockMapIndexVersion = -1;
	mutable int32 mDockMapIndexCount = -1;
	int32 mDockMapsVersion = 0;

	UPROPERTY(SaveGame)
	TArray<FSTTripTime> mTrips;

	UPROPERTY(SaveGame)
	TArray<FSTDwellTime> mStays;

	UPROPERTY(SaveGame)
	FSTMigrationUndo mMigrationUndo;

	UPROPERTY(SaveGame)
	int32 mNextJobId = 1;

	// Now() when the world was saved, so the clock carries on after loading instead of restarting at 0. [s]
	UPROPERTY(SaveGame)
	double mClockAtSave = 0.0;

	// 1 once jobs from before 0.50.0 (trips of the old dispatcher) were dropped for services; 2 once station priorities
	// (before 0.81.0) were copied to their Demand platforms.
	UPROPERTY(SaveGame)
	int32 mLoopsVersion = 0;
	// Copies the station priorities of a save from before 0.81.0 to their Demand platforms, once the world is up
	// (Docs/Architecture.md, "Saves").
	void MigrateStationPriorities();
	bool bPrioritiesToCopy = false;

	// What the factory behind a station uses (In) and makes (Out) at most per item, and when it was scanned. [/min,
	// m³ for fluids]
	struct FStationRates
	{
		TMap<TWeakObjectPtr<UClass>, double> In;
		TMap<TWeakObjectPtr<UClass>, double> Out;
		FSTFactoryLinks Links;
		double ScannedAt = -1.0e9;
	};
	TMap<TWeakObjectPtr<AFGTrainStationIdentifier>, FStationRates> mStationRates;
	// Stations whose platform settings changed: scanned again first.
	TSet<TWeakObjectPtr<AFGTrainStationIdentifier>> mRatesDirty;
	// The service plan.
	TArray<FSTSupplier> mSuppliers;
	TArray<FSTDemand> mDemands;
	TArray<FSTFlow> mFlows;
	TArray<FSTService> mServices;
	// The split's inputs when the trains were last assigned (services, sources, priorities, trains): a new split only when
	// it changes (Docs/Architecture.md, "Rebalancing").
	FString mSplitInputs;
	// Each service's flow (FSTService::Flow) at the last split, by FSTService::GetId.
	TMap<FString, double> mSplitRates;
	// The consumers of each merged service of the last plan: merging them again needs only some saving (Docs/
	// Architecture.md, "Merging services").
	TArray<TArray<TWeakObjectPtr<AFGTrainStationIdentifier>>> mMerged;
	FTimerHandle mServiceTimer;
	// When the consumers and suppliers were last worked out. [Now() s]
	double mModelAt = -1.0e9;
	// Trains with no state yet: vehicles when first seen and since when (Now()).
	TMap<TWeakObjectPtr<AFGTrain>, TPair<int32, double>> mNewTrains;
	FTimerHandle mNewTrainTimer;

	FSTSettings mSettings;
	// Recent job lines per station, newest last.
	TMap<TWeakObjectPtr<AFGTrainStationIdentifier>, TArray<FString>> mHistory;
	// Per train: the amount of each work item in its car when the current dock began (index = work of the leg).
	TMap<TWeakObjectPtr<AFGTrain>, TArray<int32>> mDockStartAmounts;
	// Each fluid's packaged item and how many of it a Packager makes per m3 (nullptr: none found), as looked up.
	TMap<TSubclassOf<UFGItemDescriptor>, TPair<TSubclassOf<UFGItemDescriptor>, double>> mPackagedFluids;
	// Added to the world's time (which starts at 0 each session) to make Now(). [s]
	double mClockBase = 0.0;
	// The settings have been read once (the first read logs them all).
	bool bSettingsRead = false;
	// Last "would" line logged per train in observe-only mode.
	TMap<TWeakObjectPtr<AFGTrain>, FString> mObserved;
	// Trains whose dock map still has to be read during the current dock.
	TSet<TWeakObjectPtr<AFGTrain>> mPendingDockMaps;
	// Runtime only: per push-pull train, GetArrivingLocomotive's searches since it last docked.
	mutable TMap<TWeakObjectPtr<const AFGTrain>, FSTArrivalSearch> mArrivalSearches;
	// Runtime only: each self-driving train's game route to its current stop (FindTrainNeeding), kept while the train
	// drives along it; and the route searches left this monitor pass.
	TMap<TWeakObjectPtr<AFGTrain>, FSTGameRoute> mGameRoutes;
	int32 mRouteSearchesLeft = 0;
	double mRouteSearchesAt = -1.0;
	FSTTravel* mTravel = nullptr;
	// When the monitor report was last logged. [game s]
	double mLastMonitorLog = 0.0;
	// Auto Trains travel-time questions left this service check (each is a search over the whole network).
	mutable int32 mAtTravelCallsLeft = 0;
	// Auto Trains' travel times between stations, and when they were asked. [s]
	mutable TMap<TPair<TWeakObjectPtr<AFGTrainStationIdentifier>, TWeakObjectPtr<AFGTrainStationIdentifier>>, TPair<float, double>> mAtTravel;
	FTimerHandle mMonitorTimer;
	FTimerHandle mTravelTimer;
	//~ Dock locks (Docs/Debugging.md, "Dock locks").
	// Logs every train that leaves the docked state while its station still counts it as docked, and every station
	// that counts a locomotive as docked whose train isn't docked there; all trains, from the first tick. [0.25 s]
	void CheckDockLocks();
	FTimerHandle mDockLockTimer;
	// Each train's docking state at the last check.
	TMap<TWeakObjectPtr<AFGTrain>, uint8> mDockStates;
	// Stations found holding a locomotive whose train isn't docked there, and since when. [game s]
	TMap<TWeakObjectPtr<AFGBuildableRailroadStation>, double> mStaleDockLocks;
	// Whether the first check (the state as loaded) has been logged.
	bool bDockLocksLogged = false;
	// The service plan is worked out again at the next check (a train or platform changed).
	bool bCheckSoon = false;

public:
	// SmartTrains.CheckTravel: for every managed train docked at a station, compares SmartTrains' route search with the
	// game's pathfinder for every station, and logs each pair they disagree on (TRAVELCHECK lines) and a summary.
	void CheckTravelAgainstGame() const;
};
