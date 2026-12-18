# SmartTrains architecture

Satisfactory SML mod. Prefix `ST`, log category `LogSmartTrains`. What the mod is meant to be is in the plan
(`C:\Users\benvr\.claude\plans\trains-end-state.md`); this file records how the code implements it. The per-trip
dispatcher of 0.6 to 0.43 (trip planner, flow plan, forecasts, parking, depot signals) was removed in 0.50.0; its
notes are in the git history of this file.

## Pieces

| File | What it does |
|---|---|
| `STTypes.h` | Saved data: platform settings (`FSTPlatformConfig`), train state and jobs, learned dock maps, trip and stay times, the migration undo record. |
| `STServiceModel.*` | The service plan's model: suppliers, demands, flows and services (`FSTService`), and the key trains keep a service by (`FSTLoopKey`, in `STTypes.h`). |
| `STServicePlan.cpp` | The service plan: factory scans, the model, the split of the trains. |
| `STJobs.cpp` | Each train's job: its service, switching patterns, writing timetables, dock maps. |
| `STStops.cpp` | When a service train goes on: leaving the consumer, skipping a pickup, one line. |
| `STMonitor.cpp` | The monitor view and the plan's chat readouts. |
| `STServiceMath.*` | The plan's arithmetic (largest-remainder split, supplier allocation), apart from the game for the tests. |
| `STSubsystem.h`, `STSubsystem.cpp` | `ASTSubsystem` (server only, saved with the world): settings API, train monitoring, docking events, learning, readouts. |
| `STStationSetup.*`, `STTrace.*`, `STMinCostFlow.*` | Station set-up: platform roles and items from what is attached, the factory's product and theoretical rates (belt networks by maximum flow), and station names. |
| `STLayout.*` | Station platform chains and train consists, walked the way the game docks. `FSTPlatformAccess` reads protected platform fields (access-transformer friend). |
| `STTravel.*` | Track distances between stations by a directed search over the track network. |
| `STBridges.*` | Freight Car Control, DynamicTimeTable and Auto Trains, reached by reflection only. |
| `STMigration.*`, `STSaveTools.cpp` | The migration tool and the save copy commands. |
| `STChatCommand.*` | `/st` (see `Commands.md`). |
| `STConfig.*` | Mods menu settings. |
| `STViews.h`, `STReadouts.cpp` | What the menus show: view structs, and the subsystem functions that fill them (trains' stops and arrivals too). |
| `STRemoteCallObject.*` | Carries menu edits to the server and readouts back. |
| `STAccess.*` | Who may change what (admin-gated controls). |
| `STDockHooks.*`, `STClipboardHooks.*` | SML hooks: dock start, and the game's copy/paste of settings. |
| `UI/*` | The panels added to vanilla menus, the platform, migration and monitor windows, and the controls they are built from. |

## Services

`CheckServices` runs every 5 s (server), once every station's factory has had its first scan:

1. **Factory scans** (`StepRateScan`, `ScanStation`): the stations with Supply or Demand platforms that are due, for
   about `RateScanStepMs` (10 ms) and at least one. Due: never scanned or with changed platform settings
   (`mRatesDirty`) first, then those scanned `RateScanSeconds` (5 min) ago, longest ago first. Each goes through
   `STSetup::ProposeStation` and `AnalyzeFactory`: `FFactory::InputRates` (what the factory uses at its most, this
   station's share) and `Product` / `Rate` (what it makes at its most). Fluids come in m³ and are kept in litres
   like inventories (`FStationRates`). A `FACTORY` line logs each scan.
   - **First scan** (`StepFirstScan`): after a load a timer runs these steps every 50 ms (once a frame at most) until
     every station has had its scan (`FACTORY first scan done`), and `CheckServices` plans nothing until then
     (`bRatesReady`); trains keep their saved jobs meanwhile. Before 0.87.0 the first plan came 5 s after the load
     with one station scanned and the scans went one per check: on the IB save (161 stations, 1.6 s of scans in all)
     the last rate came 13 minutes in, and the first plan moved 55 trains, some off a service whose rates weren't
     known yet (2026-12-10).
2. **The model** (`BuildServiceModel`, at most every 30 s or when something changed), in steps:
   - **Supply and demand** (`BuildSupplyAndDemand`), platforms grouped by station:
     - A **supplier** (`FSTSupplier`) per station and cargo (see Cargo): its Supply platforms set to exactly that
       cargo. Each item's rate is the scan's for its product, else what the machines behind those platforms make by
       their recipes (each machine once), together within the belts or pipes into those platforms
       (`STSetup::GetPlatformThroughput`), in car loads per minute (`STServiceMath::CarLoadsOfMix`), as `Most`
       (`ItemMost` per item); any item's rate unknown makes it -1, which counts as enough. Flows take at most `Rate`,
       `Most` times the share of its machines that can make its items now (`Running`, the items' steps by their
       rates, see Supply now).
     - A **demand** (`FSTDemand`) per station with Demand platforms: a slot (`FSTServiceSlot`) per Demand platform in
       platform order, its cargo, each item's rate (the scan's use, else the machines' recipes, shared over the
       station's slots taking it) and the slot's rate: the items together within the platform's belts or pipes, in car
       loads (`CarLoadsOfMix`). The demand's rate is its busiest slot's: a train brings one car per slot per round.
   - **Scores** (`ScoreSuppliers`), see Relays.
   - **Flows** (`AllocateFlows`, `FSTFlow`: a slot's cargo from a supplier, and how much): biggest demands first, each
     slot takes its rate (times the demand's run level, see Relays) from the suppliers of its cargo on the same rail
     network, lowest score first, then nearest, within their spare rate (`STServiceMath::Allocate`). The
     suppliers are those a train with one locomotive can drive from; if an item has none, those a push-pull train can
     (backing out, arriving from the far end): such flows are marked `bPushPull`. Before 0.70.5 the model looked only
     at one-locomotive routes, so a line of dead-end stations (the IB water line) had no suppliers and its push-pull
     train no service ("no consumer it fits has a known need"). Flows and run levels are worked out a few times
     (`UpdateRunLevels`, see Relays).
   - **Services** (`FormServices`, `FSTService`): the flows one train route carries. A demand's flows make its service
     (its seed): its suppliers, then its station (`FSTService::Pulls`); its sources (`FSTServiceSource`) are those
     flows. Services that need fewer trains together merge into one (see "Merging services"), and each gets its
     **anchor**, where its trains stand between rounds (see "Leaving the anchor").

     A service with a push-pull flow is **push-pull only** (`bPushPullOnly`): its round trip is timed for push-pull
     trains and `FitsService` turns away trains with one locomotive.
   - **Round trip:** from the anchor through its other stations (consumers and suppliers) in the order of the shortest
     round (`OrderStops`) and back, plus the stays (`EstimateTravelSeconds`, `EstimateStaySeconds`).
   - **Flow and need:** a slot's flow (`FSTServiceSlot::Flow`) is what its suppliers can give of its rate at its
     demand's run level, a supplier taken beyond its rate sharing its rate out in proportion. A service's flow
     (`FSTService::Flow`) is its busiest car's, a shared car's slots together. **Need** = flow x round trip. So no
     service gets trains that would run near empty for want of supply. Before 0.86.0 the need was the busiest slot's
     rate x run level x round trip x the whole service's supply share.
   - **Supply share** (`FSTService::Supply`): what its suppliers can give of what its flows take; below 90 % the
     service shows "supply N %".
3. **The split** (`AssignTrains`): the available trains (managed, not held, not driven by hand) and the services each
   fits (`FitsService`). The targets are `STServiceMath::SplitByPriority` of the trains that fit some service over the
   needs of the services some train fits (see Priority below); services left with none are unserved
   (`FSTService::Problem`, and `Cause` in a few words for the monitor's row). A train keeps its service by key
   (`FSTLoopKey`: the service's consumer stations in any order, in `FSTTrainState::Loop` and the service job's
   `FSTJob::Loop`), so the same service is found again in the next model; a train whose key names no service any more
   (its consumer merged or split up since) keeps its place on the service its first consumer is in now. A service that
   no train fits names the first train whose cars line up with its slots and why it doesn't fit (`FSTService::FitWhy`).
4. **Each train's job** (`UpdateTrainJob`): its service, unless it is switching patterns.

### Relays

A relay is a factory that takes items by train and ships what it makes only by train (a Nitric Acid factory fed
Nitrogen Gas by train). Taking from a relay costs the network what it was fed; taking from a factory fed without trains
(its own extractors) costs nothing, so services take from those first, and a relay whose output isn't needed asks for
less. Two rules, both falling back to the plain rule (nearest first, full rate) wherever the factory scan isn't sure:

- **What the scan finds** (`STSetup::LinkFactory`, `FSTFactoryLinks` in `FStationRates::Links`, with each `FACTORY`
  line): from the machines filling a station's Supply platforms upstream to the Demand platforms feeding them
  (`Inputs`), then downstream from all those machines what uses items up on site (`SupplyUses`); from the machines a
  station's Demand platforms feed downstream to the Supply platforms reached (`Outputs`) and what uses items up on site
  (`DemandUses`). Uses (`STTrace::FFlood::Uses`): generators, a sink not fed only through a smart splitter's Overflow
  output, a building the walk can't go on from (a space elevator; not storage or a splitter), and any platform without
  a Supply setting. A walk cut short at the scan depth, or an upstream platform without a Demand setting (a train on
  its own timetable may unload there), isn't sure.
- **Score** (`FSTSupplier::Score`): car loads per minute of the Demand slots feeding its factory over the car loads
  per minute its station ships, rounded to 0.01; 0 when its factory takes nothing by train, has a use on site (it runs
  anyway, so its byproducts cost nothing: the IB Rocket Fuel factory's Polymer Resin and Compacted Coal, made for
  generators on site and sunk on overflow), or a rate isn't known. It is fixed by the layout, not by what is taken, so
  the order can't flip between plans. Services take from lower scores first however far (a far source beats a relay next
  door: longer services, but what the relay would have used stays free).
- **Run level** (`FSTDemand::RunLevel`): a demand whose factory ships only by train (sure walk, no use on site,
  some outputs, no train on its own timetable stopping at an output station, every output's rate known) runs at the
  largest share taken (taken / rate) of any item its Supply platforms ship; anything else runs at 1. Its sources and
  need count only that share; at 0 it is shown idle (no trains, not unserved). The plan is worked out with every run
  level at 1, then again from what that pass took, until no level moves by more than 0.01 (`RelayPasses`, 4); each plan
  starts afresh, so the same inputs give the same plan. A relay short of its own supply is still counted at its full
  output as a supplier (it comes after sources fed without trains anyway).

A factory where a ground-fed and a train-fed line share one Supply platform is one factory with a score in between:
give train-fed lines their own Out station to have them come last.

### Supply now

A supplier's rate in the plan is what its factory makes at most (`FSTSupplier::Most`) times the share of its machines
that can make the item now (`Running`), so the consumers of a factory that stands take from other suppliers
(`UpdateSupplyNow`, at each service check):

- **Its machines:** those behind its Supply platforms of the item (`FSTPlatformConfig::Machines`, from the scan),
  each once. Without traced machines it counts as making its rate.
- **Can make it now** (`StandOf`): it runs; or it stands only because the item is backed up in its output (it waits
  for a train: the trains' doing, not the factory's); or, in a factory trains bring inputs to
  (`FSTFactoryLinks::Inputs`), it stands for want of input (the plan works out what it gets, see Relays). Without
  power, on standby, short of an input trains don't bring, or with another output backed up (a byproduct) it can't.
  An output is backed up (`BackedUpOutputs`) when its slot has no room for another production cycle: the recipe's
  product (or the extractor's cycle) times the production boost, against the slot's size. The game stops a machine
  there, often short of a full stack (12 plastic a cycle stops at 192 of 200).
- **Averaged** like a consumer's use, over `UseAverageMinutes` (5 min), from 100 % for a supplier first seen. The plan
  counts it in steps of a quarter, moved once the average is `SupplyStepMargin` (0.15) past the step, so small swings
  don't move trains; a stopped factory's share reaches half in about 3.5 minutes and none in about 12. A step change
  logs `SUPPLY` and plans again. Menus show "makes at most 2.60 (25 % now)" (`STNames::Now`).
- **A consumer's demand stays at its most:** what it uses is capped by what trains bring, so measuring it would keep a
  starved consumer starved. Its use only parks spare trains (Depot signals).
- A relay's run level (Relays) divides what services take by `Most`: a relay whose own machines stand gets that much
  less input, not all of it.
- On the IB save on 2026-12-10 No Man's Land Iron Ingot Out 1 stood while the plan still counted its 2,600/min. Grass
  Fields Iron Plate In 1 kept its service there, its train stood at the empty supplier for 20 minutes, and the iron
  plate line and the lines after it ran dry while Rocky Desert's ingot stations had 8,700/min to spare.

### Priority

Each Demand platform has a priority (`FSTPlatformConfig::Priority`: Low, Medium by default, High; 0.81.0), set in
its platform menu, for all of a station's Demand platforms at once on its station menu (the row shows none selected
while they differ), or by chat. A service runs at the highest priority its slots run at (`FSTService::Priority`).

**Upstream priority** (`RaisePriorities`, after the relay passes and before the services form): a slot runs at
(`FSTServiceSlot::Effective`) its own priority, raised to that of every slot fed by a flow from a supplier its factory
feeds: the Demand platforms behind a supplier station's Supply platforms (`FSTFactoryLinks::Inputs`) run at least as
high as the slots its flows go to, while those slots' demands run (run level above 0). So the input of a factory that
feeds a High consumer is brought as High, and a Low input feeding a Medium consumer runs as Medium; it repeats until
nothing rises (priorities only rise, so it ends). `RaisedBy` keeps the station of the slot that raised it. The
platform's own setting doesn't change: the platform menu, the station menu and its tiles, the monitor
("High priority (raised)"), `/st platform` and the SPLIT log line (", High (raised)") say it runs higher and which
downstream station raised it ("Runs as High: raised by downstream X."). The links are per station, not per item: a
station's Supply platforms share one factory walk, so a High consumer of one of its items raises every input
behind them.

A consumer's **full need** is its need rounded up (a need within 0.05 of a whole train
rounds down), at least one and at most the available trains that fit it. The tiers take turns from High down: a tier
whose full needs the trains left cover gets them all; otherwise it splits what is left in proportion to its full
needs (`Split`: one each while there are enough, then largest remainder) and the lower tiers get none. So High takes
trains from Medium and Low services until it has enough for its factory's theoretical input, and Low only gets trains
once every Medium service has its full need. Trains left once every full need is met go by need to consumers more
trains fit. With every consumer on Medium this is the plain split by need. Priority is part of the split's inputs,
so changing it splits again.

### Rebalancing

The trains are only split again when the split's inputs change (`mSplitInputs`): the services (`FSTService::GetId`),
their number of sources and priority, and the available trains with what each fits; or when a service's flow
(`FSTService::Flow`) moved by more than **Share trains out again after a rate change of** (`ResplitPercent`, 15 %) since
the last split (`mSplitRates`). Moving a train costs at least a round, so small rate changes (the server split 32
times in 20 minutes on rates changing in the third digit) move none. Round trips are left out, so learned travel times
don't move trains. On a new split, each train keeps its consumer while it fits there and the consumer isn't over its
target; consumers short of their target take free trains that fit them pair by pair: the train whose consist matches the
station best first (`GetMismatch`: cars it carries nothing in, plus how many vehicles, locomotives included, it has more
or fewer than the station and its platforms hold; 0 is exact), then the consumer furthest short, then empty trains, then
the nearest (`EstimateTravelSeconds` from its last station); trains left over go where they match best, then where they
fit furthest below their share. A train keeps its consumer on a new split as before, so a better match only changes
where free trains go. A train whose consumer changes logs a `SERVICE` line; each split logs a `SPLIT` line.

### A train's service

`MakeServiceJob`: the car beside each slot's platform (`FitsService`, the first dock map at the slot's station; slots
taking the same cargo may share one car), the slot's cargo, which it carries whole (see Cargo), and the supplier it
loads at: where there are several, picked by the train's rank among the service's trains so they share them by rate
(`PickByRank`), else any source of the cargo where that car stands beside a Supply platform set to exactly it. The job
has a leg per station with every car's loads and unloads there, one entry per item of its cargo: the car loads at its
supplier and unloads at each of its slots' consumers, a full car planned at each (a sushi car's items by their shares
of its slots' use; the platform takes what it has room for, so a shared car serves several consumers and what is left
rides on). At every stop of its round a car also loads its cargo where the platform beside it supplies that cargo
(0.87.2): the supplier picked for a car only shares out the plan's rates. Before,
with Freight Car Control a car skipped every supplier but its own, so on IB a train of Encased Uranium Cells loaded
cars 1 and 2 at Red Jungle and cars 3 and 4 only at Swamp, leaving Red Jungle's platforms 3 and 4 full beside two
empty cars (2026-12-11). The anchor is the last leg (see "Leaving the anchor"); the others
are ordered for the shortest round from it through all of them and back (`OrderStops`, `STServiceMath::OrderRound`,
0.65.0): every order is tried up to 8 stops (8! = 40,320 rounds), else each next the nearest. A pair with no known way
counts as 10^7 s, so an order with a way wins. Travel is `EstimateTravelSeconds`: the learned clear-way time, else Auto
Trains' or SmartTrains' estimate. Time rather than track length, so reversing and slow track count. Before, the order
was nearest-first and left out the way back to the consumer. The service's round trip (its need for trains) uses the
same order. Every car that has no work at a stop skips it (Freight Car Control). A service train starts at the first
stop that unloads cargo it holds, else at the first that loads. `FSTTrainState::CarSets` holds the pattern (each car's
items on the service). `UpdateTrainJob` leaves a service alone while its stops, cars and items stay the same.

### Skipping a stop

Since 0.65.0 a service train passes a pickup when every car loading there already holds enough to fill its consumer
platform when it gets there (`SkipIdleStops`, after each stop in `FinishLeg`; `IsPickupCovered`,
`STServiceMath::IsPickupCovered`). Since 0.83.0 one rule for any stop before the anchor: it is passed when it has
nothing to do there, every load covered and no car unloading there holding any of its item (a train passes a consumer
it has nothing left for).

- Enough: the platform's room now plus what its factory takes at most in the time until the train docks at the
  consumer its car unloads at next, never more than the whole platform. The top rate is the consumer slot's item rate
  (`FSTServiceSlot::ItemRates`, the scan's or the machines' recipes). With no rate known the platform may be empty by
  then, so the car must fill all of it.
- The time: the trips over the stops until that consumer, with the stays between (`EstimateTravelSeconds`,
  `EstimateStaySeconds`). An unknown trip passes nothing.
- With **Wait for full cars** only a full car passes its pickup.
- The timetable is moved on to the next stop (`SetCurrentStop`; Auto Trains is told), only while it is heading for that
  stop. Several stops in a row may be passed; the anchor never is.
- Never a pickup whose next stop is the station the train just left (0.65.1). In 0.65.0 a train leaving its full
  consumer (another train needed the station, or its suppliers held half a load) passed its only pickup and docked at
  the consumer again at once: on the IB server on 2026-12-07, 52 trains did so 12,204 times in 12 h. Trains of one
  consumer pushed each other out in turn (11,995 of 12,556 consumer departures), and Auto Trains logged 2,978
  STOP BACK lines. A train leaving its consumer therefore always visits at least its last pickup.
- Log: `SKIP <train> passes <station>, stop N of M: holds X, needs Y (platform P of C, rate for T s)`, or for unloads
  `car N holds no X`. Before 0.86.0 it said `at its consumer in T s` first.

### Trip times

A trip's time between two stations (`FSTTripTime`, `LearnTrip`) is the second fastest of the pair's last 8 trips
(`Recent`, saved): how long it takes on a clear way. Before 0.57.0 it was a running average of every trip (each capped at
1.5 times the estimate), so jams made the trips slow, the slow trips raised the round trips and with them each
consumer's need for trains, the split moved loaded trains to the jammed services, and those became switching trains that
made the jams worse (IB server 2026-12-03: one train moved four times in 20 s, Dune Desert Cooling System In 1 "needing"
31 trains). A split also leaves a train carrying its service's cargo with its consumer even over target (`Keeps`).
  Since 0.62.0 that is only cargo of its own service (leftovers of another don't count) and only while its consumer took
  everything it brought last time (`FSTTrainState::bConsumerFull`, set when it leaves its consumer): before, any cargo
  kept a train, and a consumer whose buffer was full kept every train it had, as none ever left it empty (Dune Desert
  Cooling System In 1, 8 trains for a target of 3 on 2026-12-03, 4 of them in a gridlock of 16 around it). A consumer
  over its target with a train that may move and fits a consumer short of its own also starts a new split ("SPLIT
  again" log line); otherwise the split runs only when its inputs change.
  Since 0.68.0 the fullest trains keep their places first (`FillOf`, share of their cars' room filled), so the emptiest
  move; and a train given its consumer less than that consumer's round trip ago stays (`ServiceSince`, `Settling`), in
  the split and in the "SPLIT again" check. Why: on the IB server on 2026-12-08 a one-car fluid train went Nitric Acid,
  Heavy Oil Residue, Nitric Acid in 7 min; moved back still holding 2,023 m3 of Heavy Oil Residue its full consumer
  couldn't take, it tried four consumers and sank 1,960 m3 after 11 min.

### Joining a service

A train a player manages (locomotive menu, `/st train manage`, **Manage new trains**) starts on the service it fits
whose anchor is nearest it (`JoinNearestService`), if that anchor is within **Join a station's service within**
(`JoinRadiusMeters`, 50 m, 0 to 10,000): the shortest straight line from any vehicle's centre to the station's or one of
its platforms' centres. Nothing else decides: not the rail route, not whether the service needs trains. With none in
reach the next split places it, like any other train. Why (0.90.0, 0.90.2): placing a train beside a station is how a
player says which service it is for. Before, the shortest rail route of the five nearest decided, measured ahead of
each locomotive: a train built facing away from the station beside it had to loop round, so a station 1 km on won (IB,
2026-12-11). It counts as settling there (`ServiceSince`) and as one over that service's
target while it settles (`FSTTrainState::bJoined`, `Extra` in `AssignTrains`: left out of the "SPLIT again" count and of
the places kept up to the target), so no other train moves for it. After a round trip it is like any other train: a
later split may move it, or another train, to where trains are needed more. The migration manages many trains at once
and leaves them to the split. Until a train is running the service (switching patterns first), the consumer's panels
list it as due ("switching to this station's service").

### Switching patterns

A train given another consumer first gets rid of cargo its new service doesn't carry in that car (`HoldsOtherCargo`). It
loads nothing meanwhile. `FSTTrainState::ClearingSince` marks when it started. Deliveries and Sink trips unload only
that cargo (`MakeUnloadJob`'s `Keep`, 0.59.0): before, they also unloaded cargo the new service carries in that car, at
whatever consumer took it. A station the train stands in past the stop point isn't picked (0.59.0, "Behind its
stop"). The check runs against the service planned as if its cars were empty (`MakeServiceJob`'s `bAsEmpty`, 0.90.1):
a car holding other cargo loads nothing (0.88.0), so a train whose every car held some had no service job and stood
idle with "no car can load" instead of clearing (IB, 2026-12-11: a water train given the Rocky Desert Encased Uranium
Cell service, still counted as one of its 2 trains).
- **Deliver** (`ESTJobKind::Deliver`, `MakeUnloadJob`), one stop each, unloading once: its old consumer (its service's
  `AnchorStation`) first, then the nearest other consumer whose platforms take some of it. Each consumer gets one try
  per clearing (`FSTTrainState::ClearTried`), and one it can't finish at is given up (0.58.0: no way there from its last
  station, a self-driving error about the way there lasting a minute (no path, invalid next stop or locomotive
  placement; 0.58.1: not a long wait at a signal, which is Auto Trains holding it in traffic), or longer than the Sink delay; logged "gives up its delivery") and
  counts as tried; a Sink given up isn't picked again in that clearing. On 2026-12-03 a delivery that couldn't finish
  stood 15 h and held up 46 trains. Whether one has room shows only once there, and before 0.56.0 trains
  went back to the station they had just left full, round and round. A delivery or Sink trip under way runs to its end
  (`UpdateTrainJob` returns for it on the periodic check; `FinishJob` picks what comes next): re-picked every check
  (2.5 s), the nearest consumer changed as the train moved and its timetable with it, 124,067 jobs in 23 h on the IB
  server (2026-12-02), and switching trains turned off onto switches they were then left standing on.
- **Sink:** the station menu's **Make it a Sink station** sets every cargo platform of the station to Sink (or all off
  again; `SetStationSink`, 0.61.0): there is no use for a few Sink platforms among others, but each platform's menu
  still offers Sink. A Sink platform deletes the cargo the car beside it came to get rid of as soon as the train docks
  (`OnDocked`, 0.60.0; "SINK ... deleted" log line), so it needs nothing connected, and any Sink platform, freight or
  fluid, takes items and fluids alike. The cargo earns its AWESOME Sink points as if sunk (`CreditSinkPoints`,
  `AFGResourceSinkSubsystem::AddPoints_ThreadSafe` once per item); a fluid counts as its packaged item, found from the
  Packager recipe that takes the fluid in and makes one solid item, at that recipe's items per m3 ("SINK ... counts as"
  log line, once per fluid).
  Before, it unloaded into the platform and needed belts to an AWESOME Sink; fluids, which no Sink takes, had nowhere to
  go. Once **Send leftovers to a Sink after** (`SinkAfterMinutes`, 10 by default) has passed since it started,
  or when no consumer it hasn't tried takes its cargo, the nearest station with a Sink platform beside a car holding
  cargo that no other train is heading to or docked at (`FindSinkStation`): one train per Sink at a time, for as long
  as the Sink delay. A train whose Sink trip began longer ago than that (held up on the way) no longer keeps the
  others from it: on the IB server one Sink train stood behind a jam for 61 h and no other train could use the only
  Sink. No train queues
  for a Sink. On 2026-11-25 ten trains switched at once and eight took their leftovers to the same Sink straight
  away; their queue on the main line joined a circle of waiting trains and stopped about 37 trains.
- With every Sink taken and no consumer taking its cargo, it starts its service with the cargo. It never stands waiting.
- **After each round** still holding such cargo, the whole procedure runs again with every consumer untried
  (`FinishLeg`, 0.59.0; "still holds cargo its service doesn't carry" log line): a consumer that had no room may have
  now. Before, only a Sink was tried after a round, so cargo no Sink takes (fluids) or that every consumer had once
  turned away rode along for good: on 2026-12-03 one train had carried Heavy Oil Residue round its Sulfur service for 7
  days moving nothing, and another had carried Nitrogen Gas for 16 h in the two cars its Cooling System service needs
  for Heat Sink and Motor.
- Then its service (after a Sink stop without another check). With no consumer or Sink platform for its cargo at all it
  starts its service with it, with a warning (`/st emptycars` clears it).

### No train stops on the line

A train left without a service is only stopped (autopilot off, `Park`) where it is docked, or when its timetable is
empty. Otherwise it drives on to its timetable's next station and is stopped when it docks there (`StopAtStation`,
`bStopAtStation`). 0.54.0's "waits for a free Sink" stopped trains where they stood, out on the line.

### Moving out of the way (0.91.0)

A train without a job parked in a station that another managed train's job stops at (a service's every stop, the rest
of a one-off job) drives out, so the trains coming for that station don't queue on the main line
(`MoveOutOfTheWay`, from `UpdateTrainJob` every service check). It goes to a free depot signal (`SendToDepotSignal`,
with `bDepot` set: it waits there until a service gives it a place, and then counts as that service's spare), else to
the nearest station by travel time that no job stops at, with no train standing in it and a way there the game finds
(the nearest 5 checked with `CanReachNow`), with the none filter both ways so it moves no cargo, and parks when it
docks (`bStopAtStation`). At most once a minute per train (`mMovedOutAt`). Only timetables and the game's own pathing
are used, so it works with vanilla signals. Logged as `MOVEOUT`.

### One line

Push-pull lines: stations at the two ends of one track with no place to pass, such as the water line on the IB server
(In 1 and In 2 at one end, Out 1 and Out 2 at the other, one 100 m track between). Two trains going opposite ways
between two such stations can never pass. A service train whose next stop is taken would drive out and meet the train in
it, which needs to come out the same way; no traffic logic (Auto Trains or signals) can untangle that. So a service
train goes on to a station on one line with the one it leaves only once that station is free, and takes another station
doing the same work if its own is taken. With fewer trains than stations, a station is always free, and the free one
walks round the line, like the teeth of a harmonic drive.

- **One line** (`IsOneLine`, `STServiceMath::IsOneLine`): the ways from one station to the other and back
  (`FSTTravel::FindWay`, shortest by track length, push-pull trains may back out and arrive from the far end) run over
  the same tracks once the two stations' own tracks are left out. Double track, or a passing loop the two ways use
  differently, is a place to pass, and the rule doesn't apply: the train drives on and Auto Trains or the signals hold
  it where it can wait. Kept per pair for 10 min; `LINE A and B are on one line` is logged the first time.
- **Free** (`IsStationFree`): no other train's vehicle stands on the station's or its platforms' tracks, and no other
  self-driving train that isn't docked has it as its next stop (on its way there, or held back by Auto Trains or a
  signal). A train docked elsewhere with it as its next stop hasn't taken it yet. A train standing with its autopilot
  off hasn't taken it either.
- **Nothing coming the other way** (`FindOncoming`, 0.87.1): no other self-driving train that isn't docked stands on
  the tracks between (`FLineCheck::Between`) or in a station at the far end, with its next stop not there (so it comes
  this way). Free stations at both ends weren't enough: on the IB water line on 2026-12-10 the Out 2 train left for In 2
  four seconds before the In 1 train left for Out 1, the two met on the 100 m track, Auto Trains let one pass through
  the other, and the Out 2 train ended up standing in In 1, from where In 2 (the bay beside it) can't be reached. Both
  trains stood from then on.
- **The same work** (`MakeSameWork`, `GetLineStops`): another supplier (for a pickup) or consumer (for its delivery)
  on one line with the station it leaves, where every car working at the stop stands beside a Supply (or Demand)
  platform of its item, no more than twice as far as its own plus 60 s. Its own comes first, the others by travel
  time.
- **Which** (`PickLineStop`, `STServiceMath::PickFreeStop`): the first free one that no train waiting longer wants. A
  train waits in turn.
- **When** (`BeginLineWaitIfTaken`): as its dock ends (the hook after `AFGTrain::OnDockingComplete`, before the train
  drives on), as it goes on from waiting at its anchor (`EndAnchorWait`), and from the monitor for a service train
  standing in the station it left with its autopilot on (a new job written there, or a dock the hook missed).
- **Waiting** (`bLineWait`, saved; `CheckLineWait` every monitor pass): it stands in its station with its autopilot
  off until one is free. Its stop is then made at that station (`FSTJobLeg::PlannedStation` keeps its own;
  `UpdateTrainJob` counts the stop as its service's own) and its timetable written again; the next time round it tries
  its own first again. A train waiting for a station counts as needing it, so a train waiting at its consumer there
  goes on (`FindTrainNeeding`, its own station only). A stop made at another consumer is that round's consumer:
  the train unloads and may wait there as at its own.
- A line with as many trains as stations can't move: every station holds a train waiting for another. The rule keeps
  them standing in stations; after 10 min a warning names the stations. A line needs at least one station more than
  the trains running on it can use (three trains on the water line's four stations). Only stations doing the same
  work count: three trains of one consumer whose two pickups give an item the other consumer doesn't take have three
  stations, not four.
- Only service trains. Deliver and Sink trips choose their station themselves.
- Log: `LINE <train> waits in <station> ... until a station for its next stop is free on the one line: <stations and
  what takes them>`, `LINE <train> goes to <station> for stop N of job J instead of <its own> (...)`, `LINE <train>
  goes on from <station> after N s: <why>`. Fleet view: "Waiting for a free station".

Tested offline (`SmartTrains.Lines.*`): a simulation of service trains on such lines with the traffic side reduced to
one direction on the line at a time, random stays and consumer waits. Three trains on the water line (two services on In
1, one on In 2, two sharing Out 1) run 4 h without a stall; the same trains each driving to their own stops stall (two
trains swap ends); four trains stall with the rule too, standing in stations; eight trains on a ladder of five plus five
stations with two items run. Auto Trains' own simulations (`AutoTrains.Sim.*`, branch at-pushpull) dispatch the same
way and show its planner moving them on the water line, ladders, passing loops and a wye.

### Leaving the anchor

A service's **anchor** is its last stop, where its trains stand between rounds (`FSTService::Anchor`, chosen in
`FormServices`): a station no other service with a need uses, so the standing train blocks no one, one where the
service loads first; else one of its consumers; of those the one most of its cars work at. Only stations all its
trains stop at count: its consumers, and a supplier that is a car's only one. So a service gathering from shared
suppliers stands at its consumer, as before 0.86.0; one distributing from its own supplier stands there and waits to be
full; with both ends its own it stands at the supplier. A train with a car that can't load anywhere stands at its first
consumer it stops at.

SmartTrains decides when a service train leaves it (`BeginAnchorWait`, `CheckAnchorWait`, `EndAnchorWait`): since 0.64.0
at a consumer, since 0.83.0 also at a push supplier, since 0.86.0 by one rule at any anchor
(`STServiceMath::DecideAnchorExit`, which replaced `DecideConsumerExit` and `DecideSupplierExit`). It stands with its
autopilot off between docks, docks again where it stands while cargo can move there (`HasAnchorWork`: room for what it
holds, or stock for its room), and goes when another train needs the station. One rule for a full train and an emptied
one:

- Why: an empty lap is traffic through the busiest junctions for nothing. On the IB server on 2026-12-05, 83 of 196
  consumer visits moved nothing. A full train found its consumer full, unloaded nothing, then visited its full
  suppliers and loaded nothing. 35 of 69 trains did this at least once.
- 0.63.0 held an emptied train with its autopilot off on its station's track. Where that track carries through traffic
  it blocked the line: the Nitric Acid train stood 1,168 s, named in 41 Auto Trains BLOCKED reports, with 23 trains
  forced through by Auto Trains' safeguard. Its release check read other trains' live paths, which Auto Trains had
  routed round it or couldn't route at all, so the need never showed.

How it works:

1. A service train docks at its anchor (the dock hook after `AFGBuildableRailroadStation::StartDocking`, or the
   monitor) and moves its cargo once, by its stop's own rules. When the dock is over (the hook after
   `AFGTrain::OnDockingComplete`, before the train drives on) the rule below decides: it goes, or it stays standing in
   the station with its autopilot off (`bConsumerStanding`, saved; the timetable stop it goes on to in
   `ConsumerNextStop`). Since 0.67.0: until then it stayed docked (the station's live rules set to *fully unload* for an
   hour, `SetDockStay`), so players couldn't open the train or its platforms for as long as it waited.
2. Standing, it is looked at every 2 s. When a platform has room for half a car of what the train holds for it (or all
   of it), or holds half a car for a car loading there (or all its room) (`HasAnchorWork`), it docks again where it
   stands (`DockAgain`, see "Docking again where it stands" below) and moves cargo once more; the rule is taken again
   when that dock is over. If it can't, it goes with its cargo. It goes (the timetable set to `ConsumerNextStop`, the
   leg finished as on leaving, autopilot on) when any of these holds:
   - **Another train needs the station.** That is any self-driving train whose next stop is the station, or whose
     route to its next stop crosses the station's or its platforms' tracks, or any track the waiting train stands on
     (`GetBodyTracks`). That last set is walked from each car's middle to 10 m past its ends (`BodyClearance`), in
     1 m steps along the switches as set; each switch passed adds every track that meets there. Since 0.64.3: on
     2026-12-07 a Nitric Acid train longer than its station stood with its end on a switch. A train whose route
     crossed another branch of that switch waited 4,655 s, and six more trains queued behind it. The route is the game pathfinder's from
     where that train is now, from its locomotive with the shortest route, ignoring other trains
     (`FindTrainNeeding`, `FindGameRoute`). So a train Auto Trains or a signal holds back still counts, and it works
     the same with signals and without Auto Trains. Routes are kept per train while it drives along them, at most
     4 searches per monitor pass. Trains waiting at their anchors don't count.
   - **A consumer on its round is due** (`FindDueItems`) **and its round brings it something** (`GetRoundShare` over
     those items above 0), since 0.89.0 with no minimum. Due means the item's platform would run out less than
     `DueMarginSeconds` (60 s) after the train got there leaving now: it lasts what it holds over the factory's top rate
     from it, past the time until then (`GetArrivals`: the trips and stays of its round; the service's round trip when a
     trip isn't known), or it is empty when the rate isn't known (`STServiceMath::SecondsToSpare`). The round brings an
     item the anchor unloads that its car holds none of, or one another stop unloads that its car holds. This goes before
     the anchor's own work, so a train still unloading other cargo leaves with it. Since 0.65.2; until 0.89.0 it went
     only with half a load of those items, so a slow item kept a factory waiting.
   - **Nothing more moves at the anchor** (`HasAnchorWork` false) **and its round moves a full load**
     (`STServiceMath::FullRound`, 98 %), car by car. `GetRoundShare` follows its stops before the anchor, leaving now: a
     load takes what the platform will hold when the train gets there, less what trains heading there first will take;
     an unload what the platform will have room for then (its room plus what its factory takes at most until then, up
     to the whole platform). Each car counts its loads or its unloads, whichever is more, as a share of the car full,
     and the round's share is their average, so every car counts alike whatever it carries. A supply platform counts
     what it holds plus what its machines make until the train gets there (`GetSupplyRateNow`: recipe rate times
     current productivity, so a stalled factory counts as making nothing).
     - So a train waits for full cars as long as no consumer on its round needs it, and its most urgent consumer
       sets when it goes: a merged train of Sulfuric Acid and Pressure Conversion Cubes leaves on the acid consumer's
       clock with what cubes it has, and a train of a slow item alone waits as long as its consumer's stock lasts.
       Throughput is what each stop loads and unloads, which full cars do best. A consumer that isn't using its item
       never comes due, so a train facing it waits for room for a full load, or for another train to need the
       station.
     - Before 0.89.0 the round had to move half a load (`SupplyShare`), counted in inventory units, so litres outweighed
       items 1,500 to 1 on a mixed train, and the cars loading at the anchor had to be full first (`IsServiceFull`),
       however long that took: on IB on 2026-12-10 the Sulfuric Acid and Pressure Conversion Cube trains stood at
       their acid supplier until the other train needed the station, with their rounds at 55 to 96 % of a load.
       Before 0.86.0 a consumer counted only its round's loads (`GetRoundSupply`) and a push supplier only its unloads
       (`GetRoundDemand`).
   - Its service changed, it was held, a player switched its autopilot on, or a player drove it out of the station.

   A player sitting in the driver's seat (autopilot off) doesn't end the wait: it holds while the train is in the
   station (`STLayout::IsTrainAt`) and is looked at again once they get out. The one-track line wait (`CheckLineWait`)
   does the same. Since 0.70.3: before, sitting down ended the wait at once (the timetable moved on, the stop counted
   as done), and on getting out the autopilot check (`AUTOPILOT ... switched back on`) sent the train on to its next
   supplier without the supply it had waited for. Players used that to get waiting trains going; switching the
   autopilot on does that on purpose.

   While it stands, readouts show it as waiting with the reason (`ConsumerWaitWhy`, `DescribeWork`; train view
   state 6, "Waiting").

   Why the shortage rule: a factory short of one input stops drawing the others, so their platforms keep a little room
   and the train kept unloading them a few items at a time. On the IB server on 2026-12-07 the Steel Pipe factory's
   train stood 80 min at its consumer trickling Concrete in while the factory had no Steel Ingot. With no Steel Pipe
   made, 5 of 12 trains at the Steel Pipe pickup loaded nothing, and the Heavy Modular Frame train stood 67 min at its
   consumer trickling Encased Industrial Beam in with its Steel Pipe car empty.
3. While it stands its stop isn't over: the monitor doesn't count it as undocked (`bWasDocked` stays set), so a dock
   again where it stands is no new stop, and the autopilot check leaves it off. A save made while it stands keeps
   `bConsumerStanding`; after loading the wait carries on. A save from 0.64.0 to 0.66.0 made during a docked wait keeps
   the station's *fully unload* rules; every dock SmartTrains sees starts by releasing such a stay (`IsDockStayHeld`).
   After loading, the monitor sees a restored dock at the station the train counts itself docked at
   (`AFGTrain::mDockedAtStation`) and takes the wait up again. Since 0.65.3.

   Why: until 0.65.2 a dock the dock hook missed was placed at the stop before the timetable's current one. A dock
   restored from a save (Modular Stations Dock Fix re-docks the left-hand stations) doesn't move the timetable on, so
   the train was placed at its last pickup. SmartTrains never took its wait up nor released the stay, and a consumer
   that couldn't take all its cargo held it for good. On the IB server on 2026-12-08, 8 of 33 trains docked at load
   were placed at the wrong station. Five were still docked when the log ended, with no departure logged since
   2026-12-07 07:08 UTC; one was the Heat Sink factory's train, so the five Cooling System trains loaded nothing at the
   Heat Sink station 23 times in 53 min. Three more left their consumer as if leaving a pickup and stood over 10
   minutes on the consumer's track, heading for it.

Not with **Wait for full cars** (then the game's *fully* rules do it: full at loads, full or empty at the anchor, not at
a stop where a shared car unloads, as it keeps the rest for its other consumers), for held or depot trains, or in
observe-only mode. Log: `STAND ... waits at ..., standing with its autopilot off` once a train is done moving cargo and
still waits, `STAND ... docks again at` for each top-up, `STAND ... goes on from ... after N s: why` when it goes
(Verbose for a train that only moved its cargo). Before 0.86.0 these read `CONSUMER` (at a consumer) or `SUPPLIER` (at a
push supplier). Fleet view: "Waiting between rounds".

The game side, read from the shipped DLL (game 1.2.5.1):
- `StartDocking` docks the cars (`DockVehiclesToPlatforms`), then copies the timetable stop's rules into
  `mCurrentDockedWithRuleSet` and zeroes `mCurrentDockForDuration`, which the station's `Factory_Tick` counts up while
  a train is docked.
- Each cargo platform's `UpdateDockingSequence` (on a timer, every `mWaitForConditionUpdatePeriod` while waiting)
  first runs `EvaluateRuleSet`, which copies the station's rules and docked time into the platform.
- `CanCompleteDocking` then lets the train go:
  - with *fully*, when the car is full (load) or empty (unload), or no item may move under the filters, and, with
    *duration and rule*, also once the duration has run;
  - without *fully*, once the duration has run.

### Timetables

A service is written once: all its stops, which the game's timetable repeats by itself. Every stop is *load/unload
once*: the train moves what is there in one go and goes on, so it never holds a platform waiting for cargo or room.
Filters are set to the stop's items, `IgnoreFullLoadUnloadIfTransferBlockedByFilters` on. With the **Wait for full
cars** setting (`bWaitForFullCars`, off by default) a service's pickup and delivery stops are *fully load/unload* with
*duration and rule* and a duration of 0 instead (it leaves only with full or empty cars); changing it rewrites every
service.

The game moves a timetable's current stop on when the train docks (`AFGTrain::Dock` calls
`AFGRailroadTimeTable::IncrementCurrentStop` before `StartDocking`; nothing else does). So a job written while the
train is docked at one of its stops starts from the stop after it (`WriteJob`); `MonitorTrains` reads the stop docked
at as the one before the current. While a train is docked the station keeps its own copy of the docked stop's rules
(`mCurrentDockedWithRuleSet`), so rewriting during a dock doesn't change the stay. Writing the same stops again is
skipped (`WrittenStopKeys`). With Freight Car Control the stops go through its `ExternalSetStops` with the skipping
cars; Auto Trains is told (`ExternalTimeTableChanged`).

