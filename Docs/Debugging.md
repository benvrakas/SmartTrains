# Debugging SmartTrains

**Detailed log** (Mods menu) shows the Verbose lines below without any console command; turn it on before
reproducing a problem. For even more (every move and fit check), use the console: `log LogSmartTrains VeryVerbose`.

The log is `%LOCALAPPDATA%\FactoryGame\Saved\Logs\FactoryGame.log`; every SmartTrains line starts with
`LogSmartTrains:`. More detail: add `LogSmartTrains Verbose` (or `VeryVerbose`, which includes every rejected fit) under
`[Core.Log]` in `%LOCALAPPDATA%\FactoryGame\Saved\Config\Windows\Engine.ini`, or type `log LogSmartTrains Verbose` in
the console.

## Lines to look for

| Line | Meaning |
|---|---|
| `Subsystem ready` | Loaded; counts and whether Freight Car Control / DynamicTimeTable were found. |
| `PLATFORM ... -> ...` | A platform's role or items changed, and by whom. |
| `MANAGE` / `UNMANAGE` | A train was taken over or given back (saved stop count, autopilot). |
| `FACTORY <station>: uses ... /min, makes ... /min` | A factory scan for the service plan: the station's most rates, what limits them. |
| `FACTORY first scan done: n stations in t s` | After a load, every station's factory has been scanned; the services are planned from then on (0.87.0). |
| `SUPPLY <station>, <item>: the plan counts n % of its rate (was m %; ...)` | A supplier's machines that can make its item now crossed a step: its consumers take that much less, or more, from it. Says why the others stand (0.87.0). |
| `Loaded a save from before 0.81.0: no Demand platform found for its n station priorities` (Warning) | The station priorities of an old save couldn't be copied to platforms. |
| `SPLIT n trains over m services: ...` | A new split of the trains: each service's trains and need. Only when its inputs change. Before 0.86.0 it said `consumers`. |
| `SERVICE <train>: serves <service> (was ...)` / `no service: <why>` | A train's service changed. |
| `MERGE A + B: one service over n stations (stands at X), ...` / `no longer one service` | Consumers' services merged into one route because together they need fewer trains, or split up again (0.86.0). |
| `STAND <train> waits at` / `docks again at` / `goes on from ... after n s: <why>` | A service train standing at its anchor between rounds: it stands, docks again where it stands (0.69.1), or leaves. "can't dock again where it stands" or "didn't dock again ... within 10 s" means the in-place dock failed, so the train left with its cargo. Before 0.69.1 the dock always failed ("can't dock where it stands", Verbose, every 2 s). Since 0.70.3 a player sitting in the cab doesn't end the wait; "a player switched its autopilot on" or "a player drove it out of the station" does. Before 0.86.0 these lines read `CONSUMER` (at a consumer) or `SUPPLIER` (at a push supplier). |
| `JOB n <train>: service ...` / `switching patterns ...` | A train's job: its service, or its Deliver or Sink stop first. |
| `WRITE <train> job n: [...]` | The timetable written, and whether through Freight Car Control. |
| `JOB n ...: docked at ..., stop i of n` | Arrival at a stop and what it moves there. |
| `JOB n ...: left ... after x s: ...` | What was actually moved. |
| `SERVICE <train>: round n done` | A service came round to its first stop again. |
| `JOB n ... DONE` | A Deliver or Sink job ended. |
| `TRIP A -> B took x s (estimate was y s ...)` | Travel time learning; big differences mean the speed estimate is off. |
| `LINE ...` | One line (push-pull): two stations with no place to pass, a train waiting in its station for a free one (or while another "comes the other way along the line", 0.87.1), going to another doing the same work, going on. A warning after 10 min of waiting means the line has as many trains as stations. |
| `SERVICE <train>: the game finds no way from where it stands to X; job n starts at stop m` / `just left X; ...` | A service started at the next stop it can drive to (0.87.1 for no way). |
| `<train>: the game says it finds no way to its next stop (job n)` (Warning) | The game's self-driving found no path for 5 s; the job is written again from a stop it can reach. |
| `PARK` | A train without a service got its autopilot switched off where it stands, with the reason. |
| `WOULD JOB` | Observe-only mode: the job it would have given. |
| `FLEET ...` | Once a minute: managed trains moving loaded or empty, docked, standing, switching patterns, without a service. |
| `MONITOR ...` | Every 5 minutes: the monitor report (consumers, trains needing a look). |
| `SERVICES model: ...` (Verbose) | The consumers and supplier items of the service plan. |
| `Settings: ...` / `Settings changed: Key=value (was ...)` | All Mods menu settings at start, then every change. |
| `TRACE <platform> upstream/downstream: ...` (Verbose) | The migration tool's belt and pipe trace of a platform. |
| `EXTERNAL TIMETABLE CHANGE` | Someone else changed a managed train's timetable; the job was written back. |
| `DOCK MAP MISMATCH` | A train docked with different cars beside the platforms than expected. The new map is kept. |
| `SELFDRIVING <train>: <error> for N s` | A self-driving error that lasted 5 s, and `SDLE_NoError` when it clears. |
| `PLAYER <train>: ...` | A player got into or out of the driver's seat; driving by hand takes it off its service until autopilot is on. |
| `MIGRATION` | Preview, apply and undo summaries; the CSV path. |
| `Test copy` / `Backup` | Save copies and the session name being put back. |
| `DOCKLOCK AS LOADED ...` | First tick after load: every station that counts a train as docked, and that train's state. |
| `DOCKLOCK ONE-SIDED UNDOCK <train>` | A train left the docked state while its station still counts it as docked. See "Dock locks". |
| `DOCKLOCK STALE <station>` / `DOCKLOCK CLEARED` | A station counts a locomotive as docked whose train isn't docked there, so no train can dock; and when that ends. |