The stay ends by the game's rules (`AFGBuildableTrainPlatformCargo::CanCompleteDocking`): *fully load/unload* lets
the train go when the car is full (loading) or empty (unloading), or the transfer is blocked by the none filter;
*duration and rule* needs both. `[None]` is a filter list holding only a null class, "transfer nothing"; an empty list
would mean "everything".

- **Docking in place (0.39.0)**: a train standing in a station (not docked) can't dock by driving there.
  The game reports a stopped train that stands in a station as `ETrainDockingState::TDS_ReadyToDock` (with self-driving
  off too: 45 of 81 such cases, the OWNSTATION log line); `AFGTrain::Dock()` then docks it there, as the player's dock
  button does. `WriteJob` calls `Dock()` after writing the timetable when the first stop is the station the train
  stands in and it is ready (`DOCK ... docks where it stands` log line). `AFGTrain::TickAtc` ends with
  `UpdateReadyToDock`, which sets ready to dock when the next connection ahead belongs to a station that `CanDock`s the
  multiple-unit master, its distance is within `DOCK_DISTANCE` of `DOCK_STOP_OFFSET` and the speed is below
  `DOCK_SPEED`. Trains standing too far out of the platforms (not ready) leave and come back.
- **Docking again where it stands (0.69.1)**: the train standing at its consumer (above) is docked again by the
  game's own autopilot. 0.67.0 called `AFGTrain::Dock()` on a train that was ready to dock. A standing train never
  is: on the IB server on 2026-12-08/09 that happened 0 times in 8 h against thousands of failures, and a coal train
  stood about 6 h with room at its turbofuel factory. From the server DLL:
  - `AFGTrain::UpdateReadyToDock` runs only at the end of `AFGTrain::TickAtc`, and only while the automatic control has
    a path. `AdvanceTargetPoints` fails without one, and `ClearPath` returns early.
  - `SetSelfDrivingEnabled` clears the path whenever it changes. Switching autopilot off also clears the
    multiple-unit master, and `TickAtc` runs only for a train that has one.
  - `OnDockingComplete` sets the docking state back to none, and `Dock()` also needs `mAtcData.CurrentConnection`
    (the station's track connection).

  `DockAgain` therefore does what arriving does:
  1. It sets the timetable to the consumer stop (the one before `ConsumerNextStop`).
  2. It switches autopilot on.
  3. It makes the locomotive whose forward connection is the station's, within `DOCK_DISTANCE` of `DOCK_STOP_OFFSET`,
     the master.
  4. It gives the automatic control a path of that one connection with the station
     (`FSTPlatformAccess::DockWhereItStands`, follow-path state). `TickSelfDriving_FollowPath` checks that the
     path's station is the timetable stop's.

  The next railroad tick finds it ready, and the follow-path state docks it itself. `ConsumerRedockAt` marks the
  autopilot as SmartTrains'. When the dock is over, a train that stays has its autopilot switched off again. Not
  docked within 10 s, or no locomotive at the stop point: it goes on with its cargo.
- **No way back (0.58.2, wider in 0.64.0)**: no job starts at the station the train last left before it has docked
  anywhere else (`IsJustLeft`). Standing in it, past its stop point, the game never reverses the train, so it stood
  there for good: 7 trains did on 2026-12-03. Already on its way out, it had to turn round through junctions other
  trains needed: Auto Trains logged 4 STOP BACK on 2026-12-05.
  - It happened when a service was given just after the train left its consumer still holding cargo ("its consumer comes
    first"), and to a delivery of leftovers to the consumer it had left.
  - `WriteJob` starts such a service at its next stop at another station (`SERVICE ... just left` log line), and each
    service check writes a service again whose current stop is that station.
  - A delivery or Sink trip never goes there. One already under way is given up, and the station counts as tried.
- **Only where it can get to (0.64.0)**: a delivery or Sink trip goes only to a station the game's pathfinder can drive
  the train to from where it is (`CanReachNow`). A trip under way is given up once it can't. Sink trips to stations the
  train couldn't reach in its direction stood on a main line with no path.
- **A service too (0.87.1)**: `WriteJob` starts a service at a stop the game can drive the train to (`CanReachNow`,
  or it stands in that station ready to dock); the next stop of its round that is one, else. A self-driving error
  saying it has no way (`SDLE_StationUnreachable`, `SDLE_NoPath`) has its job written again after 5 s, which moves it on
  the same way, and a delivery gives up on `SDLE_StationUnreachable` as on the other way errors. Before, nothing moved a
  service train the game couldn't drive to its next stop: the IB water train standing in In 1 waited for In 2 (the bay
  beside it) for hours.
  - The station it just left is only passed over while another stop of its round can be reached (0.87.2): it has "just
    left" until it docks again, however long ago. 0.87.1's rewrite of the water train had no other stop than Out 2, the
    station it last left, and wrote In 2 again.

A train without a service (it fits no consumer, its consumer went away, or no stop could be made) gets self-driving
switched off where it stands (`Park`) with the reason kept for readouts (`FSTTrainState::IdleReason`).

## Car patterns

A consumer station's Demand platforms, in order from the station, are its pattern: platform *i* gives the cargo (an
item or a sushi group, see Cargo) of the car beside it when the train docks. A train fits a consumer when, in its first dock map there, a
freight car stands beside every Demand platform, fluid platforms included: a freight car carries items or fluid,
whichever it is given, and cargo its new service doesn't carry is unloaded first (`HoldsOtherCargo`), so the fit
ignores what a car holds (it would otherwise change every time a car empties, and split the trains again). Its service
gives each of those cars its slot's cargo, and only those cars carry anything; the others skip every stop. `/st patterns` and
the monitor's Consumers tab show every consumer's pattern and its trains.

## Cargo (0.92.0)

What a car carries is a cargo (`FSTCargo`): one item, or a **sushi group**, the items one platform is set to together
(several items on a Supply or Demand platform). A group is a cargo of its own, as if it were an item not in the game,
keyed by its exact set of items in any order: {A, B, C} is one cargo, {A, B} and {A, B, C, D} are others, and so is A
alone. So only Supply platforms set to exactly a group's items supply it, only Demand platforms set to exactly them take
it, and everything that matches an item matches a cargo the same way: suppliers, flows, service sources, shared cars,
relays' run levels and the cars' loads. A sushi car loads and unloads all its items at each of those stops (one job
entry per item, so the stop filters and the transfer check cover them).

- **Rate:** a slot's or supplier's items together, each over a car full of it (its stack size: a car of mixed items
  fills slot by slot), and no more than its platforms' belts or pipes carry, every item scaled down alike
  (`STServiceMath::CarLoadsOfMix`, also for single items). The scan or the recipes give each item's rate as before;
  summed over seven items fed by one belt they would claim seven belts.
- **Shown rates (0.92.6):** menus show a rate of one item in items (or m3) per minute (`STNames::Rate`, over an empty
  car's capacity of it) and a sushi group's in car loads per minute (`STNames::Loads`, two significant digits below
  0.1); the monitor's tables and service totals stay in car loads, as they add up different items.
- **Supply now:** each item's share of machines that can make it now (`mSupplyNow`, per station and item), weighted by
  the items' rates; a stopped maker lowers only its own item's share.
- **A car's room:** its items share it (`STLayout::GetCarFill`, `GetCarRoom`): a round's loads, the anchor's work and a
  full car count shares of the car, not one item's units.
- **Shown as one:** `STNames::Cargo`, "Sushi: Fused Modular Frame + 6" (the first item by class name), in the station
  and platform menus, the train's cars, the monitor and the log. Views carry the first item (its icon) and `ItemCount`.
- **Why (0.92.0):** players feed hubs with sushi belts. Before, a Demand platform with several items was an item group
  whose car carried one of them, picked by the train's rank; a platform holding all seven refused six in every car, so
  the platform filled, the belt backed up and even the picked item stopped coming (a player's 7-item platforms,
  2026-12-11).
- Skipping a pickup and a consumer coming due still go item by item: a sushi car passes its pickup only once every one
  of its items is covered.

## Saves

0.50.0 dropped the old dispatcher's saved fields (platform targets, least per visit, priority and manual rates; jobs'
trip fields; trains' unwanted-cargo time); unknown properties are skipped when an older save loads. `mLoopsVersion`
(0 in older saves) makes `PostLoadGame` drop every train's job, consumer and pattern once, so each managed train gets
its service. The Depot Signal class is gone: a save holding them loads without them.

0.80.0 keeps a train's service as an `FSTLoopKey` (`FSTTrainState::Loop`, `FSTJob::Loop` for a service job). The train's
`LoopConsumer` (its service's first station) is still written on save, so an older build loading the save keeps each
train's service; a save without `Loop` gets it from `LoopConsumer`, and a service job's from its `AnchorStation`, on
load.

0.81.0 keeps priority per Demand platform (`FSTPlatformConfig::Priority`). Loading a save with `mLoopsVersion` below 2
copies each station's `FSTStationConfig::Priority` to its Demand platforms once. On save each station's config gets
its Demand platforms' highest priority (Medium ones are left out), so an older build loading the save keeps roughly
the same priorities.

0.85.0 calls loops services everywhere but in saved names, which keep "Loop" so saves load in either build:
`FSTLoopKey`, `FSTTrainState::Loop`, `FSTJob::Loop`, `LoopConsumer`, `ESTJobKind::Loop` and `mLoopsVersion`.

0.87.0 copies the station priorities of a save from before 0.81.0 once the world is up (`MigrateStationPriorities`,
at the first factory scan step, or before a save that comes first). Until 0.86.0 it ran in `PostLoadGame`, where a
platform doesn't lead to its station yet: on the IB save the 5 station priorities found no Demand platform and were
lost (2026-12-10). A log warning says so when none is found.

0.86.0 drops the push or pull setting (`FSTPlatformConfig::Distribution`): an older save's value is skipped on load, and
an older build loading a 0.86.0 save reads every platform as Pull. A train key with `FSTLoopKey::Pushes` (a push
service's) names no service any more, so such a train gets a new one at the next split. A merged service's key holds
all its consumers; `LoopConsumer` keeps the first, so an older build puts the train on that consumer's service.

## Station set-up (0.11.0)

Code: `STStationSetup.cpp` (namespace `STSetup` and `ASTSubsystem::SetUpStation`, `SetUpAllStations`, `SetNaming`).
The player asked for it on 2026-11-09: build a station, connect it, and have SmartTrains set the platforms and name
it from the factory, its map area and its rate. Only on request (station menu button, `/st setup`, the migration
window's Station names switch); never automatic.

- **Platforms** (`ProposeStation`): role from what is attached (`FSTPlatformAccess::CountConnections`): only inputs:
  Supply; only outputs: Demand; both: its load mode; nothing: Off. **Item: what the platform holds** (the item or
  fluid it holds most of that fits it); since 0.18.1 the trace never overrides it, and a note shows when its machines
  take or make something else. Only an empty platform gets its item from `STTrace::Trace`, the largest traced flow
  first; platforms of one role reaching the same machines share the items out (`STMigration::ShareOutItems`, moved
  out of the migration's private helpers). Empty and no machine reached: the fluid in its pipes. The proposal is a `STMigration::FStationProposal`, so the migration preview and the
  set-up share one shape. Applied with `SetPlatformConfig` (which also sets the load mode); platforms already set the
  same are left alone, so nothing re-plans for them.
  - **0.16.0, kept platforms:** a platform that already has a role (`FSTPlatformConfig`) is proposed as it is
    (`FPlatformProposal::bKept`, confidence "set up", the machines its trace reaches now for grouping) and
    `ApplyProposal` skips it.
    Only the platform menu's Autodetect redoes its own platform (`ProposeStation`'s `Redo`).
  - **0.16.0, made here:** one upstream flood from the machines the station's unloading platforms reach; an item those
    machines use that the flood's machines and extractors make at least `LocalSupplyShare` (0.9) as fast is left out
    of the unloading platforms' choices (a rocket fuel plant that makes its own Fuel, a factory with its own miner).
  - **0.16.0, share-out by rate:** `ShareOutItems` groups platforms of one role reaching the same machines, across
    stations (the migration proposes every station with `bShare` off, then shares out once over the preview). Each
    group's platforms go to items in proportion to car loads per minute (`SpreadRates` / car capacity; at least one
    each while there are enough; largest remainder), counting settled platforms (one item, what they hold, kept). The
    rest, in station and platform order, take the item furthest below its share, then one already at that station,
    then the faster item. Test: `SmartTrains.Setup.ShareOutByRate`.
  - **0.25.0, lanes (elimination by machine input):** the trace records which machine connection it reaches
    (`FResult::MachineInputs`, "<machine path>|<connection>", before the visited check so a second input of a machine
    counts too), and set-up records each platform's belt or pipe rate on the factory side (`BeltRate`). Kept platforms
    with a role are traced as well, so a single Autodetect knows its neighbours. Within a group in which every
    platform was traced, platforms reaching a connection in common form a lane. With two lanes or more: a lane with
    one settled item gives it to its free platforms; the open lanes, by belt rate, take the remaining items by use per
    minute (most used to most belts) when there are as many items left as open lanes (or one item for all). Platforms
    left free go on to the car-load share-out. Why: on the IB save Dune Desert Computer In 1 feeds its assemblers
    through two balancers, three platforms into input 1 (Circuit Board, 810/min) and one into input 2 (Crystal
    Oscillator, 270/min); every trace reached the same machines with both items, so the share-out alternated them and
    the player had to clear three platforms. Test: `SmartTrains.Setup.ShareOutLanes`.
  - **0.84.0, stations feeding one factory share out as one:** the share-out of a single station (Autodetect, `/st
    setup`) also counts other stations' set-up platforms of the same role whose belts or pipes go straight to the
    machines its traced unloading platforms reach (or come straight from those its traced loading platforms are fed
    by): where a flood from those machines stops before passing another machine (`FFlood::PlatformsByMachine`), each
    traced for its machines and machine inputs and kept as it is. Why: on the IB
    save Rocky Desert Plutonium Fuel Rod In 2 brings Nitric Acid to blenders that In 1 brings Sulfuric Acid to;
    Autodetect on In 1 saw only its own platforms and gave one of them Nitric Acid as well, where one station with all
    the platforms would have given it Sulfuric Acid by elimination. A station whose platforms are all set up (the
    rate scan) traces nothing and shares nothing out. Test: `SmartTrains.Setup.ShareOutTwoStations`.
- **Factory** (`AnalyzeFactory`), in flood fills (`STTrace::Flood`): one walk from a set of machines through belts,
  pipes, splitters, storage and machines, downstream or upstream, that visits each building once and stops at train
  platforms (noting the machine it last passed before each, `PlatformsByMachine`), up to 50,000 buildings and belts.
  The first version started a separate trace from every machine, so a manifold feeding hundreds of machines was
  walked hundreds of times: one station (RockPow- Sulfur SNK) took 15.6 s on the VM, now 35-160 ms, and naming all
  112 stations of the IB save takes about 3 s. A machine reached through the wrong side of a pipe (its input while
  walking upstream) is not marked visited, since another path may reach it the right way (marking it lost the
  refineries of every fluid factory in the first flood version). Machines are grouped by recipe and production boost (`STFactoryMath::FMachineGroup`: runs per minute
  from the machine's cycle time at its clock speed, products per run times its production boost (somersloops),
  ingredients per run, and the recipe's first product, `Main`). Extractors are a group of their resource at
  `GetExtractionPerMinute` (node purity, tier and clock included). The arithmetic (`RankProducts`, `Solve`) lives in
  `STFactoryMath`, apart from the game, so tests reach it.
  - **Product:** for a station that only loads, the item most of its platforms load. Otherwise, walking downstream
    from its unloading platforms: what the machines make and don't use themselves (end products) before the rest, a
    recipe's main product before a byproduct, then what goes on to a train platform, then the one made by the most
    machines, then by name (`RankProducts`). No machine makes it (power plants, storage): the item it unloads most.
    Why the main product (0.84.0): on the IB save 24 blenders make non-fissile uranium and water, and 24 assemblers
    make plutonium fuel rods; nothing uses the water either, so the two tied and the order of the machines decided.
    Rocky Desert Plutonium Fuel Rod In 2, whose platforms reach the blenders first, got water, so the aluminum casing
    it brings (for the particle accelerators, not upstream of the water) had no rate. Test:
    `SmartTrains.Setup.FactoryProduct`.
  - **The factory for the rate** is the upstream walk from the machines making the product and the other end products
    that are a main product (for a station that only loads, the machines its platforms reach), through their inputs
    to train platforms and extractors. A first version walked every machine both ways, which merged whole refinery
    complexes joined by shared belts into one 600-machine "factory" (IB save, 2026-11-10).
  - **Every end product counts** (0.84.0): the rate search runs for the product, then for each other end product that
    is a main product, best first, each on top of the machine runs and train items the ones before it took. What
    trains bring at those rates is each item's use, so an input that only feeds a second end product (the coal of a
    steel line beside a plate line) has a rate; before, only the product's inputs had one and the rest showed "rate
    not known". Byproducts are not targets: they come with the runs of the main products, and making them on purpose
    would count inputs no one needs. The product's own rate and limit stay the station's. Test:
    `SmartTrains.Setup.FactoryTwoProducts`.
  - **Rate:** the most of a target per minute, found by bisection: a target rate is shared out over the machine
    groups making each item in proportion to the capacity they have left, recursively through the ingredients (depth
    12), taking byproducts made earlier in the same step first (canister and water loops) and then what trains
    bring. A share proportional to full capacity made the weakest recipe of a loop bind early (plastic and rubber
    factories at a third of their rate on the IB save). What trains bring is each unloading platform's belts or pipes out of it (belt speed x 60 / item
    spacing, pipe flow limit x 60), for the items it is set to, and for belts no more than they carry on to the
    machines that use the item (0.24.0, `STTrace::BeltCapacity`): a maximum flow downstream from all platforms bringing
    the item, each run of belts and lifts one link as fast as its slowest belt, splitters, mergers, storage and
    balancers joining links, the machines using the item as sinks (`FSTMinCostFlow::SolveMaxFlow`, breadth-first
    augmenting paths; the min-cost solver's Bellman-Ford is too slow on belt networks). The minimum cut names the
    limit ("2 belts at 780/min on the way from ..."). Without it, platforms with four belts out merged onto two Mk5
    belts into a manifold counted as four (IB: Dune Desert Circuit Board Out 1 named 945 where 874 can run). Splitter
    filters aren't followed, so it is an upper bound; pipes keep the platform's own limit (pipe networks have no
    direction to follow). The target fails when a machine group would run over
    its capacity or a train-fed item over its belts. The first failing one is the limit named in the readout.
    Ingredients nothing in the factory makes and no train brings are assumed to arrive (noted). A station that only
    loads is also capped by the belts or pipes into its platforms. Unloading into machines that make nothing: power plants
    (`AFGBuildableGeneratorFuel`, read like a machine group in `SetupAddMachine`) use what they burn at their most, 60 x
    their power at their clock speed over the fuel's energy (per litre for fluids), plus their supplemental water,
    within the station's own belts or pipes (0.55.0; before, the belts or pipes alone, so power plants were named for a
    full belt and their services had no rate). A station that reaches a machine without a recipe has no rate until one
    is set: before 0.55.0 a new factory whose 18 assemblers had no recipe yet was named for its four input belts
    (2,400/min). Storage, sinks and belts take what the station's own belts or pipes bring out of its platforms, so
    that is its rate (0.55.9; 0.55.0 to 0.55.8 gave these no rate as well, so a station unloading into storage got no
    trains: GitHub issue 2). Loading what no reached machine makes, it is unknown and the name has no rate.
  - **Scan depth** (`ScanDepth` setting, 50,000 buildings and belt segments, 1,000 to 500,000): the limit of every
    flood fill, platform trace and belt capacity walk in set-up (`SetupScanDepth`); a walk cut short says so in the
    set-up notes.
- **Which item names a station:** what it loads (only loading); the one item it unloads, with
  `FFactory::InputRate`, how much of it the factory uses at its most rate (its share of all trains bringing that
  item, within its own belts), what its power plants burn when nothing is made, its own belts' or pipes' throughput into storage or sinks; no rate while a machine it reaches has no recipe; several unloaded
  items: the
  factory's product and rate. A loading station's rate is its share of the factory: its belts or pipes into its
  platforms against all loading platforms for the product that the factory's machines feed (`DownPlatforms`), so
  two stations loading from one factory don't both claim all of it.
- **Set-up bar layout**: the bar sits in the name plate's box, which takes its width from its widest child, so its two
  buttons ask for at most 120 px each (`USTButton::SetFitToSlot`, a size box's max desired width) and share whatever
  the menu gives them; their text stays on one line and ends in "..." (full text in the tooltip). A long "Rename to:
  ..." (now "Click again: rename to ...", the same two clicks Autodetect all asks for) widened the menu past its frame (0.23.0). The bar shows no message line (it covered the menu below): the
  Autodetect button shows "Done: N platforms changed" or the error for 8 s; the SmartTrains section further down
  shows the full message.
- **Autodetect all platforms** (station menu, `USTStationSetupBar`, `Server_AutodetectStation`,
  `ASTSubsystem::AutodetectStation`): `ProposeStation` with `bRedoAll` (every cargo platform proposed afresh, as a
  platform's own Autodetect does for one), then `ApplyProposal` without renaming. The first click arms the button.
- **Name** (`NameStation`): `FSTNamingConfig` (saved per world): `Format` with `{area}`, `{product}`, `{for}`,
  `{role}`, `{n}`, `{rate}`; `{for}` (`WithFor`, 0.66.0): what the factory makes from the one item a station only
  unloads ("Rocky Desert Nitric Acid Silica In 1"), empty otherwise or when it makes nothing; a saved format equal to
  the old default `{area} {product} {role} {n} ({rate})` becomes the new default on load. `{role}` from `SupplyWord` (only loads), `FactoryWord` (unloads several items: a factory's inputs),
  `ConsumerWord` (unloads one item), `MixedWord` (both). `{rate}`: the one item's use for a station unloading one
  item, none for one unloading several (the factory's output isn't what it takes in; 0.22.1), else the product's
  rate. Empty values drop out with their brackets (`FormatName`).
  - **Area:** `AFGWorldSettings::GetMinimapCaptureActor()->GetMapAreaTexture()->GetMapAreaForWorldLocation()`, the
    game's fog-of-war areas, named by `UFGMapArea::GetUserSetAreaDisplayName` or `GetAreaDisplayName`; else a
    `AFGVolumeMapArea` that contains the station (`mMapArea` by reflection). The name note says which one was used.
    The texture learns the map's scale and offset when its capture actor starts; if the first lookup finds nothing,
    `InitMapAreaTexture` is called once and the lookup tried again (dedicated servers, `SETUP map areas` log line).
  - **Number** (`PickNumber`): the number the station's name already has, if no other station has it; else the
    smallest from 1 that no other station's name has for the same area, product, {for} and role, with any rate
    (`MatchesName`). Setting up again keeps names stable while only the rate changes.
- **Preview and apply:** the set-up bar under the station name (first tab of the station menu) has Rename station
  (`Server_SetUpStation` mode 0 previews the name, 1 renames). The lines come back in `FSTStationView::SetupLines`;
  `SetupReady` (1 while a name preview from the last 2 min can be applied) turns the button into its confirm step.
  Platforms are set one at a time (0.15.1: the station-wide Autodetect button is gone; `/st setup` and the migration
  still set every platform). The platform panel's Autodetect (`Server_AutodetectPlatform`) proposes the whole
  station (items are shared out between platforms serving the same machines) and applies only that platform, at once.
  Applying is an Edit change (admin-gated with Only admins change SmartTrains).
- **Staged naming:** naming every station in one frame froze the IB server for about 18 s per migration preview
  (2026-11-10; the player clicked Preview three times and every other request, platform menus included, waited 55 s).
  The migration preview now leaves `NewName` empty and `STMigration::StepNaming` names a few stations per call;
  `/st setup all` does the same (`StepSetupAll`). Both run from one timer (`mSetupTimer`, every 0.05 s, about 15 ms,
  at least one station; `bMaxOncePerFrame`, so a slow step doesn't make the timer catch up within the same frame).
  When the preview's names are done the window that asked for it
  gets a fresh view (`USTRemoteCallObject::PushMigrationView`); an apply with Station names on finishes them first.
- **Migration:** the preview names every station (`FStationProposal::NewName`, `NameNote`; a `name` row in the CSV,
  a note under each station in the window). With Station names on, apply renames the ticked stations and the undo
  record keeps the old names (`FSTMigrationUndo::RenamedStations`, `OldNames`).
- **Machines kept:** whatever sets a platform from its trace (Autodetect, station set-up, the migration) keeps the
  machines that trace reached in `FSTPlatformConfig::Machines` (saved), through `SetPlatformMachines`. Since 0.84.0
  the rate scan (`StepRateScan`) keeps them current from the traces it makes anyway (`ProposeStation` traces every
  platform that has a role): a factory rebuilt since set-up, and a platform set by hand, which nothing traced before,
  have their machines within one round of the scan. Before, a rebuilt factory kept the machines of set-up time (gone,
  so its factory scan reached nothing) until Autodetect ran again, and a platform set by hand had none (its factory's
  use unknown, counted as using everything). The one-time trace of saves from before 0.14.0 (`StepMachineFill`,
  `bMachinesFilled`) is gone with it.
- **Console:** `SmartTrains.Setup [apply] [keepname]` (an `FAutoConsoleCommandWithWorldAndArgs`) runs the
  all-stations set-up from a dedicated server's console, for headless tests.

### Truck routes (0.92.13)

A truck route is an edge of the factory graph like a belt, without a limit: a belt into a truck station that the
trucks carry on to another station with a belt out counts as that one belt, as if the trucks weren't there.

- **Which stations a route links:** every truck's route (`AFGWheeledVehicleIdentifier::GetVehicleRoute`, path-node
  GUIDs) lists the docking path node of each station it stops at (`AFGBuildableDockingStation::GetDockingPathNode`).
  Stations on one truck's route are linked. `FTruckRoutes` in `STTrace.cpp` reads this once per walk, on first use.
- **The hop:** a walk that reaches a truck station goes on at the linked stations: upstream at those that load
  (through their item inputs), downstream at those that unload (through their outputs). All three walks do this:
  the platform trace (`Trace`), the factory flood (`Flood`), and the belt limit (`BeltCapacity`, an unlimited link).
- **Fuel inputs aren't items:** a truck station's fuel inputs (`mFuelConnections`, read through `FSTPlatformAccess`)
  are never walked through. Before, an upstream walk went into them and stopped at whatever fed the fuel (Truck
  Stations Plus' Truck Charger), so a station fed by trucks had no rate. A fuel input reached downstream is a use
  ("truck fuel").
- **Why it matters:** a supplier whose rate isn't known counts as having enough, so every consumer that reached it
  took all of its item from there and nearer suppliers with a known rate got nothing (IB, 2026-12-18: Lake Forest
  Sulfur Out 1, fed by trucks, took all Sulfur; Crater Lakes Sulfur Out 1 had no train).

## Fit model

The game docks as follows (`AFGBuildableRailroadStation::DockVehiclesToPlatforms`, disassembled):

1. It collects the vehicles behind the docking locomotive, starting with the one on its back coupler and continuing
   away from it. For each next vehicle it takes the back coupler when that vehicle faces the same way as the
   locomotive, else the front (`mIsOrientationReversed` at `+0x668`, couplers front `+0x658`, back `+0x660`). The
   locomotive itself is not in the list.
2. It walks the platforms from the station's output connection (`mConnectedTo` at `+0x270`, owner at `+0xa8`,
   `GetConnectionInOppositeDirection`) while there are fewer platforms than vehicles.
3. Platform *i* gets `NotifyTrainDocked(vehicle i)`.

The docking locomotive is the train's MU master (`AFGTrain::Dock` passes `+0x490` to `StartDocking`).

`STLayout::GetVehiclesBehind` and `GetPlatforms` repeat this, so the predicted dock map is exact for a train whose
master is known. A push-pull train may arrive either way round (see Dock maps for which is predicted). Every real dock is read
back from the platforms' `GetDockedActor` and stored per (train, station). A stored map is used while the train still has those vehicles. A dock that differs from the expectation
logs `DOCK MAP MISMATCH`.

## Clock

`Now()` is the world's time plus `mClockBase`. The world's time starts at 0 each session. `mClockAtSave` (saved)
holds `Now()` at the last save, and `PostLoadGame` sets the base so the clock carries on from it. Every saved
timestamp (departures, job starts) stays meaningful after a load. A save from before the clock
existed continues from the latest time its trains hold.

## Travel times

`FSTTravel` works in rounds (0.91.0). A round copies the track network reachable from the stations' ends into plain
data on the game thread (`MakeGraph`: per connection its signal rule and its edges, about one search's cost), searches
from every station on a worker thread (`SearchAll`), and the next `Step` puts the rows in place of the old ones
(`TakeRound`). A new round starts once a minute, or when the stations change. Until 0.90.x the game thread searched one
source station per 0.5 s: 28.6 ms on average on the IB server (5,191 searches in 45 minutes, worst 187 ms), about
55 ms of every second, most of the server's timer time. Each search is Dijkstra over track exits: a node is "about to
leave a track through this connection". From connection C, the next nodes are `C->GetConnections()[i]->GetOpposite()`
at the cost of that track's length.

- A station departs through its track's far end. A station is reached when a search enters its track through the
  platform end, which is `GetStationOutputConnection()->GetRailroadConnectionReference()` or the station track's end
  nearest it.
- A second search starts from the platform end, for push-pull trains that back out. Those routes get 30 s added.
- Backing out (0.34.3): only push-pull trains may start a route by backing out of a station. `GetDistance` used to fall
  back to backing-out routes for every train when no forward route existed, so stations a one-locomotive train can't
  reach got a travel time.
- One-way signals (0.34.1): a connection with a trailing signal and no facing signal is not driven through (the game's
  one-way rule), so routes hold on signalled networks without Auto Trains. Before, the search ignored signals.

Time = distance ÷ **Speed estimate** + 20 s. It is replaced by the learned trip time once a train has driven that
pair: the first sample, then a 0.3-weight moving average. Stays per station are learned the same way. A pair the search
finds no way between for that kind of train (`GetDistance` -2) is unreachable before any learned time is looked at
(0.34.6): learned times are shared by all trains and once kept a push-pull Water train trying for the bay beside its own
on the IB server, 40 refusals a day.

**Push-pull arrivals.** A train with a locomotive at each end can also enter a station from its far end, station
building first, and dock with its rear locomotive. Each search therefore records arrivals through both ends
(`FRow::ForwardBack`, `ReverseBack`). `EstimateTravelSeconds(..., bPushPull)` uses the far-end arrivals only for such
trains (`IsPushPull`: more than one locomotive that can dock), so a single-locomotive train is never planned onto a
route it can't drive. A shuttle between two dead-end stations is the usual case.

## Server cost (0.91.0)

`STPerf` times every timer callback and hook on the game thread (`ST_PERF_SCOPE`): MonitorTrains, DockLocks,
NewTrains, Travel, Services, FirstScan, KeepUnlocked, StationSetup, SignalHook, TransferHook, DockHook. Once a minute a
`PERF` line gives, per slot, the milliseconds per second, the calls and the slowest call, and the total.

## Logging (0.91.0)

`ST_LOG(Verbosity, ...)` (SmartTrains.h) replaces `UE_LOG` for SmartTrains' category. A line whose level is off isn't
formatted. Every line goes to `Saved/Logs/SmartTrains/SmartTrains.log` in FactoryGame.log's format
(`[time][frame]LogSmartTrains: ...`), queued and written by a worker thread (`STLog.cpp`), rolled at 64 MB
(SmartTrains.log, .1, .2, .3). A line equal to the one before within 5 s is counted and summed up when another
comes. Display, Warning and Error lines also go to FactoryGame.log, on one line each; start-up lines (module, subsystem
ready, loaded, Detailed log) are Display. The 2026-12-11 IB log was 1.1 GB in 50 minutes with Detailed log on.

## Freight Car Control

Optional and reached by reflection. The class `FCCRuleSubsystem` is found by name, and
`ExternalSetStops(TimeTable, Stops, SkipStops, SkipVehicles, Owner)` is called through `ProcessEvent`. A non-empty
Owner locks the train's car rules in FCC's menus. An empty one releases them and puts the player's earlier rules
back. If the call fails, the timetable is written directly.

## Auto Trains

Optional, by reflection (`STAt` in `STBridges.*`, Auto Trains' `Docs/API.md`). The actor of class
`ATTrafficSubsystem`, through the subsystem actor manager.

| Call | Used for |
|---|---|
| `ExternalTimeTableChanged` | After every real timetable write (`WriteJob`). |
| `ExternalEstimateTravelSeconds` | `EstimateTravelSeconds` for a pair no train has driven yet: Auto Trains' time replaces SmartTrains' estimate (cached 10 minutes, a few per service check). Never a "no way" from SmartTrains' search, which is checked first. |

## DynamicTimeTable

Read only, by reflection: `DynamicTimeTableSubsystem::GetStationGroups`. The returned array of group structs is
walked generically: a name-like field, plus an array of members. Each member is either a station object, or a struct
holding a station object or name and a slot count. The migration log line names the struct it read. A managed
train's timetable that DTT (or anyone) changes is noticed within 0.25 s, logged as `EXTERNAL TIMETABLE CHANGE`, and
the job is written back.

## UI

The subsystem exists on the server only, so every menu (the host's too) talks to it through
`USTRemoteCallObject`:

- A panel asks for its readout once a second while it is shown (`Server_Request*`). The server answers with a view
  struct (`Client_Platform`, `Client_Train`, `Client_Station`, `Client_Migration`).
- An edit is sent at once with the next edit number of that player (`NextEdit`). The server applies it, logs the
  player's name as the cause, and echoes the number in its views. Views made before the player's latest edit are
  dropped, so a readout already on its way can't undo a click. The platform panel also keeps its own copy of the
  settings until a view includes its edit.
- Refusals come back as `Client_Message` and show under the panel for 8 s.
- **Lists keep their rows** (`USTPanel::SyncRows`): a list makes rows when it grows, removes them from its end when it
  shrinks, and gives the rows it has their new values; a row's parts that come and go (a problem line, a detail) are
  hidden, not removed. A wrapped text learns its width when it is first drawn, so a new one is laid out on one line
  for a frame. Until 0.87.0 the lists were made again whenever a value changed, so the station menu jumped every
  second (its due trains' "in 3 s") and the monitor whenever a train's state changed. The monitor makes a tab's frame
  (notes, headings, sort bar, column headings, lists) when the tab is first shown (`BuildTab`) and fills it in place.
- The engine refuses any network message over 64 KiB, which only matters with a remote server: a listen server's
  host calls its own `Client_*` functions directly.
  - Migration answers go in parts (`SendMigration`): `Client_MigrationStart` carries the view without its rows and
    their count, then `Client_MigrationRows` sends batches of about 24 KiB. The client shows the view once every row
    has arrived. A preview of 101 stations and 39 trains came to 104 KB, so on a dedicated server Preview did nothing.
  - The monitor view goes without the rows' details (`bHasDetails` says a row has some), in reliable parts
    (`SendMonitor`): `Client_MonitorStart` carries the tiles, summary and row counts, then `Client_MonitorRows` sends
    each list in batches of about 6 KiB (estimated), placed by index. The client shows the view once every row has
    arrived. Only one view is on its way at a time: each request also carries the serial of the last view the client
    received in full (`GetMonitorReceivedSerial`), and the server sends nothing while a later one is still arriving.
    So the monitor updates as fast as the connection allows, and reliable parts can't pile up.
    - Until 0.63.1 the view went in one message trimmed to 48 KiB: on the IB server a remote player's monitor lost 57
      rows, and the window's once-a-second request sent that much reliably every second.
    - 0.63.1 to 0.64.1 sent the parts unreliably and dropped a view still arriving when a newer one came. On the IB
      server (120 KB/s per player, about 70 trains) a view of 198 rows took 13 parts. A busy connection drops
      unreliable messages, one lost part lost the whole view, and the view changes every second, so the client never
      had a whole one and the window stayed on "Asking the server..." (2026-12-06).
  - Each request carries the hash of the view the client has (`GetMonitorHash`, 0 for none); the server sends nothing
    while it matches, so an unchanged view isn't sent again. A row's details come on request
    (`Server_RequestMonitorDetails`, keyed by `MonitorKey`, with the hash of the details held) while its More toggle is
    open, cut to one part's size.

### Admin-gated controls

`STAccess::MayChange` is checked on the server before every change, in the `Server_*` edit handlers and the chat
command:
- **`EChange::Network`** is always admin only: server settings (`/st set`), migration apply and undo, test copies and
  backups.
- **`EChange::Edit`** is admin only while `AdminsOnly` is on: platform, station and train settings, pastes and test
  jobs.

`STAccess::IsAdmin` (the same rule as Auto Trains' `/at`) counts as admins:
- the host (the server's local controller);
- a player whose `AFGPlayerState::IsServerAdmin()` is set;
- on a dedicated server, a player whose controller's `GetDSPrivilegeLevel()` is `Administrator` (or `InitialAdmin`).
  The game sets it on the server from the player's join token, so a client can't fake it;
- no controller (the server console).

A refused edit handler sends the current view back, so the menu shows the unchanged state again.

Settings are SML configuration. A dedicated server reads its own `Configs/SmartTrains.cfg`, and a client's Mods menu
never reaches it. `USTConfig::Write` sets the property in the server's registered configuration, marks it dirty and
flushes SML's pending saves. `ReadSettings` picks it up within a second.

Panels are C++ `UUserWidget`s (`USTPanel` and subclasses) built from the game's own widgets, as in Freight Car
Control: `Widget_StandardButton` (`USTButton`), `Widget_InputBox` (`USTTextInput`), `BPW_TrainMenuLabel` headings,
and `Widget_Window_ContentBackground_DarkMode` as a background. Texts copy the font of a neighbouring vanilla text.
Each control falls back to a plain UMG one, with a warning, if the game's widget is missing. They are added with SML
widget blueprint hooks at `POST_INITIALIZATION`, and not on dedicated servers:

| Vanilla widget | Panel | SmartTrains panel |
|---|---|---|
| `Widget_Train_DockingStation` (freight platform) | `CanvasPanel_149` at x 448 | `USTPlatformLauncher`, beside the window; opens `USTPlatformWindow` |
| `BPW_Train_DockingStation_Fluid` | `CanvasPanel_0` at x 765 | `USTPlatformLauncher` |
| `Widget_Locomotive_Menu` | `VerticalBox_1` (Timetable column), slot 3: under the stop list | `USTTrainPanel` |
| `Widget_TrainStationNew` | `VerticalBox_0` (first tab, under the name plate) | `USTStationSetupBar` (set-up buttons) |

The station panel has its own tab in the station menu, after Train Station and Timetable (`STStationTab`). There is no
hook for it: the set-up bar adds it when the menu is shown. The menu's window (`mTrainStationWindow`, a
`Widget_Window_DarkMode`) lists its tabs in `mTabs` (an array of `FImageAndText`: texture and text), and its
`Widget_TabsContainer` makes one `Widget_SlidingTabs_Button` per entry (`InitTabs`). Button N shows page N of the
menu's `Widget_SlidingTabs`, whose `mContent` slot holds `HorizontalBox_0` with one page per tab (`Overlay_1` Train
Station, `CanvasPanel_127` Timetable). The set-up bar adds a canvas panel as the last page, built like the Timetable
page: one overlay (the game's dark content background and a scroll box with the panel) anchored over the page's
height and 900 wide, so the page asks for its width only and the window keeps the Train Station page's height. It
appends a "SmartTrains" entry with the first tab's icon to `mTabs`, narrows the tabs container's `mButtonSize` so
three buttons take the width two had (the buttons are a fixed width each and the window is only as wide as its page,
so a third was cut off), calls `InitTabs`, binds the tabs' `OnActiveTabChanged`, and after 0.3 s has the tabs work
the page offsets (`mIndexOffset`, page index to position) out again as they do themselves: `ShowAllIndexes`, a layout
prepass, `SetupIndexOffset`, `HideNonActiveIndexes` (measured while hidden, a page counts as 0 wide). The log states
each page's width and position once per menu.

The drawn row of pages can differ from UMG's: moving a child in UMG (`InsertChildAt`, `ShiftChild`, engine
`PanelWidget.cpp`) reorders UMG's list only, while adding and removing a child reach Slate. After the page is added,
the tabs switch to the open page (after `InitTabs` returns), and by then the drawn row held [SmartTrains, Train
Station] with no Timetable, while UMG listed [Train Station, Timetable, SmartTrains]. The window at position 0 showed
the hidden SmartTrains page, so every tab was empty and the Timetable page measured 0 wide (0.53.3 to 0.55.6).
`STStationTab::SyncRow` compares the drawn row with UMG's list on every tab change and before the offsets, and
rebuilds it in UMG's order when they differ (`ClearChildren`, then each slot's `BuildSlot`), logging which pages it
held. Before the cause was found, 0.55.2 to 0.55.6 tried a taller-window cause, offsets from the pages' shown widths
and opaque pages; those were taken out again in 0.55.8 (the narrower buttons and the canvas page stay). If the menu
isn't laid out as described, the panel goes under the set-up bar, and the log has the menu's widget tree (`UI tree`
lines). Layout read with `TSDumpWidgets` on 2026-11-25.

Panel names and positions come from the starter project's widget assets, dumped with Telescreen's `TSDumpWidgets`
commandlet. It now also lists named-slot content, canvas slot layout and size box overrides
(`Tools/Spikes/SmartTrainsUI` holds the output). The platform panel sits right of the vanilla layout in an
auto-sized canvas slot, so the canvas, and with it the window, grows wider. The panel logs its geometry half a
second after it opens, to check that.

- **Platform window** (`USTPlatformWindow`, the `USTPlatformPanel` content in a window on the viewport). The launcher beside the platform menu shows the role, items and one readout line, and opens it. The window keeps the input mode as the platform menu set it, so the menu behind it works; Close, Escape, or closing the platform menu close it. Its panel reads the platform and the font from the menu (`USTPanel::SetMenu`).
- **Platform panel.** One role button (Off / Supply / Demand / Sink; click steps forward, right click back) and the
  item list with a readout line per item (stock, and the traced most rate in car loads per minute with what the services
  take). Sinks have no item list. The item picker lists the items on the platform first, then every item that
  available recipes make plus raw resources, of the platform's form. Copy / Paste use the player's SmartTrains
  clipboard (below), and under them "Copy to the station's other platforms" gives every platform of its kind in the
  station these settings once; all three carry role and items. Under the two numbers (most rate, services) come the
  train docked there and the next one due, then `FSTPlatformView::Links`, one card each: for Supply every consumer
  service taking one of its items from its station (`FindServicesTaking`: trains, depot trains, what that service takes
  from the station, the consumer's most use, travel time); for Demand every supplier of its items to its station's
  service (travel time, what the service takes of what it makes). The take is per station and item
  (`FSTServiceSource::Taken`), so two supply platforms of one item at a station show the same.
- **Trains due** (`FindArrivals`, `SecondsToLeg`). Every managed train whose job loads or unloads at the station (at
  the platform, for a platform view) counts once, at its next visit there: a service's legs wrap round, other jobs end
  with their last leg. The time is what is left of its current stay (or its way to its current stop and that whole
  stay), then each further leg's travel (`EstimateTravelSeconds`) and stay (`EstimateStaySeconds`). A service's consumer
  on the way, the current stop included, ends the estimate: the train may wait there for its suppliers' stock
  ("Leaving the anchor"), so it shows "after its stop at" the consumer instead of a time that would be wrong. Depot
  and held trains have no time either. Sorted docked, then soonest, then untimed by stops away. One set of texts and
  cards serves every menu (`USTPanel::DescribeWhen`, `DescribeNextTrains`, `FillArrivalCards`, `FillLinkCards`):
  the launcher and the settings window show the docked and next train as lines, the station tab up to six cards.
- **Clipboard** (`STClipboardHooks.cpp`). Each player has two slots on the server, freight and fluid
  (`USTRemoteCallObject::mFreightClipboard` / `mFluidClipboard`), as the game keeps one clipboard entry per building
  kind. The panel's Copy / Paste and the game's copy/paste-settings both use them: SML hooks after
  `AFGPlayerState::CopyFactoryClipboard` / `PasteFactoryClipboard` send `Server_CopyPlatformSettings` /
  `Server_PastePlatformSettings` when the object is a cargo platform and the player is local. Copying a platform
  without a role copies "Off", so pasting it removes the target's role, as the game's paste makes the target like
  the source. Through the game's key the load/unload setting is then left as the game pasted it.
- **Train panel.** In the Timetable column, inserted at slot 3 (`ParentSlotIndex`), under the stop list and above the
  cancel docking, edit and self-driving buttons. It has the managed switch, Hold / Resume, one status line (its service,
  or why it has none), its pattern and its service's stops, in a scroll box at most 230 px tall. (0.3.0 had it in the
  info column, where it covered the power and speed stats and ran off the bottom.) "Keep vanilla" is only in chat and
  the migration tool. While the train is managed, the vanilla "Edit timetable" button is disabled on every refresh, and
  enabled again when the menu closes.
- **Station panel.** The hub for the station's services (0.82.0): what it loads and unloads, its platform tiles, then
  **Services**: its own service's card (it unloads there: trains ring, rate, round trip, share, priority row, cars and
  route) and a card per service loading there (`FSTServiceView` from `MakeServiceView`: consumers, items and take here,
  trains of target, round trip, priority, cars, route in the order of its round, problem). Then trains due, its own
  service's suppliers and what it offers. Services belong to stations, so the platform menus show only their own flows
  (Supply: who takes from it and how much; Demand: its suppliers) and point to the station menu for the services.
- **Migration window** (`USTMigrationWindow`). Not part of any vanilla menu: `/st migrate` without a step sends
  `Client_OpenMigrationWindow` to the player, which adds the window to the viewport 0.2 s later (after the chat has
  closed and given the input back) and takes the input in UI-only mode. Close or Escape removes it and gives the
  input back to the game. A dimmed full-screen layer behind it catches clicks, so it keeps the keyboard focus. It
  runs the same steps as `/st migrate`. Its rows are the preview's stations and trains, ticked as proposed. Apply
  sends the ticked numbers. Without a test copy or backup this session, Apply takes a second click (the chat
  command's `confirm`).
  - A toolbar (Preview, Undo, and with beta tools Test copy and Backup) above three tabs (Stations, Trains, Result)
    and an apply bar (0.72.0). The Stations tab is a table with headings: tick, station (click to open its platforms),
    New name while Station names is on (`FSTMigrationRow::NewName`; "stays" when the name doesn't change, "..." while
    names are still worked out), platforms and status.
  - **Apply bar:** three switches say what Apply changes: Platform roles, Station names and Managed trains, any mix. The
    window turns them into the chat command's words: platforms and names `rename`, names alone `namesonly` (the
    proposals' platforms are left out, as the station menu's Rename does), trains only by sending no stations. A line
    says what Apply would do with the ticks as they are ("sets 12 platforms, renames 3 stations, manages 1 train") and
    the button carries the counts. Until 0.72.0 a toolbar button cycled through platforms only, platforms and names,
    names only; players took it for a second Apply.
  - **No change:** a station whose platforms are all set up already (`FSTMigrationRow::PlatformChanges`, from the
    proposals' `bKept`) and whose name stays (or names aren't applied) shows "No change", has no tick, and isn't sent.
    So a preview on a set-up save shows only what is new.
  - **Filters:** a search field (station, new name, users, items; every word must match) that stays while the chips
    beside it are rebuilt, so typing keeps its focus; Show (Changes something, the default; To check; No change; All),
    Role (a station with a Supply or Demand platform) and Ticks. Tick shown and Untick shown act on the rows shown that
    would change. A station "to check" would change and has a flag, or a platform with a conflict, no item, or low or
    unclear confidence.
  - The view carries each station's platforms (`FSTMigrationPlatformRow`: number, role, items, confidence, note,
    conflict), so the window shows item icons.
  - Ticks, opened stations, the tab and the filters live in the window. A fresh preview resets the ticks to the
    proposals and opens the Stations tab.

### Style (UI/STStyle.h)

One look for every panel: `STStyle` colours (FICSIT orange on dark panels; references, never copies, so other files'
statics can't read them before they are set), rounded brushes, and the game's font copied from the menu a panel sits
in (`USTPanel::GetFont`; a text made with `MakeTinted` keeps its own colour and weight when the font arrives). Drawn
widgets: `USTLogo` (the hexagon mark), `USTBar` (a fill bar easing to its value over 0.35 s, glowing with `SetPulse`),
`USTRing` (the same as a ring). Controls: `USTSegment` (one of a row of choices), `USTIconTile` (an item as its icon,
its name in the tooltip). Panels fade and rise in over 0.22 s (`USTPanel::NativeTick`). Views carry structured data
for them (`FSTCarView`, `FSTStopView`, `FSTPlatformChip`, `FSTSourceView`, and the pattern and train counts of
`FSTMonitorRow`); the text lines are left for `/st status` and the log.

The locomotive menu (and the ride HUD) shows a tile per vehicle in train order (`FSTCarView`, since 0.87.0): a
locomotive, or a car numbered from the front as the log names it ("Car 2"), with the item it carries on its service
(else what it holds), how full it is, and its stops by their numbers in the service list ("Loads at 1 · unloads at 3").
A car its service doesn't use reads "Not used". Before, only cars with an item showed, so the tiles didn't line up
with the train.

### Ride HUD

`USTRideHud` (a `USTTrainDisplay`, like the locomotive panel): a core ticker every 0.5 s (`USTRideHud::Install`, from
`STUIHooks::Register`) finds the train the local player sits in (the possessed `AFGLocomotive`, or the character's
driven vehicle) and shows the card 170 units down at the top right, under Auto Trains' strip; hidden while the train
isn't managed. It copies the font from a hidden vanilla label and never takes input.

## Depot signals

`ASTBuildableDepotSignal` (STDepotSignal.h, back in 0.52.0): a block signal that also marks the passing siding behind
it as a parking spot (`STDepots::Check`); dead-end sidings aren't used. Spare trains wait there:

- **Use** (`UpdateUse`, every service check): the share of a consumer's traced machines (its Demand platforms'
  `Machines`) that want input: not on standby, powered (manufacturers), output not backed up (`BackedUpOutputs`).
  Averaged with a 300 s time constant, kept across service models (`mUse`). Without traced machines it counts as 1.
- **Wanted** = its trains times its use, rounded up, at least one. Use is averaged over **Average a factory's use and
  output over** (`UseAverageMinutes`, 5), as a supplier's share now is (Supply now).
- **Spare trains park full** (`ParkIfSpare`, after its loads, before its first delivery): with more trains running
  than Wanted, a full train (`IsServiceFull`: every loaded car at 98 % or more) goes to the nearest free fitting spot
  (`SendToDepotSignal`): far end first, the way in clear. One not yet full goes round its loads again, skipping its
  deliveries, while a free spot fits it (`SendToDepotSignal` with `bCheckOnly`), unless it just left them (a train its
  supplier anchor sent on early delivers). A merged service keeps all its trains running (Wanted is all of them):
  parking one for one consumer's low use would starve the others, and the split moves spare trains elsewhere. It
  counts as spare (`bDepot`) from the moment it is picked. Back on its service, a train holding its service's cargo
  starts at the first stop that unloads it. A service's use is its consumers' highest. It keeps its
  service (`FSTTrainState::Loop`), marked `bDepot` (saved), so it still counts for its share; Auto Trains drives it
  (`STAt::DriveTo`), or without Auto Trains the game along a path with the signal held at stop. Arrived, its autopilot
  goes off (Parked).
- **Back** (`UpdateUse`): while a consumer runs fewer than Wanted, its depot trains with a clear way out
  (`IsBoxedInAtDepot`) go back to their service (`WakeFromDepot`), as does one whose consumer changed. A drive that ends
  elsewhere also puts the train back on its service, and that spot isn't offered to it for 10 minutes.

## Merging services

Since 0.86.0 a service may serve several consumers (`FormServices`, `STServiceMath::MergeParts`). Every consumer's
service (its seed) is a part; two parts merge when:

- they are on one rail network and together have at most 5 stations (`MergeStations`) and a round no longer than 30
  minutes or the longer part's (`MergeSeconds`; a leg with no known way rules the merge out);
- their cars go together (`CombineCars`): a car per platform position (counted from each consumer station), and where
  both have a car at one position, the same items, so one **shared car** loads them once and unloads at each consumer
  (the platform takes what it has room for, the rest rides on). That shares only when every consumer's platform fills
  up, so a shared car needs its slots fully supplied: a slot whose suppliers give under 90 % of what it takes
  (`SupplyShortShare`, `FMergeCar::bShort`) keeps the two apart (0.92.5; before, the first consumer emptied the car each
  round and the next got nothing, GitHub issue #8). Cars at one position with other items keep them apart;
- the trains they take apart, less the trains they take together (`TrainsFor`: none for no need, else the need, at
  least one), is at least 0.25 (`MergeSaving`), or above 0 when the last plan had them merged (`mMerged`), so a merge
  doesn't come and go with small changes;
- some managed train fits the merge (`FitsService`).

Merging is greedy, the biggest saving first, and goes on with the merges, so chains (A → B → C → A) form. Seeds with no
need (rate not known, idle) don't merge.

The case that started it: S1 unloads cars 1 and 3 and loads cars 2 and 4, S2 the reverse. Apart, each consumer's
service ran the same route with half its cars empty; merged, one route carries both ways with every car busy.

- **Merged service:** its consumers are all its seeds' (`Pulls`, sorted by name; named "A + B"), its slots and sources
  theirs. Its rate and flow are its busiest car's (a shared car's slots together), its run level its seeds' lowest.
- **Fit** (`FitsService`): the car beside each slot's platform (the first dock map at the slot's station); one car may
  serve several slots only when they take the same items. Without Freight Car Control no car skips a stop, and the game
  unloads an item unloaded at a stop from every car beside a Demand platform there: a car standing beside a Demand
  platform of a consumer that isn't its stop may carry none of the items unloaded there, or the train doesn't fit.
- **Job** (`MakeServiceJob`): see "A train's service". **Anchor and stand:** see "Leaving the anchor".
- **Depot signals:** a merged service keeps all its trains running (see "Depot signals").
- **Trains** keep their place: a train whose service merged or split up stays on the service its first consumer is in
  now (`AssignTrains`).
- **Log:** `MERGE A + B: one service over N stations (stands at X), round trip T min, takes N trains for M apart` when a
  merge forms, `MERGE A + B: no longer one service (...)` when it ends.

Before 0.86.0 each Supply platform had a push or pull setting (0.73.0; working since 0.83.0): Push gave the supplier its
own service, whose trains loaded there until full and took the items round its consumers. Merging consumers that share
a supplier now forms such a route where it saves trains, and it stands at that supplier when the supplier is its own
(see "Leaving the anchor"). So the setting is gone, with its platform menu row, the station tiles' label,
`/st platform push|pull`, `/st distribution push|pull` and `Server_SetPlatformDistribution`; a saved setting is
skipped on load.

## Monitor

`MakeMonitorView` builds the view from the service plan as last worked out: tiles (managed trains, on their service,
switching patterns, without a service, at depot signals, consumers, unserved consumers), health cards, fleet lines, and
four tables:
- **Items (Network tab, 0.72.0):** the whole rail network per item.
  - Made: what its suppliers' factories make (`FSTSupplier::Rate`; unknown rates add "+?").
  - Used: what consumers' machines use at their run level (slot item rates × `RunLevel`, so an idle relay uses
    nothing).
  - Used per made, balance, and how many of its consumers can't get all they use (what a supplier can give is its
    rate shared over what services take of it, as for `FSTService::Supply`).
  - Verdict: No supplier, Short (needs a look below 75 % made), Rate not known (a supplier with an unknown rate could
    make up the gap), Surplus (made over 125 % of use), Unused output (nothing uses it), Not needed now (only idle
    relays use it), Balanced.
  - Order: smallest share of its use made first, so no supplier at all leads, then the biggest shortfall.
  - Details: every supplier and consumer of the item, and what a short item holds back: the products of the factories
    behind its short consumers (their scanned outputs).
  - It reads only what suppliers make, what consumers use and what services take, not which station anchors a service,
    so it stays as it is whichever station a service stands at and when services merge.
- **Consumers:** pattern, rate (car loads per minute), round trip, share of the need, trains, and what its suppliers
  can give of what it uses ("Can get"); details: pattern, suppliers taken, and the consumer's problem. Unserved first.
- **Suppliers:** per station and item, what it makes and what services take (items or m3 per minute), and taken per
  made; "Over its rate" when they take more.
- **Trains:** state (on its service, switching, no service, held), its service, and what it does (`DescribeWork`: the
  stop it heads for).
- **Health cards** (overview): share of what consumers use that suppliers can give, items short (and the biggest),
  trains to run everything at full rate (the sum of the consumers' Needs, at least one per consumer with a need)
  against the managed trains, items with unused output, and rates not known.
- Rows carry `Values`, one number per column, so the window sorts them itself. Sort bars:
  - Suppliers: Most out of balance (taken per made furthest from 1 either way, the default), Most over-drawn, Least
    used, Needs a look first, Name.
  - Consumers: Least supplied (the default), Needs a look first, Most trains, Biggest share, Name.
  - Network: Biggest bottleneck (the server's order), Biggest shortfall, Most unused, Name.

The view goes to `USTMonitorWindow` (Overview, Network, Consumers, Suppliers and Trains tabs) through
`Server_RequestMonitor` / `Client_Monitor` once a second while the window is open. The Overview shows the health
cards, the five biggest bottlenecks, what needs a look, and up to three items with unused output. `/st monitor text` and the server
console print the same report, logged as `MONITOR` lines every 5 minutes while trains are managed.

## Transfer check

Since 0.70.0 a platform with SmartTrains items moves only those (`FSTPlatformAccess::InstallTransferCheck`,
`LimitTransfer`).

- **Where:** a hook after `AFGBuildableTrainPlatformCargo::EvaluateRuleSet`. That is where the game fills the
  platform's `mLoadItemFilter` and `mUnloadItemFilter` from the docked train's stop rules. `TransferInventory` and the
  load/unload settings (`UpdateLoadSettings`, `UpdateUnloadSettings`: what is left to move, so when the transfer is
  done) both read those filters through `UFGInventoryComponent::GetRelevantStackIndexes`. So narrowing them keeps the
  transfer and its end in step, and a car holding other items leaves when its own are done.
- **What:** a Supply platform in load mode, or a Demand platform in unload mode, keeps only its items. That is the
  game's filter narrowed to them. The game writes a stop without an item filter as `[UFGItemDescriptor]`, so an
  entry matches its subclasses (an exact match blocked every such train in 0.70.0-0.70.3). If none are left, the transfer is blocked as Freight Car
  Control's skip does: the filter set to `UFGNoneDescriptor`, `mTransferBlockedByNoneFilter` on, and the fully
  load/unload rule off so the train isn't held.
- **Wrong way (0.70.1):** a Supply platform in unload mode, or a Demand or Sink platform in load mode, is blocked
  outright. SmartTrains sets each platform's mode from its role, so only something else switches it: Freight Car
  Control's per-car Load or Unload (it switches the platform's mode for the dock), or a player. Before 0.70.1 the check
  stepped aside there, and a forced Unload at a Supply platform put whatever the car held on it.
- **Platforms SmartTrains doesn't use (0.87.3):** a platform with no settings or set to Off moves nothing for a train
  SmartTrains manages (blocked as above), as its plans never give such a platform work; for other trains it is left to
  the game. Before, only Freight Car Control's skip kept a managed train's car from unloading into an Off platform a
  player had set to unload, so without Freight Car Control nothing did.
- **Left alone:** sinks and any-item rules in their own direction, filters already blocked, and observe-only.
- **Two layers:** the game's own per-stop filters come first: `MakeRules` writes each timetable stop's load and unload
  filters from the items its job moves there. A platform has no lasting filter of its own in the game; its
  `mLoadItemFilter` and `mUnloadItemFilter` are filled from the docked train's stop on each dock, which this check then
  narrows to the platform's items.
- **Cars never mix items (0.88.0):** a Supply platform loads nothing into a car holding an item the platform isn't set
  to (`LimitTransfer`), and `MakeServiceJob` plans no load for such a car (`LoadsHere`), so a stop that waits for full
  cars doesn't wait for it. Items one platform is set to together share a car: a sushi group (see Cargo), which loads
  only at platforms set to exactly its items. The car loads
  again once the leftover procedure (Switching patterns: a consumer that takes it, a Sink, after each round) has
  emptied it. Throughput is what each stop loads and unloads, which full single-item cars do best. Before, a train
  moved with cargo its consumer had no room for (0.62.0 lets it move; see Rebalancing) loaded its new items beside it:
  on IB on 2026-12-10 a car held Coal and Copper Ingot, and every platform at Red Jungle Encased Uranium Cell In 1
  refused the Coal.
- **Why:** on the IB server platforms held mixed goods from earlier versions, which jammed the belts into their
  factories. Planning (dock maps, Freight Car Control skips) keeps cars at their platforms. Nothing checked the transfer
  itself, so any mistake there, or a hand-driven train, put wrong goods on a platform.
- **Freight Car Control** has only per-car modes (Load, Unload, Skip, Platform) and no item lists, so it has no such
  check. Its skip uses the same filters, and the two hooks combine: a blocked filter is left as it is. Its Platform
  mode is narrowed like any dock; its Load or Unload against a platform's role is blocked (wrong way, above).

## Dock maps

`GetDockMaps` returns the vehicle beside each platform for every way the train may dock:

- Learned maps (`LearnDockMap`, one per way round) are used while the train has the same vehicles in the same order
  (`FSTDockMap::Consist`). A map records the locomotive that docked (`FSTDockMap::Locomotive`, the train's lead), and
  replaces the prediction for that locomotive. Maps from older saves are told apart by their first docked vehicle.
- Ways round not seen yet stay predicted, from the vehicles behind each locomotive that can dock.
- At a station it hasn't been seen docking at, a train with a locomotive at each end predicts first the way round it
  arrives (`GetArrivingLocomotive`): one search over the tracks from the exit ahead of each locomotive
  (`FSTTravel::ReachAll`, the game's one-way rule kept), and the shortest arrival wins (`FSTTravel::FindDockingEnd`). A
  locomotive arriving through the station's platform end docks itself; one arriving through its far end, station
  building first, docks with the locomotive at the other end. The searches are kept until the train next docks, so a
  train with all its stations seen searches nothing. Until 0.92.4 the lead locomotive's way was predicted everywhere, so
  a push-pull train shuttling between two stations facing each other matched the wrong cars at one of them, never got a
  service and never docked to learn better (issue #2).
- If a learned map matches no prediction, only learned maps are used for that station.
- Services use the first map: the way round the train was seen docking, else the way round it arrives. The game reads a
  stop's rules when the train docks, so a wrong guess can't be fixed during that dock; the mismatch is logged and
  learned, and the next service check works from it.

## Docking

A train's dock begins in `NoteDockStarted`, called by an SML hook after `AFGBuildableRailroadStation::StartDocking`
(`STDockHooks.cpp`, server; it returns a bool, so it is safe on Linux servers). `MonitorTrains` checks `IsDocked`
every 0.25 s for the end of the dock, and as a fallback for a start the hook missed (logged at Verbose). Until 0.6.8
the check alone found docks: one with nothing to move lasts about 0.3 s, a few frames on a busy server, so some were
missed, the job's leg stayed a stop behind, and the next timetable sent the train past a stop ("legs were missed").