## Dock locks

Found on the IB server on 2026-12-06 (SmartTrains 0.64.0, Auto Trains 3.0.1). Two trains stood for more than 13 hours at their own
consumer, Grass Fields Iron Plate In 1 and Dune Desert High-Speed Connector In 1, without docking. Each stood at
the stop point (Auto Trains telemetry: goal 8.0 m, `RSA_Dock`, 0 km/h), and the game's target speed was 0, but the
docking state never became `TDS_ReadyToDock`.

What the game does (1.2.5.1, disassembled):
- `AFGTrain::UpdateReadyToDock` sets ready to dock only if `AFGBuildableRailroadStation::CanDock` is true.
- `CanDock` is only `mDockingLocomotive == nullptr`. While a station counts a locomotive as docked, no train docks
  there.
- `FinishDockingSequence` clears `mDockingLocomotive` and calls the train's `OnDockingComplete` in the same step;
  `CancelDockingSequence` goes through the platforms to the same end.
- On load, `PostLoadGame` drops invalid platforms from `mDockedPlatformList`. If a locomotive is still set and
  platforms remain, it docks that locomotive's train again (state `TDS_Docked`, `mDockedAtStation`). The train's
  docking state itself isn't saved.

What happened: at the 00:53 CST load, #0686 was docked at Grass Fields Iron Plate In 1 again. Freight Car Control
logged its cars at 06:54:30 UTC. By the first telemetry sample, 8 s later, it was `TDS_None` and drove off, while the
station still counted its locomotive as docked. SmartTrains manages trains only from 10 s after load, so it logged
nothing. Something undid the train's side of the dock alone. The game's own ways out of a dock clear both sides.

The `DOCKLOCK` lines watch every train and station from the first tick (`CheckDockLocks`, every 0.25 s):
- `AS LOADED` lists every docked station once after load, with its train's state.
- `ONE-SIDED UNDOCK` gives the moment a train leaves the docked state while its station still counts it as docked.
  Read the lines of every mod at that time to see who did it.
- `STALE` names a station that is blocked that way.

## Menus

- `UI hook ... added` at start-up, and `4 of 4 UI hooks registered`. A missing vanilla widget or panel name is logged
  as an error: the game's UI changed.
- `USTPlatformPanel shown in ...` / `Platform panel geometry: ...` when a platform menu opens. If the panel is drawn
  outside the window or cut off, the geometry line shows where it landed.
- `Platform menu: role on ... (edit N)`, `Locomotive menu: ...`, `Station menu: ...`, `Opening the migration window` / `Migration window opened|closed`, `Migration window: step ...`
  on the client. The server logs the change itself (`PLATFORM`, `MANAGE`, `STATION`, ...) with the player's name.
- `Remote call object not registered on the local player`: SmartTrains isn't on the server. Its menus stay empty.
- `Clipboard hooks installed` at start-up. `Game clipboard: copy from ...` / `paste onto ...` on the player's side
  when the game's copy/paste-settings is used on a platform, and `CLIPBOARD <player> copied|pasted ...` on the
  server. No `Game clipboard` line after the game's copy key on a platform means the game doesn't route that key
  through `AFGPlayerState::CopyFactoryClipboard` for platforms; the panel's Copy / Paste still work.
- **SML slot setup:** `UWidgetBlueprintHookSlot_Generic::SetupPanelSlot` dereferences a null `HorizontalBoxSlot` when
  the parent is a vertical box (SML 3.12). So hooks into vertical boxes pass no slot setup, and the panels pad
  themselves (`USTPanel::GetOuterPadding`).

## Depot signal build menu crash

- **Symptom:** opening the build menu's Vehicles tab crashes (`EXCEPTION_ACCESS_VIOLATION reading address
  0x0000000000000038` in `UFGBlueprintFunctionLibrary::GetAvailableSubCategoriesForCategory`), or picking the Depot
  Signal freezes the game; the Depot Signal may show a white icon. Not on every machine (never on the developer's).
- **Where:** that function gathers the `mSubCategories` of every building in the tab (`UFGItemDescriptor::GetSubCategories`
  just appends the descriptor default's array), casts each entry to `UFGCategory` and calls `IsChildOf` on the result
  unchecked (RVA `00643B09` in game 1.2.5.1, `cmp eax, [rdi+38h]` with `rdi` the failed cast). One null entry, or one
  entry that isn't a category, crashes the tab.
- **Cause (reproduced on the D: server, 0.92.3):** the depot signal's class defaults (buildable, descriptor, recipe,
  and their default subobjects) are made at start-up, inside the engine's "disregard for GC" set (the game sets
  `gc.MaxObjectsNotConsideredByGC=1`: the set grows until `CloseDisregardForGC`, after SmartTrains' module loads). The
  garbage collector never frees objects in that set and never follows their references. `ResolveVanillaAssets` points
  those defaults at the vanilla block signal's subcategory class, icon, hologram class, meshes, signal data, sounds
  and recipe ingredients; when nothing else holds those (the main menu, with few mods), a map change frees them and
  the defaults point at freed memory. The build menu then reads a freed subcategory (crash), the icon is gone (white)
  and picking the signal spawns a freed hologram class (freeze). Other mods that hold the vanilla signal assets hide
  it (the full IB mod set keeps all of them loaded). 0.92.2's guess (a loading stand-in, fixed by copying again at
  world start and dropping non-categories) was wrong and is reverted.
- **Fix (0.92.3):** an `FGCObject` (`FDepotDefaultsReferencer`) holds every collectable object the copy pointed the
  defaults at, found once on the game thread after the copy (`FReferenceFinder` over the defaults' properties). Its
  `AddReferencedObjects` only reports that fixed list: looking up subobjects there (`GetDefaultSubobjects`) hung the
  server in its first garbage collection (the GC holds the object hash tables).
- **Check:** start-up logs `DEPOT signal: its class defaults point at N objects, M of which the garbage collector may
  unload`; each world's post-initialization logs `all M ... are still loaded`, or an `Error` naming the freed ones.
- **Reproduce:** D: server with only SML + SmartTrains, a new game, then a second new game over it (server API
  `CreateNewGame` twice; the second tears down the world and collects garbage). Without the referencer: 11 of 12 freed
  at the first world start already (subcategory `SC_Trains_C`, icon, hologram, meshes, signal data, sounds,
  ingredients). With it: all 12 kept through both.
- **Tools:** the call stack's offset into `FactoryGameSteam-FactoryGame-Win64-Shipping.dll` matches a symbol's RVA
  from the shipped `.pdb` (public symbols stream); disassemble from there (pefile + capstone).

## Anchor stand loops (0.92.10)

- **Symptom:** `STAND <train> docks again at <anchor>: <platform> holds 9600 Quartz Crystal for the 20 its car has
  room for` every few seconds for hours; the job's age in the `MONITOR Train` line keeps growing (549,755 s on IB,
  2026-12-18); the consumers on its round starve.
- **Cause:** `STLayout::GetCarRoom` was `(1 - fill share) x capacity`. The IB save (autosave 05:30 UTC) showed both
  Quartz cars with all 32 slots used: 31 stacks of 200 and one of 180 (and 165). Platforms move whole stacks into empty
  slots, so the 20 never move and `HasAnchorWork` saw work after every dock. Room for solids is now empty slots x
  stack size; `GetRoundShare` starts each car's load room from it too.
- **Second cause:** `FindDueItems` counted only what a car held already, so an item loaded on the round (High-Speed
  Connector, loaded after the Radio Control Unit consumer) never made the train due, and the round stayed at 95 %
  because that consumer, short of it, made no room for Quartz. An unload is now timed from when leaving now brings the
  item: this round if the car holds it or loads it at an earlier stop, the next round if it loads it later.
- **Reading a car's contents from a save:** decompress the body (`zlib` chunks), parse the object headers (1.0
  format: an int32 of object flags after the path name), and walk the object data list (int32 version, int32 flag,
  int32 size, payload; 4 padding bytes sometimes follow) to the same index as the header.

## Services check cost (0.92.11, 0.92.12)

- **Symptom:** TickProfiler `HITCH` lines every 5 s with `Timers` at 170 to 240 ms (D: replica of the IB save); `PERF`
  `Services` 31 to 39 ms/s, worst 230 to 260 ms (IB: 14 to 19 ms/s, worst 100 to 290 ms).
- **Split (0.92.11):** `AssignTrains` 23 to 27 ms/s (worst 145 to 156 ms); `TrainJobs` about 6, `ServiceModel` about 2,
  `UpdateUse` about 1, `RateScan` 0.2.
- **Cause:** `AssignTrains` calls `FitsService` for every train and service (88 x 59 on IB), which calls `GetDockMaps`
  per slot station; `GetDockMaps` scanned all of `mDockMaps` (9,952 entries) each time.
- **Fix (0.92.12):** `mDockMapIndex`, the entries' indexes by train and station, rebuilt when `mDockMapsVersion` (raised
  where `mDockMaps` changes) or its length moves on. Entries keep their order, so the maps returned are the same.

## Known gaps

- A station that both supplies and takes the same item isn't supported.
- A service uses the first dock map at each station. Before a push-pull train has docked there, that is the way round
  it arrives by the shortest way from where it stood after its last dock; a train whose route goes round a loop the
  other way puts other cars beside the platforms. The mismatch is logged and learned.
- Supplier choices follow the travel times as they are learned, so a train may change supplier (not consumer) when
  the nearest supplier changes.
