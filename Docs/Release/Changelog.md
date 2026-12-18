# Changelog

## 0.92.13 (beta)

- **Fixed: a station fed by trucks had no rate, so it took every service of its item.** The trace that finds a
  station's machines stopped at a truck station (it walked into the truck station's fuel input instead). A station
  with no known rate counts as having enough, so every consumer of its item took all of it from there, and other
  suppliers of the item got no trains. A truck route now counts like a belt: the trace goes on from a truck station to
  the stations its trucks load at (or unload at, downstream), as if the trucks weren't there, and never through fuel
  inputs.

## 0.92.12 (beta)

- **Less server stutter: the services check every 5 s is much cheaper.** Deciding which trains fit which services
  looked through every dock map learned (about 10,000 on the IB save) for every train, service and station, about
  125 ms of the server's frame each time, so the server stuttered every 5 s. The maps are now looked up by train and
  station.
## 0.92.11 (beta)

- The log's PERF line splits the services check (every 5 s) into its parts: rate scan, service model, train
  assignment, use and train jobs. On the IB save the whole check takes about 80 to 290 ms of the server's frame, a
  hitch every 5 s; this shows which part to make cheaper.
## 0.92.10 (beta)

- **Fixed: a train could stand at its service's first stop for good, docking again every few seconds.** A car's
  room was worked out from how full it is, but platforms load whole stacks, each into an empty slot. A car with every
  slot in use and one stack part full (6,380 of 6,400 Quartz Crystal) looked like it had room for 20 more, so the
  train kept docking again to load them, and none ever went in. A car's room now counts its empty slots.
- **Fixed: a consumer on a train's round could run out without the train setting off.** A train waiting at its first
  stop goes early when a consumer on its round would run out before it got there, but this only counted what its cars
  held already. An item it picks up during the round now counts too: from a stop before the consumer it arrives this
  round, and from a stop after it, the round after. Seen on a Radio Control Unit factory that had no High-Speed
  Connectors: the train picks them up after the factory, so it never counted as due.
## 0.92.9 (beta)

- Monitor: a long status ("Served · supply 53 %", "Waiting for a free station") wraps in its column instead of running
  into the text beside it.
- Monitor: counts of one read in the singular ("1 consumer", "1 item short").

## 0.92.8 (beta)

- The locomotive menu's stop list keeps room for about four stops: the SmartTrains card gets shorter (and scrolls)
  when the column is full, with Auto Trains' card in it too. Before, the stop list could shrink to one cut-off row.

## 0.92.7 (beta)

- The station menu's service card draws its train ring again (only a dot showed).
- Service notes ("Its suppliers can give 53 % ...", "Unserved: ...") start with a capital and end with a full stop.

## 0.92.6 (beta)

- Menus show one item's rates in items per minute ("makes at most 20/min, services take 40/min"; m3/min for fluids)
  instead of car loads per minute. A sushi group's rates stay in car loads per minute.

## 0.92.5 (beta)

- **Fixed: a consumer could get nothing when SmartTrains joined it with another consumer of the same item** (probable
  cause of issue #8; reproduced on a test server). To save trains, SmartTrains may run one route past several consumers,
  letting one car carry an item for two of them. The first consumer takes the whole car when it has room, so while
  supply is short the next consumer got nothing, round after round. Such a car is now shared only when its suppliers
  give everything both consumers use; otherwise each consumer keeps its own service.
- The station menu's tab titles fit again ("Train Station" was cut off since SmartTrains added its tab).
- Small rates show enough digits ("0.0047 car loads/min", not "0.00"), and the station's Offers row says its unit.
- A service with more trains than its share reads "3 (2 needed)" instead of "3 of 2".

## 0.92.4 (beta)

- **Fixed: a push-pull train shuttling between two stations that face each other never got a service** (issue #2;
  reproduced on a test server). Before a train has docked at a station, SmartTrains guesses which car will stand beside
  each platform there, and it always guessed as if the front locomotive docks. A train that reverses between the two
  stations docks at one of them with its rear locomotive, so the guess put the wrong cars beside that station's
  platforms, the train never fitted the service, and it never drove there to learn better. SmartTrains now works out
  which locomotive faces each station on the way there.

## 0.92.3 (beta)

- **Fixed: opening the build menu's Vehicles tab crashed the game, or picking the Depot Signal froze it** (issues #3
  and #7; found and reproduced on a test server). The Depot Signal borrows the vanilla Block Signal's menu
  subcategory, icon, model and hologram, but the game could unload those on the way from the main menu into a save,
  leaving the Depot Signal pointing at freed memory (hence also the white icon). It happened when no other mod kept
  the Block Signal's assets loaded, so it hit some players and not others. SmartTrains now keeps them loaded itself,
  and logs at each world start that they still are. 0.92.2's attempt at this fix aimed at the wrong cause and is
  undone.

## 0.92.2 (beta)

- **Fixed: opening the build menu's Vehicles tab crashed the game, or picking the Depot Signal froze it** (on some
  machines; issues #3 and #7). The Depot Signal copies the vanilla block signal's look and menu place when the game
  starts, and on some machines that happened while the game was still loading, which left an empty entry in its
  menu subcategories (and could leave its icon white). It now copies them again once the world has loaded, and keeps
  only valid menu categories.

## 0.92.1 (beta)

- **A factory stopped because its output is full counts as supplying.** A machine stops once its output can't take
  another production cycle, which is often short of a full stack (a recipe making 12 plastic a cycle stops at 192 of
  200). SmartTrains only counted a full stack, so a station whose trains hadn't come yet read as "0 % now" and got no
  trains, and nothing came to empty it. Now a machine waiting for room for its item counts as making it, and a consumer
  whose output is backed up the same way counts as not using its input. Somersloop boost is included.

## 0.92.0 (beta)

- **Sushi groups.** Several items on one platform are now one cargo of their own, as if they were an item not in the
  game: a car carries them mixed, loads them only at Supply platforms set to exactly those items and unloads them only
  at Demand platforms set to exactly them. A platform with six of the seven, or one of them alone, is another cargo.
  For hubs fed by sushi belts: before, a Demand platform with several items was an item group whose car brought only
  one of them, so a platform holding all of them refused most of what was in it and its belt backed up.
- **Changes for existing saves:** a Supply platform set to several items now supplies only that mix (before, each item
  on its own), and a Demand platform set to several items now needs a Supply platform set to the same items somewhere
  on its rail network. Set platforms to one item each where trains should carry the items apart.
- A group's rate is its items' use together, filling a car slot by slot by their stack sizes, and never more than the
  platform's belts or pipes carry (seven items on one belt no longer count as seven belts). Its supply is what the
  matching platforms' machines make together; a stopped machine lowers only its own item's share.
- Menus, the monitor and the log show a group as one: "Sushi: Fused Modular Frame + 6". A sushi car's fill shows in
  slots.
- Every slot's and supplier's rate is now capped by its own platform's belts or pipes, single items too.

## 0.91.0 (beta)

- **Less server time.** The track distances between stations used to be searched on the game thread, one station every
  half second: on the IB server about 29 ms each time, some 55 ms of every second, most of the time the server spent
  in timers. Now a copy of the track network is searched on a worker thread once a minute, and the game thread only
  makes the copy. Same distances, same planning.
- **Trains waiting in a station move out of the way.** A train without a service that stands in a station another
  train's service or trip stops at drives out: to a free depot signal, else to the nearest station no train's job uses,
  where it parks without moving any cargo. The trains coming for that station no longer queue on the main line. At most
  once a minute per train. Works with vanilla signals.
- **SmartTrains has its own log**, `Saved/Logs/SmartTrains/SmartTrains.log` (rolled at 64 MB, 4 files kept), written
  off the game thread. FactoryGame.log keeps only SmartTrains' warnings, errors and start-up lines. A line repeated
  within a few seconds is counted instead of written again, and detailed-log lines aren't even put together while
  Detailed log is off.
- **Performance line:** once a minute the log says how much game-thread time each SmartTrains timer and hook used
  (`PERF`).
- **A new train joins the nearest station's service, nothing else.** A train you manage joins the service of the
  nearest station within the join radius (50 m) whose pattern its cars fit, whichever way it faces and whether or
  not that station needs more trains. Before, the shortest rail route decided, measured ahead of the locomotive, so a
  train built facing away from the station beside it joined a station 1 km on.

## 0.90.1 (beta)

- **Fix: a train moved to another station's service with every car holding its old cargo stood idle.** Since 0.88.0
  it said "no car can load ... it holds Water" and did nothing, while still counting as one of the new station's
  trains, so that station got fewer deliveries. It now unloads the old cargo first (at a station that uses it, else
  at a Sink), like any train switching patterns.

## 0.90.0 (beta)

- **A new train joins a station's service only when it stands beside that station.** A train you manage starts on a
  station's service right away only if it is within 50 m of the station or its platforms (and its cars fit the
  station's pattern, and the station needs trains). Farther away, the next share-out gives it a service, as for any
  other train. The distance is a new Mods menu setting, **Join a station's service within (m)**, 0 to 10,000.

## 0.89.0 (beta)

- **Trains leave by time, not by half a load.** A train waiting between rounds now goes when its round would move full
  cars, or as soon as a consumer on its round would otherwise run out before it got there, with whatever it has for it,
  or when another train needs the station. The fixed 50 % is gone: a slow item like Pressure Conversion Cubes no longer
  holds a train until half a car is ready, and a train of several items leaves on its most urgent consumer's clock.
  The locomotive menu says how long it can still wait ("before X runs out of Sulfuric Acid (in 9 min)").
- Round loads count each car by how full it is: a car of cubes counts as much as a car of acid (litres used to
  outweigh items 1,500 to 1).

## 0.88.0 (beta)

- **Cars never mix items.** A car still holding something (leftovers from its last service) loads nothing until that
  is gone, unless the platform is set to both items. A full car of one item loads and unloads in one go; a car of coal
  with copper on top moved neither well. The car is emptied as before: at a consumer that takes its leftovers, or a
  Sink, tried again after each round.

## 0.87.3 (beta)

- **A managed train moves nothing at a platform SmartTrains doesn't use.** A platform with no settings or set to Off now
  never loads or unloads a managed train's car, so cargo can't end up on a line you run by hand. Before, only Freight
  Car Control's skip prevented it, so without Freight Car Control nothing did. Platforms with a role already took only
  their own items (a car of Coal and Copper Ingot at a copper platform hands over only the copper), and trains
  SmartTrains doesn't manage are left to the game as before.

## 0.87.2 (beta)

- **Every car loads at every supplier of its item on its round.** With two suppliers of an item, each car was given one
  of them, and with Freight Car Control it skipped the other: a train of Encased Uranium Cells loaded only cars 1 and 2
  at Red Jungle and left cars 3 and 4 empty beside full platforms. Now a car loads wherever the platform beside it
  supplies its item.
- **A stuck push-pull train goes back the way it came.** 0.87.1 moved a train whose next stop it can't reach on to the
  next stop of its round, but never to the station it had left last; on the water line that was the only one it could
  reach, so it stayed put. Now it goes back there when nothing else of its round can be reached.

## 0.87.1 (beta)

- **Trains on a single-track line no longer meet head on.** On a line where trains can't pass (like the No Man's Land
  water line, two stations at each end of one track), a train now also waits while another comes the other way. Two
  trains leaving opposite ends a few seconds apart used to meet on the track; on 2026-12-10 one of them ended up in the
  wrong bay and both water lines stopped.
- **A train the game can't drive to its next stop moves on.** When the game says a service train's next stop is
  unreachable (or has no path), its timetable is written again from the next stop of its round it can reach. Before, it
  waited for good. A new job also starts only at a stop the train can reach from where it stands.
- **No stop for a sliver.** When a consumer uses all its nearest supplier makes, the rounding leftover no longer makes a
  second supplier a stop on its route (No Man's Land Water In 1 had Out 2 on its route for "0.00 car loads/min").

## 0.87.0 (beta)

- **A stalled supplier's consumers go elsewhere.** The plan now counts what a supplier's machines can make right now,
  not only what its factory makes at most. A machine counts as long as it runs or only waits for a train to take its
  output; standing without power, on standby, short of an input, or with a byproduct backed up counts against it (a
  factory fed by trains isn't judged by its inputs, since the network brings those). Averaged over a few minutes, so
  short hiccups don't move trains. When No Man's Land's iron ingots stopped, Grass Fields' iron plate line kept waiting
  there while Rocky Desert had plenty; now its ingots come from Rocky Desert until No Man's Land runs again. The menus
  show it ("makes at most 2.60 (0 % now)"), the monitor's Suppliers tab marks it Stalled with the reason, and the log
  says `SUPPLY`.
- **Rates are known right after a load.** Every station's factory is now scanned in the first seconds (a few each
  frame), and the plan waits for that. Before, one station was scanned every 5 s, so on a big save some rates were
  missing for over 10 minutes and trains were moved off services meanwhile.
- **Station priorities from older saves are kept.** A save from before 0.81.0 kept priority per station; copying it to
  the Demand platforms ran before the game had linked platforms to their stations, so the priorities were lost. Saves
  already loaded with 0.81.0 to 0.86.0 have lost them: set them again in the station menu.
- **The locomotive menu shows the whole train.** A tile per car in train order, numbered as in the log, plus the
  locomotives, so you see which car carries what; cars the service doesn't use show "Not used". Each car also says
  where it loads and unloads, by the stop numbers in the list below.
- **No more flicker.** The station menu redrew its lists every time a due train's time changed, and the monitor
  whenever a train's state did; they now keep their rows and only change the values.
- The setting "Spare trains: average a factory's use over" is now "Average a factory's use and output over": it also
  sets how quickly a stalled supplier's consumers move.

## 0.86.0 (beta)

- **Services merge.** Consumers whose services together need clearly fewer trains (at least a quarter of a train) now
  share one route. Two stations that supply each other get one train that runs full both ways instead of two trains
  each half empty; chains of three or more stations work the same way. Consumers fed from one supplier get trains that
  load there and drop each consumer its share, and a car carrying the same item for two consumers unloads at each and
  carries the rest on. A route has at most 5 stations and a round of at most 30 minutes (or as long as its longest part
  was), and only forms when one of your managed trains fits all its stops. A merge stays until it saves nothing, so it
  doesn't come and go with small changes. The log says `MERGE` when one forms or ends.
- **One waiting rule.** Between rounds a train waits at a station only its own service uses, so it blocks no one: its
  consumer when its suppliers are shared, as before, or the supplier only it loads at (also when both ends are its
  own). Anywhere it stays while cargo still moves there and until its cars loading there are full, then goes when its
  round will move half a load, sooner when a consumer is running short or another train needs the station. Log lines
  read `STAND ...` instead of `CONSUMER ...` and `SUPPLIER ...`; the monitor says "Waiting between rounds".
- **Push and pull are gone.** A distributing route now forms by itself where it saves trains, so the Pull / Push
  switch, `/st platform push|pull` and `/st distribution push|pull` are removed. A saved Push setting is ignored.
- A service's need now counts each car's own supply share: a car whose supplier can't keep up no longer lowers the need
  of the cars whose suppliers can.
- A merged service keeps all its trains running instead of parking spares at depot signals: one consumer's low use would
  starve the others. Spare trains go to other services.
- Trains on a service that merged or split up keep their place on the service their first consumer is in now.

## 0.85.0 (beta)

- **Loops are called services again.** The menus, the monitor, chat replies, the log and the docs say service where
  they said loop. Log lines read `SERVICE <train>: ...` and `SERVICES model: ...` instead of `LOOP` and `LOOPS`.
  Saves load either way, and nothing else changes.

## 0.84.0 (beta)

- **A factory's product is its main product.** On a plutonium line whose blenders make non-fissile uranium and water,
  the fuel rods are now the product even when as many machines make water as fuel rods. Before, a station whose
  platforms reached the blenders first took water as the product, so the aluminum casing it brings had no rate ("rate
  not known") and its loop took none.
- **Every end product counts.** When a factory makes more than one end product, every input it gets by train has a
  rate: what the machines use when all their lines run at their most. Before, only the product's own inputs did (the
  coal for a steel line beside a plate line had none).
- **Autodetect sees the other stations of a factory.** Autodetect and `/st setup` also count the platforms of other
  stations that feed the same machines, as if they were one station: when another station already brings Nitric Acid
  to the blenders, the platforms here get Sulfuric Acid.
- **Rates follow a rebuilt factory.** A platform set up by Autodetect kept the machines it reached at that time, so
  after you rebuilt the factory its scan found nothing until you pressed Autodetect again. The scan that runs every
  few minutes now keeps each platform's machines current; platforms you set by hand get theirs too, so the monitor
  knows how much of their factory is waiting for input.
- The log no longer gets a "MIGRATION shared out items" line every 5 seconds.

## 0.83.0 (beta)

- **Push works.** A Supply platform set to Push now gives its station its own loop: its trains load there until full
  and take the items round the consumers that need them, unloading at each the items the platform beside each car
  takes, then come back for the next full load. Consumers' loops no longer load from Push platforms. Pull stays the
  default, so nothing changes until you set Push.
- A push train waits at its supplier like a pull train waits at its consumer, standing with its autopilot off: it docks
  again to load while the platforms have stock for it, and goes once full and its consumers have room for half a load.
  It goes sooner when a consumer on its round is about to run dry of what it carries (with at least half a load of
  it), or when another train needs the station.
- A train fits a push loop only if a car stands beside a Demand platform taking what it carries at every consumer on
  the round; without Freight Car Control, also no car may stand beside a Demand platform there that doesn't take its
  item (the game would unload into it). The loop's problem names the train and consumer when none fits.
- A loop train passes any stop before its last where it has nothing to do (before: only pickups whose cars already held
  enough).
- Spare trains of a push loop park full at depot signals as pull loops' trains do.
- The monitor shows "Waiting at its supplier" for a push train standing at its supplier.

## 0.82.0 (beta)

- **Loops on the station menu.** The station menu's SmartTrains tab is now the place for a station's loops: under its
  platforms it says what the station loads and unloads, then shows its own loop (trains, rate, round trip, priority,
  the cars and the route in the order trains run it) and a card for every loop loading there (what it takes, its
  trains, round trip, priority, cars, route and any problem). The platform menus keep their own flows (who takes from a
  Supply platform and how much, a Demand platform's suppliers) and point to the station menu for the loops.
- `/st station` also lists the loops loading there.

## 0.81.0 (beta)

- **Priority per Demand platform.** Each Demand platform's menu has Low / Medium / High (Medium by default); a station's
  loop runs at its platforms' highest. The station menu sets all of a station's Demand platforms at once (no choice is
  shown while they differ), its platform tiles show any priority that isn't Medium, and
  `/st platform priority low|medium|high` and `/st station priority ...` do the same by chat.
- **Upstream priority.** The stations that bring a factory its input now run at least at the priority of what that
  factory feeds: when a High consumer gets steel from a foundry, the foundry's ore and coal loops run as High too, so
  the trains keep it supplied. The platform's own setting stays as it is; its menu, the station menu, the monitor and
  `/st platform` say "Runs as High: raised by downstream ..." while it applies.
- Copy, Paste and Copy to the station's other platforms carry the priority. Copying a platform without settings no
  longer keeps the previous platform's push or pull on the clipboard.
- Saves: a station's priority moves to its Demand platforms on load; an older build loading the save still finds each
  station's priority (its platforms' highest).

## 0.80.0 (beta)

- **Groundwork for stations that both load and unload.** Under the hood, the loop plan now works out what each
  consumer takes from which supplier first (flows) and then the loops that carry it, and trains keep their loop by its
  stations. Trains should run as in 0.73.0: this release changes how the plan is built, not what it decides. Supplier
  (push) loops, merged loops for mixed stations and priority per platform build on it next.
- A relay's train need now uses its final run level (it could be up to 1 % off before).
- Saves load both ways: an older build still finds each train's loop.

## 0.73.0 (beta)

- **Push or pull per Supply platform.** A Supply platform's menu has a Pull / Push switch (Pull by default), the station
  panel's platform tiles show it, and Copy, Paste and Copy to the station's other platforms carry it.
  `/st platform push|pull` sets the platform you look at, `/st distribution push|pull` every Supply platform at once.
  Push isn't active yet: the setting is saved and shown, and loops still fetch from every platform until supplier
  loops are built.

## 0.72.0 (beta)

- **Network tab in the monitor.** A new tab lists every item train stations supply or demand: what is made, what is
  used, the balance and how many consumers can't get all they use. The biggest bottleneck comes first (an item with no
  supplier at all, then the smallest share made), with what to build and which products it holds back. Items made but
  not used show as Surplus or Unused output: room for a new factory.
- **A better Overview.** Health cards say how much of what consumers use can be supplied, how many items are short, how
  many trains would run everything at full rate against the trains you have, how many items have unused output and
  how many rates aren't known yet. Below them: the five biggest bottlenecks, what needs a look, and unused output.
- **Sort consumers and suppliers.** A sort bar on the Consumers, Suppliers and Network tabs. Suppliers sort by what is
  most out of balance by default (what loops take per what it makes, furthest from 1 either way), consumers by what
  they can get of what they use. Suppliers now show their rates in items per minute (m3 for fluids) and taken per
  made; consumers get a "Can get" column.
- **Migration window: one Apply, with choices.** The button that cycled through "platforms only / platforms and names
  / names only" is gone. A bar at the bottom has three switches for what Apply changes (Platform roles, Station
  names, Managed trains, any mix), a line saying what Apply would do with the ticks as they are, and one Apply button
  with the counts.
- **Migration window: search and filters.** Search stations and trains by name, area or item. Show only stations
  that would change (the default), those to check, those with no change, or all; filter by Supply or Demand and by
  ticks. Stations already set up show as "No change" and can't be ticked, so a preview on a set-up save shows only
  what is new.

## 0.71.0 (beta)

- **Loops take from factories fed without trains first.** When several stations supply an item, loops now take it
  first from those whose factory gets nothing by train (its own extractors), and from byproducts of factories that run
  anyway for something used on site (generators, a sink), before factories that are themselves fed by train, however
  far. A factory fed by train that ships its output only by train (a relay, such as Nitric Acid made from Nitrogen Gas
  brought by train) now asks only for the share of its inputs that loops take of its output, so the rest stays free for
  other consumers; with nothing taken it shows as idle. Wherever the factory scan isn't sure (a walk cut short, a
  platform without a setting, a train on its own timetable stopping there), nothing changes. The monitor shows each
  supplier's score and each relay's run level.
- **Manage puts a train on the nearest loop.** Pressing Manage (or `/st train manage`, or a new train managed
  automatically) starts the train on the loop of the nearest consumer it fits, by rail from where it stands, without
  moving any other train. After a round trip it is shared out like any other train.
- **Trains switching to a loop show as due.** A consumer's panels list trains given its loop that are still delivering
  their leftover cargo, instead of "No train is due here".
- **Each platform lists its own suppliers.** A Demand platform's "Supplied from" list shows only the suppliers of that
  platform, not those of every platform taking the same item; the station panel and a supplier's list show one row
  per supplier (or consumer) and item.

## 0.70.6 (beta)

- **A train's panel says when its loop brings only part of its pattern.** When no station on the rail network
  supplies one of its consumer's items, the locomotive menu now shows "Brings no Quickwire: no station on its rail
  network supplies it" (for that item) with how to fix it, instead of only the consumer's station panel and the monitor
  saying so.

## 0.70.5 (beta)

- **Push-pull trains get loops again between dead-end stations.** A consumer whose suppliers can only be reached by
  backing out of a station, such as a water shuttle between two dead-end bays, counted as having no supplier, so a
  push-pull train given to Smart Trains there stood idle with "no loop: no consumer it fits has a known need". Smart
  Trains now counts those suppliers for push-pull trains, times the round trip for them, and keeps trains with a
  locomotive at one end only off such consumers.

## 0.70.4 (beta)

- **Trains you run yourself move cargo again at Smart Trains platforms.** Since 0.70.0 a train whose timetable stop
  has no item filter (any train with your own timetable, such as a push-pull water shuttle) moved nothing at a
  platform set up in Smart Trains: it docked, waited and left empty. The game marks "any item" with a filter entry
  the check didn't recognise, so it took the stop as allowing none of the platform's items. Now such a train moves
  the platform's own items as intended. Smart Trains' own trains weren't affected.

## 0.70.3 (beta)

- **Getting into a waiting train no longer sends it off.** A train waiting at its consumer for supply, or for a free
  station on a one-track line, used to give up its wait the moment a player sat in the driver's seat, and then drove
  on as soon as they got out, without the supply it was waiting for. Now the wait holds while you sit there. It ends
  by its own rule, when you switch the autopilot on (the way to send it now), or when you drive it out of the station.

## 0.70.2 (beta)

- **`/st clear` empties every inventory in range.** In 0.70.0 and 0.70.1 it found belts but no splitters, mergers, load
  balancers or pipes: it measured distance from each building's own bounds, and in 1.0 those buildings have none. It now
  measures along belts and pipes and from each building's place. It also empties train platforms, storage containers,
  machines, generators, fluid buffers and every other building's inventory. Power shards, Somersloops, the Space
  Elevator, HUB, MAM, AWESOME Sink and Shop and portals are left alone. The `platforms` word is gone: platforms are
  always included.

## 0.70.1 (beta)

- **Platforms never move cargo the wrong way.** A Supply platform no longer takes cargo from a train, and a Demand or
  Sink platform no longer gives cargo to one, even when Freight Car Control's per-car Load or Unload (or a player)
  switches the platform's mode. In 0.70.0 the item check stepped aside there, so a forced Unload at a Supply platform
  could still dump anything onto it. Freight Car Control's Skip and Platform modes work as before.
- **`/st clear` reaches up to 1000 m** (was 500 m).

## 0.70.0 (beta)

- **Platforms only take their own items.** A Supply platform now loads only the items it is set to, and a Demand
  platform unloads only its items, whatever train docks there, managed or not. Before, a car docked at the wrong
  platform (from a bug, a leftover, or a hand-driven train) moved anything it held. That left mixed goods on platforms
  that then jammed the belts into the factory. A car holding something else keeps it; the log says so (`TRANSFER`
  lines). Sink platforms and platforms set to take any item are unchanged.
- **`/st clear <radius> [platforms] confirm`** (admin): deletes what the belts, lifts, splitters, mergers, load
  balancers and pipes within that many metres of you hold, to clear wrong goods out of a factory. Add `platforms` to
  empty freight and fluid platforms too. Without `confirm` it only counts what it would delete.

## 0.69.2 (beta)

- **The train menu and ride HUD say why a train waits.** A train waiting at its consumer, or for a free station on a
  one-track line, now shows a **Waiting** badge with the reason. For example: "Waits at Rocky Desert Encased Uranium Cell
  In 1: empty; it goes when its suppliers will have 50 % of a load for it by the time it gets there (now 0 %)". Until
  now it said "On its loop", so a waiting train looked stuck. The monitor's train list says the same.
- **Supply counts what is made on the way.** A train waiting at its consumer for supply used to count only what its
  suppliers held at that moment. On a long round it waited for half a load to be there first, then spent the whole
  trip getting there, while the cargo would have built up anyway. It now counts what each supplier's machines make
  until the train would reach them: each machine's recipe rate times its current productivity, so a stopped factory
  counts as making nothing.

## 0.69.1 (beta)

- **Fixed: trains standing at their consumer never docked again.** Since 0.67.0 a train waiting at its consumer stands
  there with its autopilot off and should dock again as the factory makes room. It never did: the game only lets a
  train dock while its autopilot drives it toward the station. So a train whose factory had room stood there for
  good, and the factory ran dry (on the IB server a coal train stood about 6 hours while the turbofuel factory it
  fed, and the power it made, ran out). Now SmartTrains has the game's autopilot dock the train where it stands, as
  if it had just arrived. If the game doesn't dock it within 10 s, or no locomotive stands at the station's stop
  point, the train goes on with its cargo instead of standing.

## 0.69.0 (beta)

- **Push-pull lines take turns.** On a stretch of track with no place to pass, such as a water line with two stations
  at each end of one track, a train now heads for a station only once that station is free: no train stands in it
  and none is on its way there. If its own station is taken it goes to another doing the same job (the other water
  station at that end), and if none is free it waits in the station it is in with its autopilot off. Trains waiting
  longer go first, so with three trains on four stations the free station walks round the line in turn. Before, two
  trains could each head for the station the other stood in, meet on the single track and stop for good.
- This only applies where the way there and back is the same track. Double track or a passing loop works as before,
  with Auto Trains or your signals keeping the trains apart. It works with or without Auto Trains.
- A line needs at least one station more than the trains on it can use. With as many trains as stations nothing can
  move; the trains wait in their stations and the log warns after 10 minutes.

## 0.68.0 (beta)

- **Trains don't flip between loops.** A train given a new loop now keeps it for at least one round trip of that loop.
  One train went from Nitric Acid to Heavy Oil Residue and back within 7 minutes.
- **The emptiest train moves.** When a consumer has more trains than it needs, the ones with the least cargo move to
  other loops and the fullest stay. A train moved while still loaded has to get rid of its cargo first, sometimes into
  a sink: that train sank almost a full car of Heavy Oil Residue.

## 0.67.0 (beta)

- **Trains wait at their consumer without staying docked.** A train waiting at its consumer, for room or for supply,
  stayed docked the whole time, so you couldn't open the train or the station's platforms. It now unloads once, then
  stands in the station with its autopilot off. When the factory has made room for at least half a car of its cargo
  (or all it has left), it docks again where it stands and unloads once more. It leaves on the same rules as before,
  and at once if another train needs the station. While docked, platforms that had room unloaded first and the rest
  only as the factory drained them, which looked like the train unloading twice; each top-up is now its own dock.

## 0.66.0 (beta)

- **When the next train comes.** The platform menu, its settings window and the station menu's SmartTrains tab now
  show the train docked there and the next one due, with how long until it arrives. A supply platform shows the next
  train that loads at that platform, so platforms of one station can differ when different loops use them. A train
  due after other stops counts those stops' travel and usual stays; one that first goes back to its consumer, where
  it may wait for supply, is shown as "after its stop at" that station. The station tab lists up to six due trains
  with what each loads or unloads there.
- **The loops behind the numbers.** A supply platform, and the station tab of any supplier, now list every loop
  taking from the station: the consumer, how many trains its loop has (and how many wait at a depot), how many car
  loads a minute it takes from here, the most its factory uses, and how far away it is. A demand platform lists where
  its items come from, in the same cards as the station's "Supplied from". A station that both consumes and supplies
  shows both.
- **Stations unloading one item name what it is for.** "Rocky Desert Nitric Acid In 1" becomes "Rocky Desert Nitric
  Acid Silica In 1": the item, then what the factory makes from it. Names change when you rename a station or run
  `/st setup all`. A custom name format gets it with the new `{for}` word (`/st setup format`).
- **The rename button says it needs a second click.** After the first click it reads "Click again: rename to ...",
  like Autodetect all platforms beside it.

## 0.65.3 (beta)

- **Fixed: trains docked when the game was saved could stay docked for good after loading.** SmartTrains read such a
  train as standing at its last pickup instead of its consumer. It never released its wait at the consumer, so a
  consumer that couldn't take all its cargo held it there through every restart. Trains that did leave were sent back
  to the station they had just left and stood on its track. SmartTrains now reads the station the train is docked at,
  and releases any wait it left on a station from before.

## 0.65.2 (beta)

- **Fixed: a factory short of one input could stall its supply chain for good.** A train waiting at its consumer
  stayed while any of its cargo still fit. A factory out of one input stops using the others, so they kept fitting a
  few at a time and the train never left to fetch the missing input. Now a train leaves its consumer once an input it
  has no more of would run out before it could be back, as soon as its suppliers hold half a load of that input. It
  takes the rest of its cargo along and unloads it on its next visit.

## 0.65.1 (beta)

- **Fixed: trains went round in circles at their consumer.** A train leaving a consumer that had no room for its
  cargo passed its pickup and headed straight back to the consumer it had just left. It docked there again at once,
  over and over, and trains sharing that consumer pushed each other out in turn. A train now never passes a pickup on
  its way back to the station it just left.

## 0.65.0 (beta)

- **Shorter loops.** A loop visits its pickups in the order that makes the whole round shortest, back to the consumer
  included. Before, it went to the pickup nearest the consumer first, then the nearest to that, which could leave a
  long drive home.
- **Trains pass pickups they don't need.** When every car that loads at a pickup already holds enough to fill its
  platform at the consumer, the train drives past that pickup. "Enough" counts what the factory can use at most
  before the train gets there. A train still holding cargo from its last round no longer stops only to top up.

## 0.64.3 (beta)

- **Fixed: a train waiting at its consumer could block trains queued behind it.** A train longer than its station
  stood with its end on a switch, and the trains that needed that switch waited for it for over an hour, holding up
  others behind them in turn. A waiting train now also leaves when another train needs any track it stands on, or a
  switch within 10 m of it.

## 0.64.2 (beta)

- **Fixed: the Monitor stayed on "Asking the server..." on a busy server.** A view came in many small parts that
  the network may drop, and one lost part lost the whole view. The parts are now sure to arrive, one view at a time,
  so the Monitor updates as fast as the connection allows.

## 0.64.1 (beta)

- **Log: stations that no train can dock at.** A station can go on counting a train as docked after that train has
  left. No other train can then dock there, and trains stand at the stop for good (two stations on a test server,
  for hours). SmartTrains now logs when this starts (`DOCKLOCK`), to find what causes it. No change to how trains run.

## 0.64.0 (beta)

- **Fixed: a train waiting for supply blocked the line.** 0.63.0 kept an empty train standing in its consumer
  station with its autopilot off. Where that station's track also carries through traffic, other trains were stuck
  behind it: on one server a single waiting train blocked others for almost 20 minutes. Trains now wait docked, the
  way the game itself holds a train at a stop, and leave the moment another train needs the station. That includes
  trains that only pass through it. Whether a train needs the station is worked out from the route the game would
  drive it, so a train held back by traffic or signals still counts.
- **No more laps with a full train.** A train whose consumer had no room for its cargo drove its whole loop again
  without loading or unloading anything, often over and over (half of all trains on one server). Now it stays docked
  at its consumer and keeps unloading as room appears. It leaves once its suppliers hold at least half a load for it,
  or as soon as another train needs the station. An emptied train waits the same way. The fleet view shows either
  as "Waiting at its consumer".
- **Fixed: trains turned back to the station they had just left.** A new loop or delivery given just after a train
  left a station could send it straight back there, so it had to find a way to turn round, through junctions other
  trains needed. A train now never starts a job at the station it just left; a loop starts at its next stop instead.
- **Fixed: trips to a Sink or a consumer the train couldn't reach from where it was.** These trains stood on the main
  line without moving until the trip was given up. Sinks and consumers are now only picked if the game can drive the
  train there from where it is, and a trip that loses its way is given up at once.

## 0.63.1 (beta)

- **Fixed: the monitor left rows out for players on a dedicated server.** With a big rail network the monitor window
  didn't fit in one network message, so the server cut its last rows (57 on one server) without saying so. It now
  comes in several small parts and shows every consumer, supplier and train. It is also only sent again when it has
  changed, instead of every second, which saves bandwidth while the window is open.

## 0.63.0 (beta)

- **No more empty laps.** A train that has unloaded at its consumer now waits there until its suppliers hold at
  least half of what it would load, counting what other trains on their way there will take. It goes at once if
  another train is heading into that station or needs to pass through it, so it never holds up a delivery. Before,
  trains often drove to a supplier with nothing to load and back: on one server almost half of all supplier visits
  loaded nothing, adding traffic to the busiest junctions. The fleet view shows such a train as "Waiting for supply".

## 0.62.0 (beta)

- **Fixed: a station whose buffer was full kept every train it had.** A train still carrying cargo stays with its
  station even when the station has more trains than it needs, and trains at a full station never come away empty,
  so none ever left (8 trains where 3 were wanted on the test server, crowding the tracks around it). Now only cargo
  of the train's own loop that its station took last time keeps it there; the extra trains go to stations short of
  trains.

## 0.61.0 (beta)

- **Sink stations.** The station menu's SmartTrains tab has **Make it a Sink station**: every cargo platform of the
  station becomes a Sink in one go (click again to confirm), and **Sink station: turn off** sets them all off again.
  Each platform's own menu still offers Sink.

## 0.60.0 (beta)

- **Sink platforms delete the cargo.** A train bringing leftover cargo to a Sink platform has it deleted from the car
  beside the platform as soon as it docks, and leaves straight away. The platform doesn't need to be connected to
  anything, and any Sink platform, freight or fluid, takes items and fluids alike, so leftover fluids finally have
  somewhere to go. The cargo still earns its AWESOME Sink points, and fluids earn what the same amount would packaged
  (1 m3 of Nitrogen Gas counts as 1 Packaged Nitrogen Gas).

## 0.59.0 (beta)

- **Fixed: leftover cargo could ride along for good.** A train holding cargo its loop doesn't carry tried each
  consumer that takes it only once, then only a Sink after each round. Fluids have no Sink, so a train could carry
  them round its loop forever with those cars doing nothing (on the test server, Heavy Oil Residue round a Sulfur
  loop for 7 days). Now it tries the consumers that take it again after every round, then a Sink, until the cargo
  is gone.
- **Fixed:** getting rid of leftovers no longer unloads cargo the train's own loop carries in that car at some other
  consumer, and never sends the train back to the station it is just pulling out of.

## 0.58.2 (beta)

- **Fixed: a train could stand for good just past a station it had left.** A train given a new loop right after
  leaving its consumer, still holding some of that cargo, was sent back to that consumer first; it was already past
  the stop point, and trains don't reverse, so it never docked (7 trains on the test server). The same happened to a
  delivery of leftovers to the consumer it had just left. Now its loop starts at the next stop (the consumer comes
  next round), and such a delivery goes to the next consumer or the Sink. Trains already standing so drive on after
  the update.

## 0.58.1 (beta)

- **Fixed: a train held up in traffic could give up its delivery.** 0.58.0 gives up a delivery the game can't drive a
  train to; it also counted the game's "long wait at signal" warning, which only means the train is waiting in
  traffic. Now only a missing path or an invalid stop counts.

## 0.58.0 (beta)

- **Fixed: a train switching loops could stop for good on its way to unload.** A train getting rid of cargo its new
  loop doesn't carry kept heading for the same station even when it couldn't get there, and stood still for hours
  in everyone's way (46 trains queued behind one on the test server). Now it gives up a delivery or Sink trip it
  can't finish (no way there, the game can't drive it there, or it takes longer than **Send leftovers to a Sink
  after**) and goes on to the next station or the Sink.
- **Log:** the 5-minute MONITOR report now has a line for every train that isn't simply on its loop: its job and for
  how long, self-driving on or off and the game's self-driving error, docked, its timetable and next stop, and the
  stations it already tried.

## 0.57.0 (beta)

- **Fixed: jams made SmartTrains send even more trains into them.** How long a trip takes was averaged over every
  trip, slow ones included, so a jam made the trips slow, the loops through it seemed to need more trains, trains
  were moved there, and each move of a loaded train made another train wander the network getting rid of its cargo.
  Now a trip's time is how long it takes on a clear way (the second fastest of the last 8 trips), and a train
  carrying cargo is never moved to another station's loop: only empty trains are.

## 0.56.0 (beta)

- **Fixed: trains switching to another loop wandered the network for days.** A train changing loops first unloads
  cargo its new loop doesn't carry. It was sent to a new station every few seconds (the nearest one changed as it
  moved), and went back to stations it had just left because they had no room. Now a delivery runs to its end, each
  station is tried once, and then the Sink.
- **Fixed: one train held up on its way to the Sink kept every other train from it.** Only one train at a time heads
  for a Sink, but now only for as long as the Sink delay (**Send leftovers to a Sink after**); after that others may
  go too.

## 0.55.9 (beta)

- **Fixed: stations unloading into storage got no trains.** Since 0.55.0 a consumer station whose belts lead only to
  storage, a sink or nothing a machine uses had no known rate, so no train was shared out to it ("rate not known").
  Its rate is now what its own belts or pipes carry out of its platforms, as that is what storage and sinks take.
  A station whose machines have no recipe yet still waits until they do. Rename or set up the station again, or wait
  for the next factory scan (5 minutes), for it to get trains.

## 0.55.8 (beta)

- The station menu fix of 0.55.7 confirmed in game; the logging builds' extra logging and the earlier attempts that
  turned out not to be the cause are taken out again.

## 0.55.7 (beta)

- **Fixed: the station menu showed the world through it** with the SmartTrains tab added, on every tab. The menu
  keeps two lists of its pages: the one it works with and the one it draws. Moving a page changes only the first, so
  the drawn one ended up with the SmartTrains page first, the Train Station page second and no Timetable page, and
  the window showed the hidden SmartTrains page. SmartTrains now rebuilds the drawn list in the menu's order whenever
  they differ.

## 0.55.6 (beta)

- **The station menu still shows the world through it with the SmartTrains tab added.** Another logging build: the
  last log showed the menu laid out in the right place but its pages never drawn; this one logs why.

## 0.55.5 (beta)

- **The station menu still shows the world through it with the SmartTrains tab added.** This build doesn't fix it
  yet: it logs the whole menu, piece by piece, each time a tab is opened, to find the part that doesn't draw.
  0.55.4's change is taken out again (the pages were never see-through themselves).

## 0.55.4 (beta)

- **Fixed: the station menu showed the world through it** from the moment it opened, on the Train Station tab too.
  Adding the SmartTrains tab makes the menu select its open page again with a fade, out of the page and into it at
  the same time, and the page ended faded out. The open page is now made fully visible again once the tab is added.
  0.55.3's page positions stay: they were wrong as well, for the SmartTrains tab itself.

## 0.55.3 (beta)

- **Fixed: the SmartTrains tab of the station menu showed an empty window.** The menu places its pages side by side
  and slides to the one you click, working out where each starts from the widths of the pages before it. The
  Timetable page measures no width until it has been opened, so the SmartTrains page was placed where the Timetable
  page starts, and the window slid to the hidden Timetable page. Pages are now placed by the width they have when
  shown. (0.55.2's taller-window cause was wrong; its narrower tab buttons stay, so all three fit.)

## 0.55.2 (beta)

- **Fixed: the station menu showed the world through it** with the SmartTrains tab added, and cut that tab's button
  off. The SmartTrains page asked for the height of everything on it, which stretched the whole window to the
  screen's height and threw the page positions off, so the window slid to an empty stretch. The page now takes the
  Train Station page's height and scrolls, as the Timetable page does, and the three tab buttons are narrowed to fit
  the window.

## 0.55.1 (beta)

- **Platform menus no longer show the last platform's numbers.** The game reuses its menus, so the rate on the
  platform card and in the platform settings could show the previous platform's figure (a 2,400/min Steel Ingot
  station's, say) until the new one's arrived; they show "-" until then. The rate's label now says it is the
  station's figure for that item ("the station uses per minute at most"), not the platform's.

## 0.55.0 (beta)

- **Trains go first to stations their consist matches.** A train serves any station whose unloading platforms each
  have one of its freight cars beside them, and still does; but when trains are shared out, each goes first to the
  station it matches best: as many freight cars as the station's pattern, and as long as the station and its
  platforms, locomotives at the front and back included (two locomotives, three cars and a reverse locomotive go to
  a station of six places with three unloading platforms where the cars stop). Trains keep their station as before,
  so only free trains move by this.
- **Power plants get their real rate.** A station unloading into generators was named and planned for its full
  belts or pipes, and its loop had no known rate at all. Now its rate is what its generators burn at their most
  (their power at their clock speed over the fuel's energy), plus the water coal generators take, within its own
  belts or pipes.
- **No rate instead of a full belt.** A station unloading into machines whose use isn't known (a new factory whose
  machines have no recipe yet, storage, sinks) was named and planned for the full capacity of its input belts: a new
  Modular Frame factory with 18 assemblers came out at 2,400/min. Now it has no rate until its machines' use is
  known, and its belts only cap a known rate.
- **Factories are scanned again every 5 minutes** instead of every 30, so a factory built or changed in steps (recipes
  set after the station) catches up quickly. Rename the station again for its name to show the new rate.

## 0.54.2 (beta)

- **Fixed: the station menu's SmartTrains tab showed the world through it** and cut its own tab button off. Its page
  now has the game's dark background, is as wide as the Timetable page, and is measured shown like the game's own
  pages, so the window slides to it.

## 0.54.1 (beta)

- **No train stops on the main line any more.** A train left without a loop drives on to its next station and stops
  there. 0.54.0 stopped a train waiting for a free Sink right where it stood; now it starts its new loop with the
  leftover cargo and tries a free Sink after each round.
- **Trains only for what the suppliers can give.** A consumer's share of trains counted its factory's most use even
  when its suppliers couldn't keep up, so the extra trains ran near empty and only added traffic. Now it gets trains
  for what its suppliers can give; the monitor shows "supply N %" when that's under 90 %.
- **Fewer reshuffles.** Trains were shared out again whenever any factory's rate changed in the third digit (32 times
  in 20 minutes on the test server), and every move costs a train at least a round. Now only when stations,
  patterns, priorities or trains change, or a rate moves by more than **Share trains out again after a rate change
  of** (new setting, 15 %).
- **Spare trains park full.** A train its factory's current use doesn't need now fills up at its suppliers first
  (going round them again, loading once per stop, skipping its factory), then waits at a free Depot Signal, and
  delivers straight away when the factory picks up. Without a free Depot Signal it keeps circulating. New setting
  **Spare trains: average a factory's use over** (5 minutes).

## 0.54.0 (beta)

- **Trains switching loops no longer queue for a Sink.** A train given another station's loop used to unload at its
  old station once and then take whatever was left straight to the nearest Sink. When ten trains switched at once on
  the test server, eight headed for the same Sink and their queue on the main line stopped about 37 trains. Now:
  - it unloads at stations that use its cargo, its old station first, then the nearest others, loading nothing;
  - only after **Send leftovers to a Sink after** (new, Mods menu, 10 minutes by default), or when no station takes
    its cargo, does it take what is left to a Sink;
  - one train per Sink at a time: with every Sink taken it keeps unloading at stations, or waits where it stands.
- **The station menu has a SmartTrains tab**, next to Train Station and Timetable, with the station's platforms,
  its loop, its priority and its suppliers. That section used to sit at the bottom of the Timetable tab.
- **Fixed: the priority buttons jumped back** after a click and needed several clicks to stick. The station's answer
  read the priority from the loop plan, which only takes the new one a moment later; it now reads the setting itself.

## 0.53.2 (beta)

- **Priority moved from the platforms to the station.** A consumer's whole pattern is one loop, so its priority is
  the station's: Low, Medium and High are on the consumer card in the station menu, and no longer on platforms.
  Priorities set on platforms in 0.53.0 or 0.53.1 aren't carried over; set them again on the station.
- **Fixed: fluid platforms never got a train.** A freight car carries items or fluid, but an empty car counted as a
  solid one, so no train fitted a fluid platform (Nitrogen Gas, Heavy Oil Residue, Nitric Acid and the mixed patterns
  stayed unserved). A train now fits wherever it has a freight car beside every unloading platform; cargo the new
  loop doesn't carry is unloaded first, as when switching patterns.

## 0.53.1 (beta)

- **The last square pieces are rounded now:** every text button (Close, Add item, Copy, Paste, Autodetect, Copy to
  the station, Settings and the rest) is a rounded SmartTrains button with an orange edge on hover, list rows
  highlight with rounded corners, and the platform Settings window and the card in the platform menu use the same
  rounded frame and title bar as the other SmartTrains panels.

## 0.53.0 (beta)

- **Platform priority is back: Low, Medium or High** on Demand platforms (platform panel, under the items; Copy,
  Paste and Copy to the station carry it). A station takes its platforms' highest priority.
  - **High:** its loop takes trains from Medium and Low loops until it has enough for its factory's full
    theoretical input (its need rounded up, as many as fit its pattern).
  - **Medium** (the default): shares what High loops leave with the other Medium loops, by need, as before.
  - **Low:** gets trains only once every Medium and High loop has its full need.
- **Monitor:** a consumer's row shows its priority when it isn't Medium, and an unserved one outranked by a higher
  priority loop says so. A row's reason now clears as soon as it gets trains, instead of at the next model update.

## 0.52.2 (beta)

- **Fixed: the ride card never showed.** It was placed off the left edge of the screen. It now sits at the top right
  while you ride a managed train.
- **Monitor: an unserved consumer says why on its row**, for example "Unserved · no train has the right cars",
  "no Water supplier" or "rate not known". A consumer no train fits lists the cars it needs in its details ("a fluid
  car beside platform 3, ...").
- **Fixed: with many consumers, the monitor lost its More buttons**, and a row without one slid out of line with the
  columns. The view used to carry every row's details and dropped them when it grew too large for one network
  message; a row's details now come from the server when you open them.

## 0.52.1 (beta)

- **Fixed: fill bars showed solid white** instead of the car's fill on a dark track.
- **Fixed: the Managed switch covered the SmartTrains title** in the locomotive menu; it is a compact switch now,
  orange while on.
- **Fixed: a car's amount ran into the next tile**; it shows whole numbers ("1,680 / 2,400 m³") and wraps inside its
  tile.

## 0.52.0 (beta)

- **Trains no longer wait at a platform.** A loop's train loads what each supplier has and unloads what fits at its
  consumer, once, then goes on. It used to stay at a supplier until its cars were full and at the consumer until they
  were empty; with several loops sharing a supplier, the trains behind queued out on the line for 20 minutes or more
  on the test server. Partly filled cars now just mean another round.
- **New setting: Wait for full cars** (Mods menu, off by default) brings back waiting for full and empty cars.
- **Monitor:** a consumer no managed train fits shows no share of the need (its share wasn't counted anyway).
- **Depot Signals are back, for spare trains.** When a factory runs well below its theoretical most (its machines on
  standby, without power or with their output backed up), its loop keeps only the trains that use needs, at least
  one, and the rest wait at the nearest free Depot Signal whose passing siding fits them. They stay on that loop and
  go back as soon as the factory picks up. Without a free depot signal they keep circulating, ready. A consumer's use
  is averaged over about five minutes, so a short stall doesn't send trains away. `/st depots` lists the depot signals.
- **New look.** Every SmartTrains panel and window is redone in one style, dark panels with FICSIT orange and the
  SmartTrains mark, with the long text lists replaced by tiles, icons and bars:
  - **Locomotive menu:** the train's state, its pattern as car tiles with fill bars (the car being loaded or unloaded
    glows), its loop as numbered stops with the next one and its arrival, and its pattern's numbers: trains on it
    against its share, rate and round trip.
  - **While you ride a managed train:** the same as a card at the top right of the screen.
  - **Station menu:** its platforms in order with role colours and item icons; for a consumer a ring of trains
    against its share, rate, round trip, share of the network and its suppliers with their travel times; for a
    supplier what it offers and what loops take.
  - **Platform menu and settings:** the role as four buttons, items as cards, the item picker as a grid of icons with
    search, and the platform's rate, loops and next train.
  - **Monitor:** tiles on every tab, consumers with their pattern as icons and a pip per train, details behind a
    toggle per row.
  - **Migration:** the same frame and colours.

## 0.50.1 (beta)

- **Test tool:** the `SmartTrains.EmptyPlatforms` server console command takes `supply` to empty only Supply
  platforms.

## 0.50.0 (beta)

A rebuild around one idea: every consumer station gets trains that carry its car pattern, looping between its
suppliers and it.

- **Loops instead of trips.** Each managed train serves one consumer station. It fills each car at a supplier of that
  car's item, waiting until the cars are full, then unloads at the consumer, waiting until they are empty, over and
  over. Its timetable repeats by itself.
- **Trains shared out by need.** A consumer's share of all managed trains follows what its factory uses at most (its
  theoretical rate from the belts and machines behind it) times how long its loop takes. With fewer trains than
  consumers, the smallest ones go unserved and the monitor says so.
- **Suppliers by rate:** each item comes from the nearest supplier with rate to spare, then the next nearest.
- **Slow, clean changes.** Trains are shared out again only when a factory's rate, a pattern or the set of trains
  changes. A train switching station delivers what it holds to its old one first, takes what had no room to a Sink
  platform, and starts its new loop empty.
- **The monitor** shows consumers, suppliers and trains of the loop plan.
- **Removed:** trip-by-trip planning and its settings (push from suppliers, several consumers or suppliers per trip,
  backhaul, top off, bottleneck priority, gap between trains, leave at once, waits, trip limits), platform targets,
  least per visit, priorities and manual rates, parking and moving parked trains, Depot Signals and dead-end depots,
  Cancel job, `/st depots`, `/st group`, `/st job` and `/st snapshot`.
- **Older saves:** the trips trains were on are dropped and each managed train gets its loop; platform roles and items
  carry over. Depot Signals in a save are left out when it loads.

## 0.43.0 (beta)

- **A train parked at a station can take the next trip that starts there.** A train sent to park at a station used
  to dock there and leave again at once. After that the game wouldn't let it dock where it stood, so when a trip
  started at that station, the parked train was sent away and another one came. Now a train driving to park stops
  in the station without docking, and a trip starting there docks it where it stands.

## 0.42.0 (beta)

- **Where a train waits is decided before it leaves, too.** When a train finished its last stop with nothing worth
  moving next, it pulled out first and only then was told where to wait; a train sent on to park elsewhere set off
  the wrong way for a moment, and with Auto Trains the trains around it were planned for that wrong way. Now, in the
  last seconds of its stop, such a train gets its parking spot (or stays where it is) while it is still docked, and a
  trip that turns up before it leaves still replaces the drive to park.

## 0.41.0 (beta)

- **The next trip is chosen as soon as a train docks at its last stop.** 0.40.0 waited until the stop's transfer was
  done, but the game sends the train off at that very moment, so on the test server 157 of 189 departures still left
  before the next trip was known. Now the next trip is chosen while the train is still loading or unloading, planned
  with what its cars will hold when the stop is over, and written behind the stop it is at. The train leaves when the
  stop is over, as before, and goes straight to the right place. What it moved at the stop is still counted when it
  leaves.

## 0.40.0 (beta)

- **Trains know where they go next before they leave a station.** A train's next trip (or where it waits) used to be
  chosen only after it had pulled out of its last stop, so for the first seconds every departure headed for the old
  timetable's next stop and was then turned round. With Auto Trains that also meant its departure was planned for the
  wrong way: on the test server a train arriving at a factory queued right where the departing train then had to go,
  and the two stood nose to nose for good. Now a stop counts as done as soon as its transfer is, the train's next leg
  is chosen while it is still docked, and only then does it leave, straight for the right place.

## 0.39.0 (beta)

- **A parked train loads where it stands.** When a train waiting in a station got a trip starting at that very
  station, it had to drive away and come back, since the game doesn't dock a train that is already standing in the
  station it heads for; another train often took its place in the meantime. Now it docks right where it stands, as you
  would with the dock button, whenever the game allows that there (it did in about half of the cases on the test
  server; the others had the train standing too far out of the platforms).

## 0.38.1 (beta)

- Log only: when a parked train has trips starting at the station it stands in, the log says whether the game would let it
  dock there where it stands (OWNSTATION line). No change to how trains run.

## 0.38.0 (beta)

- **Trains no longer queue on the line.** A train whose next station is busy now waits where it stands and leaves
  just in time to drive straight in, instead of driving off at once and waiting on the main line (where queues block
  junctions and start jams). A docked or moving train, which can't wait where it is, takes no such trip; a train
  already on a trip with cargo on board still goes and waits its turn. This replaces the rule that refused trips
  behind too many trains, so the **Most trains waiting before a station** setting is gone.

## 0.37.0 (beta)

- **Idle trains stay where they are.** A train with nothing to do now waits in the station it finished in, as long as
  that station isn't on a through line, fits the whole train, and no other train is due there within 3 minutes. Only
  then does it move, to the nearest quiet station. Before, idle trains drove off to park whenever any trip anywhere
  still had that station ahead, and were parked at suppliers, where the next trip sent them away again: on a 40-train
  server about 12 trains were always driving to a parking spot, more drives to park than trips.
- **No new trip for a train while it drives to park.** Its timetable used to be rewritten at full speed, which made Auto
  Trains brake hard and could start a jam. It gets its next trip once it stands.
- **Sinks only get cargo that isn't worth keeping.** Unloading into a Sink platform now weighs the freed car against
  what the cargo is still worth to a factory the car can reach. Coal nobody can use for an hour goes to the sink; Silica
  a factory runs short of soon stays on the train for it. The **Unwanted cargo after** setting is now only a readout.

## 0.36.7 (beta)

- **For game 1.2.5.1** (the update of 18 November 2026). That update changed how the game stores factory buildings,
  conveyors and train platforms, so the previous version read the wrong data on it. Needs SML 3.12.1, which also fixes
  the crash when joining a multiplayer game on 1.2.5.1.

## 0.36.6 (beta)

- **Leftover cargo goes to Sink platforms when no factory needs it within the hour.** Before, a train never brought
  cargo to a sink while any factory that uses the item could be reached, even when other trains already held far
  more of it than that factory uses, so a new Sink got no trains and those cars stayed full.

## 0.36.5 (beta)

- **Rename station from its factory names Sink stations.** A station whose cargo platforms are all set to Sink is
  named from its map area, e.g. "No Man's Land Sink 1", where before its name was kept. `/st setup words` takes the
  word as an optional sixth word.

## 0.36.4 (beta)

- **Fluid deliveries keep their factories supplied.** The automatic target of a platform unloading a fluid came out
  1000 times too low, so it always sat at the 10 % minimum and trains brought fluids late. The platform menu also showed
  the factory's use 1000 times too low (e.g. "uses at most 2.4 m3/min" for 2,400).

## 0.36.3 (beta)

- **Undid 0.35.8's wider pickup choice.** In VM tests it made long trips with many pickups and moved less cargo
  overall; trains again plan from their 24 best single deliveries.

## 0.36.2 (beta)

- **Drive times are right with Auto Trains from the first drive.** With Auto Trains installed, SmartTrains expected a
  drive it hadn't seen yet to take about 4 times as long as it did, so trains arrived far ahead of plan, found less
  cargo than planned and cut trips short.

## 0.36.1 (beta)

- **Better drive time estimates.** A train that stood parked for a long time counted the wait as driving time, so
  SmartTrains expected some drives to take 20 minutes or even hours. Trains then arrived far ahead of plan, found
  less cargo than planned and cut their trips short. Learned drive times now ignore time spent standing, and old
  learned times that were far too long are corrected the next time a train drives that way.

## 0.36.0 (beta)

- **Trains sharing a supplier no longer cut each other's trips short.** A train that reached a busy supplier first
  counted the cargo promised to trains arriving after it as gone, even though the factory makes that cargo in the
  meantime, so it often dropped the rest of its trip. In a VM test this happened about 40 times in 30 minutes.

## 0.35.9 (beta)

- **Trips no longer count on cargo a supplier hasn't made yet when the train gets there.** A pickup used to count on
  what a slow supplier would have made by the time the station's other bookings let the train in, often 10-15 minutes
  out. Trains drive off at once, got there early, loaded a fraction and dropped the rest of the trip. Pickups now count
  on the stock there when the train can first arrive.
- Log: each `JOB` line ends with every stop's drive time and any wait for another train's booking, and whose.

## 0.35.8 (beta)

- **Trains fill more cars for factories with several inputs.** A trip to a factory now also picks up its other
  inputs from any supplier, where before each train only looked at its 24 best single deliveries network-wide, so a
  factory's second input from farther away was often left for another train. In a VM test 107 cars per 30 minutes
  rode empty beside empty input platforms whose items were in stock.
- `SmartTrains.CheckTravel` compared SmartTrains' route from the train's last departure station with the game's
  path from where the train stood docked; both now start at the station it is docked at.

## 0.35.7 (beta)

- **Deliveries wait to empty when the factory takes the cargo quickly.** A delivery now stays docked until the train is
  empty while its factory uses the cargo fast enough to be worth the train's time, the same rule as topping off at a
  pickup, and leaves at once where the factory is slow or backed up. Fluid deliveries used to unload once and leave,
  so a Water train often drove off with water still aboard, parked, was moved out of the way and came back for the
  rest.
- Log: a `CARS` line for each trip planned says how full each car is planned to leave, and for each car left empty
  what stood beside it at the trip's station (no platform, a supply platform, a demand platform and how full it is and
  how much the suppliers hold, or docking ways that disagree), to find where train room goes unused.
- `SmartTrains.CheckTravel` also logs SmartTrains' own view of each route it disagrees with the game on: both
  stations' ends and which ends reach which, with and without the one-way signal rule.

## 0.35.6 (beta)

- **Fixed: on a dedicated server SmartTrains thought every train stood still.** It read the speed from the vehicle's
  velocity, which is 0 on a server. So a train told to park while still driving between stations parked out on the
  line where it was, a train driving to a depot signal counted as arrived as soon as it came near, and the `FLEET` line
  counted moving trains as waiting. Speed now comes from the train's own movement.

## 0.35.5 (beta)

- Log: a `FLEET` line once a minute puts every managed train in one group (moving with cargo and how full, moving empty,
  docked, waiting on a trip, going to park, parked empty, parked holding cargo), to measure where train time goes.

## 0.35.4 (beta)

- Fixed: a train exactly as long as a station's platforms counted as too long for it and was moved away from where it
  was parked (0.35.3's parking-fit rule; track lengths add up with rounding).

## 0.35.3 (beta)

- **Cargo ties a car, not the whole train.** A train holding leftovers in some cars used to take only trips for that
  cargo, even with its other cars empty; trains holding a little coal nobody could take stood idle for hours. Now only
  the cars holding cargo keep it (and skip the stops that aren't theirs, with Freight Car Control); empty cars take any
  trip.
- **Fixed: trains parked at stations shorter than themselves.** An idle train was parked at a station whose platforms
  and way in were shorter than the train, so its end stood on the next switch (IB: a one-platform station). It now
  only parks where the whole train stands before the first switch, and a train already standing somewhere too short
  moves to a station or depot signal where it fits.

## 0.35.2 (beta)

- **Fixed: trains loaded for a factory whose product had nowhere to go.** When every train platform a factory's machines
  fill is full, the machines stop and use none of their inputs; SmartTrains still forecast room for them and loaded
  trains that couldn't unload. On the IB server a Compacted Coal factory nobody took the product of kept getting Coal,
  and about 20 of 38 trains ended up holding coal they couldn't deliver, parked in other stations' way (Dune Desert's
  factories got few trains). Such a factory's inputs now count for a quarter and are forecast to drain nothing until
  its product moves again. The monitor says which ones under Supply chain.
- **Automatic targets only from theoretical rates**: what the factory uses at its most from the belt scan, else its
  machines' recipes; never the measured use, which an empty platform or a factory waiting on another input skews. A
  demand platform's readout shows that rate first ("uses at most ... /min at this station"), the measured one after.

## 0.35.1 (beta)

- **Backhaul only with full cars.** A return load is kept only if every car it loads leaves at least 90 % full. In a
  test run, backhauls were mostly small top-ups that added a docking each, and fewer deliveries arrived with every car
  full.
- Server tool `SmartTrains.CheckTravel`: compares SmartTrains' route search with the game's pathfinder for every docked
  managed train and logs where they disagree.
- The monitor shows a supply-chain weight like 0.5 as "0.5 times", not "0 times".

## 0.35.0 (beta)

- **Platform targets from the factory's own rate.** How much a demand platform keeps in stock now comes from what its
  factory uses at its most, found the same way as the rate in station names: its machines, limited by the narrowest
  belt from the unloading platforms. Measured use and the raw count of machines no longer decide it. Each consumer
  station's factory is scanned again every 30 minutes, one station at a time.
- **Fixed: station rates counted belts twice.** A platform without its item set yet counted all its belts for every item
  its machines take, so a factory's inputs looked twice as fast as they are and an output station's rate came out as if
  every machine could run (IB: a Heat Sink factory named for 1,080/min that its belts limit to 1,040/min). Its belts
  now share out over its items. Rename the station again to update a rate in its name.
- **New setting: Push from suppliers** (off by default: pull). Trips start from a supplier with full cars, which go to
  any consumers with room for them, instead of being built around a consumer that will run short.
- **New setting: Several consumers (pull) or suppliers (push) per trip** (off by default). The cars a trip's consumer
  leaves unused may serve a second consumer on the same trip: one supplier fills cars 1 and 2, another cars 3 and 4,
  and two consumers each unload theirs. In push mode, a second supplier fills the cars the first one leaves empty.
  Needs Freight Car Control.
- **Backhaul.** After a trip's last stop, a train may pick up within two minutes of it and deliver that too, so the run
  back carries cargo (often the factory's own output) instead of empty cars, when it pays.
- **Top off at the supplier.** A pickup whose supplier makes enough to fill the rest of the cars quickly waits for them
  to fill (up to **Pickup: longest wait**), when the extra cargo is worth the wait. Slow suppliers are left at once.
- **Bottleneck inputs count more.** An input for a factory whose product starved consumers elsewhere wait for counts
  once more for each of them (up to four times), so the one item gating a chain gets its train first (IB: Iron Plate
  for the Nitric Acid that Quartz and Uranium factories waited for). The monitor lists them under Supply chain.
- **Idle trains stage near work.** A parked train picks, among stations off the through lines with no work, the one
  nearest a supplier that will have a batch for a short consumer within 10 minutes, so its next trip starts sooner.
- **Settings from the Mods menu reach a dedicated server.** An admin who changes a SmartTrains setting in their Mods menu
  now changes it on the server too (other players are told only admins can). `/st set` still works.

## 0.34.7 (beta)

- **Fuller trains.** Every car load delivered now counts, not only the shortage it prevents, so trips fill their cars
  and pick up a factory's other inputs on the way when the stop pays for itself. Docking takes the same time however
  much a train brings. Before, trains often reached a factory with two of four cars loaded because its other inputs
  weren't short yet. Full platforms still limit what a car unloads.
- **Fixed: a factory's other inputs ran dry while one was missing.** The automatic target followed the measured use,
  and a factory waiting for one input uses none of the others, so their targets fell to the 10 % minimum and they
  counted as stocked. On the IB server a Heat Sink factory waiting for Aluminum Casing kept its Rubber at 10 %; the
  train that brought the casings went off for Sulfur. The target now comes from the factory's recipes whenever
  SmartTrains knows them.

## 0.34.6 (beta)

- **Fixed: factories that use an item slowly were never delivered to.** A platform's shortage was counted in car
  loads, and a slow factory's automatic target is a fraction of a car, so even an empty one never seemed worth a
  train's time. On the IB server the Nitric Acid factory's Iron Plate platform stood empty all day beside a full
  supplier, and everything behind it (Silica, Aluminum Ingot, Aluminum Casing, Heat Sinks) starved while most trains
  sat idle. An empty platform now counts at least as much as one a whole car load short.
- **Fixed: Water trains sent to the bay beside the one they stand in.** On the IB server a push-pull Water train that
  had delivered at No Man's Land Water In 2 was sent on to Water In 1, which it can only reach by way of a supply
  station; the game refused 40 times in a day, and Water In 1 starved. SmartTrains' route search said there was no
  way, but a learned trip time for the pair still counted. A pair SmartTrains finds no way between, for that kind of
  train, is now unreachable whatever was learned (learned times are shared by every train, so one learned by a
  push-pull train no longer counts for a train with one locomotive either).

## 0.34.5 (beta)

- `SmartTrains.PlaceDepotSignal auto` also logs how many branches split, meet again ahead and have a way round of
  any length, with examples, so a network without passing sidings can be told from a search that misses them.

## 0.34.4 (beta)

- Server tool for test saves: `SmartTrains.PlaceDepotSignal auto <count> [min length m]` finds passing sidings across
  the network that fit the longest train and are the longer way round their loop (so through trains take the other
  branch), and builds a depot signal on each, longest first.

## 0.34.3 (beta)

- **Fixed: idle trains were sent to park at stations they can't reach.** A station a train with one locomotive can
  only reach by backing out counted as reachable, so trains were sent there to park and stood with "Signals are making
  the next Stop unreachable" (IB server: Train Station 108-110). Only trains with a locomotive at each end may plan
  routes that back out of a station now.
- **Fixed: push-pull trains sent to a station the game can't drive them to.** When SmartTrains' route search found no
  way, Auto Trains' travel time still counted for push-pull trains, so a train in one dead-end bay was sent to the bay
  next to it and stood with "station unreachable" before giving up on it (VM: No Man's Land Water In 2 to In 1, every
  run). SmartTrains' "no way" now holds for every train; its search already counts both ways round for push-pull.
- The `DEPOTS` log line also says when no depot signal is built (it stayed silent then).
- Server tool for test saves: `SmartTrains.PlaceDepotSignal X Y Z [radius m]` builds a depot signal on the track joint
  nearest to a point that makes a usable parking spot.

## 0.34.2 (beta)

- The log lists every depot signal and whether trains can park there (`DEPOTS` line, when anything changes):
  where it is, "ready" with its length, which train stands there, or why it can't be used. Idle trains hadn't used
  depot signals since 0.22.0 on the IB save, and the log didn't say why.

## 0.34.1 (beta)

- **Routes respect one-way signals.** SmartTrains' own route search (travel times, dead ends, through stations)
  ignored signals, so on a signalled network without Auto Trains it could count routes trains can't drive. It now
  follows the game's one-way rule.

## 0.34.0 (beta)

- **Idle trains no longer park on through lines.** SmartTrains now knows which stations other trains drive through
  (stations whose track lies on the shortest way between two other stations) and never parks an idle train in one; a
  train already parked there is moved off. In the VM tests every train Auto Trains reported as blocking traffic was
  a SmartTrains train parked on a through line.

## 0.33.3 (beta)

- New server console command `SmartTrains.EmptyPlatforms`: deletes everything in every freight and fluid platform, for
  making test saves where stations wait for trains. Nothing else changes.

## 0.33.2 (beta)

- **Cargo on idle trains counts as stock on its way.** Trains waiting with full cars now count towards the consumers
  of what they carry, so SmartTrains stops loading more trains for a factory that idle trains can already supply. In
  the VM test from the IB save, a dozen trains stood full of Coal and Sulfur for two full consumers while more were
  sent to load Coal.

## 0.33.1 (beta)

- **Fixed: trains holding leftovers stood idle (0.33.0).** A train that has to empty its cars now counts every load it
  unloads as worth the trip, so it delivers leftovers to any consumer or Sink platform with room. In 0.33.0 those
  trips almost never looked worth it: on the IB server 33 of 38 trains stood idle holding cargo, and trips fell from
  about 22 to 6 per 10 minutes.
- **Fixed: a managed train with its autopilot off blocked the line.** After a server restart one train with a job
  stood 25 minutes on a through line with autopilot off, and 12 trains queued behind it. SmartTrains now switches
  autopilot back on for a managed train with a job, unless it is held, parked or driven by a player (AUTOPILOT line
  in the log).

## 0.33.0 (beta)

- **One rule for train groups: cargo decides.** A train holding cargo keeps its car pattern: it takes trips its cars
  line up with, and when there is none it only delivers what it holds, loading nothing, until it is empty. An empty
  train has no group and takes the best trip anywhere, going first to stations no train serves. This replaces four
  rules that had piled up since 0.26.0 (the 5-minute idle clock, patterns no station takes, spare trains, busy
  stations keeping a group) and kept causing each other's bugs. Expect trains to move between factories much more
  freely; a train never carries one factory's leftovers to another.
- Cargo nothing has delivered for **Unwanted cargo after** minutes may now go to a Sink platform even while a
  consumer of it exists (the setting used to be for display only).
- The log lists which stations count as dead ends (`DEAD ENDS`), and the notes no longer blame dead-end stations for
  the 0.31.0 stall: a parked train holds any station with no waiting room.

## 0.32.0 (beta)

- **A train never changes group while it holds cargo.** When it may change group it first only delivers what it
  holds to consumer stations, loading nothing, until its cars are empty; then it changes. Platforms fill cars past
  what was planned, so trains often carry leftovers: fine inside their group, but after a group change those
  leftovers lined up nowhere and trains stood idle with them (six on the IB save). If nothing takes the cargo, the
  idle note of the train says so: build a consumer or a Sink platform for it.
- **Idle trains park at stations with no work first** (outputs nobody demands, stations without SmartTrains
  platforms), then the nearest, so they are seldom in the way of a trip.

## 0.31.1 (beta)

- **Fixed: a train parked in the station its next trip starts at stayed stuck.** A train can't dock where it already
  stands, so such trips were rejected again and again ("first stop is the station the train stands in"). It now parks
  elsewhere and comes back for the trip.

## 0.31.0 (beta)

- **Fixed: the network stalled with most trains parked in stations.** A parked train holds its station, and a trip
  that would reach a station with no waiting room while it is held was rejected for that ("would wait before ... behind 1 trains"), so no
  job ever needed the station and the parked train was never moved out. With many idle trains and few depot signals
  nearly every station ended up held this way (IB save: 32 of 38 trains idle, suppliers full, consumers starved). Now
  a station a trip is kept from by a parked train counts as needed, and that train is moved out (WANTED lines in the
  log).
- **Fixed: trains kept a group they had nothing to do in** because queue rejections from setting the train up counted
  as its own group's work (0.28.0).
- **The platform readout says why no job follows**: where it said "free trains fit ... a job should follow" for a
  station that got none, it now shows why the last train tried got no trip.
- The network monitor no longer prints absurd "minutes to fill" for an item whose supply makes next to nothing.
- Depot signals still matter: trains with nothing to do park in stations when no depot signal is free, and are moved
  whenever a trip wants their station. A siding with a depot signal per idle train avoids that shuffling.

## 0.30.0 (beta)

- **Automatic demand targets.** A demand platform is now kept stocked with enough to last until a train can bring more:
  how fast its factory uses the item, times the time a train needs to come from the nearest supplier and back, with a
  margin (between 10 % and 90 % of the platform). A fixed 50 % meant very different things per item: a big, slowly
  used stack (Silica at the IB High-Speed Connector factory) counted as short with 15 minutes left and pulled trains
  into detours, while a fast one (its Copper) counted only when nearly gone. Targets left at the old default 50 % become
  automatic when the save loads; targets you set to anything else stay. The platform menu shows "automatic" and steps
  below 10 % back to it; `/st platform demand <item> target auto` does the same.

## 0.29.0 (beta)

- **Trips no longer detour for items a station won't need before the next train.** A delivery was valued by the
  shortfall it prevents over a whole hour, as if no other train would come, so trains topped up slow items on the
  way: on the IB save a High-Speed Connector trip went Copper -> Caterium -> Silica with the Caterium platform still
  well stocked, delaying the copper the factory was short of. A delivery now counts only what it prevents until
  another train could bring the item (one more trip like it, at least 10 minutes), so slow items get a stop when they
  are close to running short, and the main item comes straight.

## 0.28.0 (beta)

- **Fixed: trains left their group when a supplier was busy.** A train whose trips were turned away because other
  trains already waited at a supplier counted that as "nothing to do" and, after 5 minutes, moved to another group,
  often leaving a starved station with no train at all (IB save: Dune Desert High-Speed Connector In 1 lost its only
  train while Grass Fields Copper Ingot Out 1 was busy). Work turned away by a queue now keeps the train in its group;
  it tries again at the next dispatch round.

## 0.27.0 (beta)

- **Spare trains move to starved stations at once.** A train that finishes its work empty, finds nothing to do in its
  own car pattern, and shares that pattern with another train no longer waits 5 minutes: it changes group straight
  away, but only to a consumer station no train serves. The last train of a group stays with it, so groups don't run
  dry and trains don't hop between groups every trip.

## 0.26.0 (beta)

- **Fixed: a train whose car pattern no station takes any more waited 5 minutes for nothing.** Changing a station's
  platforms (as on the IB save while setting up Dune Desert Computer In 1) can leave trains with a pattern that no
  consumer lines up with; their trips were dropped and they sat idle until the 5-minute group change. Such a train now
  changes group at once.
- **Fixed: the platform readout promised a job no train could take.** "19 free trains fit; a job should follow"
  counted trains whose car patterns belong to other stations. It now counts only trains that can come (open, free to
  change group, or with a pattern that lines up here) and otherwise says that one will take this station's pattern
  after 5 minutes without work in its own.

## 0.25.0 (beta)

- **Autodetect tells platforms apart by the machine input their belts go to.** Platforms feeding the same machines
  through separate balancers, one per ingredient, now get different items: the lane with the most belts gets the most
  used item, and a lane with a platform set up already gives its item to the rest of the lane. On the IB save Dune
  Desert Computer In 1 (three platforms into the assemblers' first input, one into the second) got Circuit Board,
  Crystal Oscillator, Circuit Board, Crystal Oscillator; it now gets three Circuit Board platforms and one Crystal
  Oscillator. Use Autodetect all platforms there (or on the platforms you cleared) to set them.
- **Copy and Paste in the platform menu**, under Open SmartTrains settings: no need to open the settings window to
  copy one platform's settings onto another.

## 0.24.0 (beta)

- **Station rates count the narrowest belts on the way to the machines**, not only the belts out of the platforms.
  Four belts out of the platforms merged onto two Mk5 belts carry 1,560/min, not 3,120: on the IB save Dune Desert
  Circuit Board Out 1 was named 945 where its copper lets 874 run (8.3 of its 9 layers). The set-up readout names the
  limit, e.g. "Copper Ingot: 2 belts at 780/min on the way from Train Station 119". Use Rename from factory (or
  `/st setup all`) to update existing names.
- **New setting: Factory scan depth** (buildings and belt segments, default 50,000, up to 500,000): how far set-up,
  Autodetect and rates follow a factory. The set-up notes say when a scan stopped early.
- **Fixed: the station menu's Autodetect all / Rename bar** ran past the menu's right edge with a long name, and its
  result message covered the menu below. The buttons now share the width under the name and shorten their text
  (full text on hover); Autodetect all shows its result on the button.

## 0.23.0 (beta)

- **Starved stations get trains: a train choosing a pattern goes to stations no train serves first.** A new train,
  or one changing group after 5 minutes without work, used to take whichever trip scored best, so a small, far
  consumer lost every time to big, near ones. On the IB save Dune Desert Crystal Oscillator In 1 got no Rubber for
  hours, and a newly built train took a Uranium pattern instead. Now such a train first tries consumer stations no
  train is on a trip for and none had a trip in the last 10 minutes; only if none of them has work does it take the
  best trip anywhere.
- **Autodetect all platforms** in the station menu (next to Rename from factory): Autodetect for every platform of
  the station at once. Click twice, since it also redoes platforms set up already.

## 0.22.3 (beta)

- **Fixed: a parked train moved back and forth between two stations every 45 s** (0.22.2; on the IB save between
  Dune Desert Crystal Oscillator In 1 and Out 1, through a roundabout, keeping both stations busy so the factory got no
  deliveries). "Parked trains give way" counted the train's own parking station as needed by someone else, so it
  always had to make room for itself.

## 0.22.2 (beta)

Fixes for the gridlock on the IB save (from about 14:00, down from about 200 finished jobs an hour to about 30):

- **An idle train no longer parks in a station that trips are heading for.** A train that had just finished a
  one-stop delivery and found nothing to do drove back to the stop it had just left, the consumer, and parked inside
  it; the next delivery then waited at the door, standing on the parked train's way out (Dune Desert Crystal
  Oscillator In 1, Southern Forest Nitric Acid In 1, No Man's Land Coal In 1). Now an idle train parks where it stands
  only in a station no train needs; otherwise it drives to the nearest station no train needs (after trying a depot
  signal) and parks there.
- **Trains waiting at the door of a station a parked train can't leave now go elsewhere.** Their trips used to be
  re-planned only with deliveries to that same station, so they came straight back. Now those trips end, the station
  takes no new trips for a minute, and the trains get a trip elsewhere or park out of the way, which clears the way
  out.
- **A parked train whose way out is blocked tries the next way out** (the next parking station) instead of the same
  one every few seconds, and logs it once; with every way blocked it says so once and waits. On the IB save one train
  logged "moving it" 1,811 times in under two hours.
- A trip to a station that turns out unreachable ends the same way (it used to be re-planned only for that station).
- **A parked train out on the line gives way too** when Auto Trains reports a train waiting for it (only trains parked
  in a station did).
- **A train still moving is never stopped where it is to park** (Auto Trains plans the others around it as driven):
  with no station free of trains, it drives to the nearest other station.

## 0.22.1 (beta)

- **"In" stations unloading several items get no rate in their name.** The set-up named them after the factory's
  product and showed the product's rate (e.g. "Grass Fields Modular Frame In 1 (288)"), which isn't what the station
  takes in. A station unloading one item still shows how much of it the factory uses; "Out" and mixed stations keep
  their rates. Rename a station again (or `/st setup all`) to update its name.

## 0.22.0 (beta)

- **Trains really drive to depot signals now.** Until now SmartTrains emptied a train's timetable and gave the game a
  path to the signal, but the game ignores such a path unless the train is in its follow-path state: it flagged "no
  timetable", and Auto Trains didn't manage the train either. On the IB save most depot-bound trains stood on the main
  line: 27 sent in an hour, 2 arrived, the network went from 85 % of its trains moving to about 20 %, and Auto Trains
  deadlocked.
  - **With Auto Trains** (1.4.15 or later, its new drive-to API) Auto Trains plans and drives the trip like any other
    and stops the train at its spot.
  - **Without Auto Trains** the train follows the path in the game's follow-path state, along your signals, and the
    signal it stops before (the depot signal, or the far-end signal of a dead end) shows red while it parks there.
    The siding rules for networks without Auto Trains are back: an entry signal after the siding's switch, and a
    signal facing in at a dead end's far end.
  - A train is parked once it has arrived. If there's no way there, that depot signal isn't offered to the train for
    10 minutes.

## 0.21.1 (beta)

- **Fixed: idle trains on their way to a depot signal were sent there again every dispatch round** (every few
  seconds). Each time their timetable was emptied (the game's "no timetable" warning flashed) and their path replaced,
  so they kept stalling on the line and held other trains up. A train already on its way with its path is now left
  alone until it parks or gets a trip. (Trains do drive to depot signals and park there: seen on the IB save.)

## 0.21.0 (beta)

- **Several trains per depot siding.** Depot signals one after another along a long siding make several parking spots.
  Trains fill the spot furthest in first, and a parked train only takes a job once the spots on its way out are empty
  (its status says which train it waits for). Which spots are taken is worked out from where trains stand, so it holds
  after a restart.
- **Dead-end depots (trains back out).** A depot signal at the entrance of a dead-end siding, facing in, makes it a
  depot for trains with a locomotive at each end: they drive in to the end and leave backwards. Chains work there too
  (deepest spot first, the one nearest the entrance leaves first). Without Auto Trains, a second signal at the track
  end, facing out, is needed. New Mods menu setting **Dead-end depots (trains back out)**, on by default.
- A depot-bound train is parked once it stands near where its front should stop, rather than near the signal.

## 0.20.1 (beta)

- **Depot signals no longer need an entry signal with Auto Trains.** The siding now runs back from the depot signal to
  its switch; on a network without signals every depot signal said "not usable: a switch lies between it and the
  signal before it". Without Auto Trains an entry signal after the switch is still needed (the game's own blocks would
  otherwise put a parked train in the main line's block). The game's "Signal loops into itself" warning on a depot
  signal doesn't matter with Auto Trains.

## 0.20.0 (beta)

- **Car patterns work with sushi platforms.** A car's part of the pattern is now a set of items: beside a platform
  taking iron and coal it is "iron + coal", and it carries both (loaded together, or at different stops). A station
  lines up when the platform beside each car takes exactly that car's items; a platform taking only iron is another
  group. Cargo lines up when everything in the car is in its set. `/st patterns` shows sets as "Iron Plate + Coal".
- Trains start with an open pattern after updating (0.18.0's one-item patterns aren't read any more) and take their
  sets from their first trips.
- Fixed in the trip planner: a car offered several items at one stop that filled up on the first counted the others
  as loaded and never delivered, so the car skipped the stop entirely.

## 0.19.2 (beta)

- **Fixed: placing a depot signal crashed the server** (and would have crashed every client that saw it). The settings
  copied from the vanilla Block Signal at startup only reached the depot signal's class defaults, not the signals
  built from it; each new depot signal now takes them as it's created.

## 0.19.1 (beta)

- **Fixed: equipping the depot signal crashed the game.** Its left/right-handed mesh data wasn't copied from the
  vanilla Block Signal, and the build gun's hologram read it as soon as it appeared.
- **The depot signal unlocks with the Block Signal**, next to it in the build menu (Vehicles). It was an AWESOME Shop
  item in 0.17.0 and 0.18.0; saves that have block signals get it within seconds of loading.

## 0.19.0 (beta)

- **Station depots are gone; depot signals replace them.** The station menu has no depot switch any more (the bar
  under the station's name is just **Rename from factory...**), and `/st station depot` is gone. Idle managed trains
  park at the nearest free depot signal whose siding fits them, else where they stopped. A parked train in a station
  a trip needs moves to a free depot signal, else to the nearest station no trip needs. Stations switched to depot in
  older saves simply stop being depots.
- **Platforms keep the item they hold.** Autodetect, the station set-up and the migration now always give a platform
  the item or fluid it holds (the one it holds most of); the belt and pipe trace only picks the item for an empty
  platform. Before, the trace won whenever it found machines that don't use the held item. Where they disagree, the
  preview notes it ("holds X; its machines take Y"), so a stray item from an old wrong delivery is easy to spot.
- Platforms that already have a role are still left as they are (Autodetect in a platform's own menu redoes that
  platform).

## 0.18.0 (beta)

**Car patterns: a car only ever carries its one item.** On the IB save trains still came out mixed after `/st emptycars
all confirm`: every trip was planned for one consumer, but a platform fills a car to the brim, not to the planned
amount. The consumer only took what it had room for, and the rest rode along on the train's next trip for another
factory (e.g. 10,000 Concrete left in a car after a Steel Pipe factory took 6,000, then a Coal trip).

- Each managed train keeps a **pattern**, the item per freight car, and only serves consumer stations whose
  unloading platforms line up with it. Stations with the same pattern share trains; a station with fewer platforms
  only lines up with the front of the train.
- A trip only loads a car with its pattern item. A car beside a platform that would fill it with another item skips
  the stop (Freight Car Control), or the trip isn't used.
- Leftovers that line up stay on board; the car takes less next time.
- New trains (and every train after updating) start open and take their pattern from their first trips.
- **Changing group:** after 5 minutes with nothing to do in its pattern, a train may serve a consumer of another
  pattern. If cargo on board doesn't line up there, it first unloads those cars, at consumers of the cargo or else at
  a sink platform; cars that line up keep their cargo. Trains carrying mixed cargo from before do this first.
- A trip's name follows its re-plans (it kept the first plan's items before).
- `/st patterns` lists the train groups and each consumer station's platforms in order; the train's status line shows
  its pattern.
- Removed: "cargo on board first" from 0.16.0 (patterns make it unnecessary).

## 0.17.0 (beta)

- **Depot signals (new, not yet tried in game).** A **Depot Signal** (AWESOME Shop, SmartTrains Depot Signal, 1
  coupon; built like a Block Signal, same look, same cost, next to it in the build menu) marks the siding behind it as
  a depot. A managed train with nothing to do drives onto the nearest free depot siding that fits it and waits at the
  signal; it leaves as soon as it gets a trip. No station needed.
  - The siding is checked: from the signal back to the siding's entry signal there must be no switch and no station,
    and it must be longer than the train plus 8 m. Look at a depot signal to see "ready, 312 m of siding (fits trains
    up to 304 m)" or why it can't be used. `/st depots` lists them all.
  - Only passing sidings for now (an entry signal after the switch, the depot signal at the exit); dead-end sidings
    aren't supported yet.
  - Station depots still work; trains use depot signals first. They'll go once depot signals have proved themselves.
- **Hold / Resume and Cancel job** in the locomotive menu of a managed train (also `/st train hold|resume|canceljob`).
  A held train stops (autopilot off) and gets no new trips until Resume, which carries on with its job. Cancel job
  ends its job; it gets a new trip at the next dispatch round, or parks.
- **Manage new trains** (Mods menu, off by default): a new train with freight cars and no timetable is managed 30 s
  after its cars last changed. Trains with a timetable of their own, kept vanilla or switched off are left alone.
- **Notice when other train mods are installed:** DynamicTimeTable, Dynamic Train Routes and RailDispatch also steer
  trains; a chat line after loading names them and what they do to managed trains (and the log too).

## 0.16.0 (beta)

- **The migration and station set-up leave platforms that are already set up alone.** A platform with a SmartTrains
  role keeps it; the preview shows it as "set up". On the IB save the migration had set the four Encased Uranium
  Cell platforms of a Uranium Fuel Rod station to Rotor, EM Control Rod and Crystal Oscillator. Autodetect in a
  platform's own menu still sets that platform afresh.
- **Items a factory makes for itself are no train input.** When the machines a station feeds get an item from the
  factory's own machines or resource nodes as fast as they use it, its unloading platforms aren't given that item.
  A Rocket Fuel plant that makes its own Fuel kept two Nitrogen Gas platforms as Fuel before.
- **Several input stations of one factory share items out together, by rate.** Platforms (of any of the factory's
  stations) feeding the same machines get items in proportion to car loads per minute: a fast input such as Encased
  Uranium Cell (1,440/min) gets several platforms, slower ones one each. Platforms set up before, and platforms that
  hold one of the items, count as they are.
- **A train with cargo on board delivers it first.** When a platform took less than planned (it was full), the rest
  stayed on board and the train's next trip, for another factory, loaded beside it, so trains carried cargo for
  several factories at once. Now such a train first goes to a consumer of its cargo and only then takes other work,
  unless no consumer needs that cargo now.
- **`/st emptycars` ends the trains' jobs.** An emptied train used to keep its trip (and its consumer) and was only
  re-planned, so it kept heading for the same factory with nothing on board. Now its job ends and the next dispatch
  round gives it a new trip, or it parks.

## 0.15.3 (beta)

- **Migration window: apply names, platforms or both.** The toolbar button that was Rename stations on/off now says
  what Apply sets and cycles on click: **platforms only**, **platforms and names**, **names only**. Names only renames
  the ticked stations and leaves their platforms as they are. The New name column shows while names are included.
  Chat: `/st migrate apply all namesonly`.
- **Fixed: the station menu's depot and rename buttons ran off the menu** and their preview text covered the power
  graph (0.15.1, 0.15.2). They are now one row under the station's name, **SmartTrains depot** and **Rename from
  factory...**; the first click shows the new name on the button ("Rename to: ..."), the second renames. A name that
  wouldn't change says "Name is up to date" instead of asking to confirm.

## 0.15.2 (beta)

- **Migration window tidied up.** One toolbar instead of three rows: Preview, Apply ticked, Undo, **Rename stations
  on/off**, and (with beta tools) Test copy and Backup. Three tabs: **Stations**, Trains and Result; the Overview tab
  is gone (the tab names carry the counts, and the "To check" filter lists what needs a look).
- **New name column:** while Rename stations is on, the Stations tab shows each station's new name next to its
  current one ("stays" when it keeps its name, "..." while names are still being worked out). The table has column
  headings, and clicking a station opens its platforms (the separate [+] column and "Close all" are gone).

## 0.15.1 (beta)

- **Fixed: Autodetect could swap a factory's inputs between its platforms.** Where the belts of several platforms
  reach the same machines (a factory with several inputs), each platform got one of the machines' items in turn, not
  the one it carries: at MF Resource SNK the platform full of Reinforced Iron Plate became Steel Pipe and the one full
  of Steel Pipe became Reinforced Iron Plate. Of the items its machines use or make, a platform now takes the one it
  already holds; only an empty platform gets one shared out.
- **Rename station from its factory** is now under the station's name on the station menu's first tab, next to the
  depot switch. It used to be in a part of the menu that didn't show.
- **Removed: Autodetect all platforms** from the station menu. Set platforms one at a time with **Autodetect** in
  each platform's menu. `/st setup` and the migration still set every platform.

## 0.15.0 (beta)

**The migration tool is the station set-up for every station, plus the trains.** Only the platforms' roles and items
and the trains to manage need migrating, and the station set-up does the platforms better.

- The preview sets every station's platforms as **Autodetect** does (direction from the belts and pipes, items from
  the machines they reach), names them if **Rename stations** is on, and ticks every train that can dock.
- Removed from the migration: DynamicTimeTable group reading (and "dedicated" trains kept vanilla), items from
  timetable filters and train routes, editing platforms by hand in the window, the trace limit and "every traced
  item" options. Change a platform afterwards in its own menu.
- Undo puts back platforms, station names and managed trains, as before.

## 0.14.0 (beta)

- **Fixed: the migration preview froze the server** for about 18 s per click on a large save (the station names of
  0.11.0 were all worked out in one go), and nothing else, platform menus included, was answered meanwhile ("Waiting
  for the server"). The preview now comes at once and the names follow a few stations at a time; the window shows them
  when they are ready. The Preview button ignores clicks while a preview is on its way. `/st setup all` works the
  same way.
- **Station menu:** two buttons instead of Show set-up / Apply: **Rename station from its factory...** and
  **Autodetect all platforms...**. Each shows what it would do; click it again to do it.
- **Platform menu:** **Autodetect from its belts and pipes** sets that platform's role and item from what it is
  connected to, at once.
- Server console: `SmartTrains.MigratePreview` runs the migration preview (for tests on a dedicated server).
- **Much faster station analysis:** the walk through a factory now visits each belt and building once. Naming all
  112 stations of a large save takes about 3 s instead of 30, and the slowest station 0.2 s instead of 15.
- **No background traces any more.** Platforms remember the machines their belts and pipes reached when they were
  set up (Autodetect, station set-up or the migration), saved with the world, and their recipe rates come from those.
  After rebuilding a factory, press Autodetect again. A save from before 0.14.0 has its platforms traced once after
  loading, a few at a time.
  The "belts now carry something else" hint of 0.11.0 is gone with the background trace.

## 0.13.0 (beta)

**Item groups as a dispatcher are gone.** Consumer-anchored trips (0.12.0) delivered more, so the old way is removed.

- Removed: home groups, lending, **Stay in its home group** (locomotive menu and `/st train stay`), per-item train
  limits (`/st group <item> trains`) and the **Item groups (0.10 dispatcher)** setting. Saved homes and limits are
  dropped on load.
- `/st group` and the monitor's **Groups** tab stay as a readout: each item's routes in the flow plan, the trains
  they need, the trains moving it now, and whether it is short of trains.

## 0.12.0 (beta)

**Every trip is built around one consumer.** Like a DynamicTimeTable group per factory, made automatic.

- A free train looks at each consumer station it can deliver to, fills the cars that line up with that station's
  unloading platforms from the suppliers that pay best, and unloads there. A factory with several inputs gets one
  gathering trip (car 1 iron, car 2 wire...) in its platform order; a one-item consumer gets a plain shuttle trip.
- The train runs the trip worth the most per second. Trains whose cars line up better, and trains nearby, win by
  themselves: no home groups, no lending.
- After each stop the rest is planned again, but only deliveries to the trip's consumer are added. Cargo for
  somewhere else stays on board and goes on the next trip.
- **Item groups (0.10 dispatcher)** in the Mods menu switches back, for comparison. It will be removed.
- On a copy of a large save (26 trains), 20 minutes from the same start: about 19 % more car loads delivered than
  with item groups, full or emptied trains, in more and shorter trips.
- Server console: `SmartTrains.EmptyCars` empties every managed train (as `/st emptycars all confirm`), for tests.

## 0.11.0 (beta)

**Station set-up from the factory.** Build a station and its platforms, connect them, and let SmartTrains set it up.

- **Show set-up** in the station menu: per platform a role from what is attached (belts or pipes only into it: it
  loads; only out of it: it unloads; nothing: off) and its item from the machines its belts and pipes reach (one per
  platform; platforms serving the same machines share the items out). Then a name from what the factory makes, the
  map area it stands in, a number and its most per minute, e.g. "Grass Fields Modular Frame In 1 (288)".
- **The rate** is the factory's theoretical most with trains bringing all it needs, limited by the weakest link apart
  from the trains: usually the belts out of an unloading platform (two Mk5 belts of plastic into an AI Limiter
  factory fix its output), else the machines (clock speed and somersloop boost counted, miners and wells at their node
  purity). Byproducts such as empty canisters feed the recipes that need them. The readout says which link limits.
- **Names:** a station that loads is named by what it loads; a station unloading one item by that item and how much
  of it the factory can use ("Southern Forest Heavy Oil Residue In 1 (600)"); a station unloading several items by
  what the factory makes. Two stations loading from one factory each get their share.
- On a copy of a large save, 33 of the 52 stations whose names carried a rate got the same rate within 10 %; most of
  the others were labelled with their belts' capacity rather than what their machines make.
- **Apply set-up** sets it up as shown; **Apply, keep the station's name** only sets the platforms. Nothing changes
  until you click.
- `/st setup [apply] [keepname]` does the same in chat, `/st setup all [apply]` for every station, with a report.
  `/st setup format` and `/st setup words` choose how names look (for example `SRC`, `RSC`, `SNK`), per world.
- **Migration window:** the preview shows each station's new name, and **Rename stations** renames the ticked
  stations when applying. Undo puts the names back.
- **Hint:** when a platform's belts or pipes now carry something else than it is set to (a new recipe or belt), its
  readout and the station menu say so.
- The connection trace now stops at other train platforms instead of walking through them.
- **Recipe rates count production boost** (somersloops): a boosted machine makes twice as much, so a full supplier
  behind boosted machines offers twice the recipe rate in the flow plan (it counted the plain recipe before).

## 0.10.2 (beta)

- **Fixed: the monitor window could lose rows on a big network.** The view sent to a player's game is trimmed to fit
  one network message, but the Groups tab (like the Services tab before it) wasn't counted, so the view could be
  larger than measured while other tabs lost rows. On the IB server 25 rows were left out. The Groups tab is now
  counted and trimmed like the others: details of its least urgent groups go first, short groups stay.

## 0.10.1 (beta)

- **Fixed: on a big network no train got a trip.** Each dispatch round set up every free train first (listing and
  scoring all its moves, a few ms each), and on the IB save that used the round's planning time (25 ms) before any
  train was planned, so every round ended with nothing. Trains are now set up only when their turn comes, the train
  that waited longest for a turn goes first, and every round plans at least one train with planning time of its own.

## 0.10.0 (beta)

**Services are replaced by item groups.** Trains no longer belong to fixed loops; they take work as it comes up.

- **Item groups:** every item the plan moves is a group of its suppliers and consumers, and a new station joins its
  item's group by itself. Each managed train gets a **home group** its cars fit, shared out by what the groups need.
  With too few trains every group gets its share, and spare trains spread the same way.
- **Trips:** a free train takes its home group's work first and may add other work on the way (another item for the
  same factory, a load back instead of running empty). When its group has nothing to move, it is **lent** to whatever
  is worth running elsewhere (log `LEND`). Only with nothing anywhere does it park.
- **Fixed: "short of trains" with trains waiting at the depot.** A service owned its trains, so a service train
  with nothing to move on its loop parked while other services were short. On the IB save the monitor called 25
  trains 11 to 18 short while service trains stood at Train Station 114 to 118. A group is now short only while it
  lacks trains and no train that fits it is idle: idle trains that fit mean too little to move, not too few trains.
- **Steadier:** a group's need is smoothed over flow plans, and trains keep their homes while their group still
  wants them. Needs that swung from 6.6 trains to 0.2 between plans used to send trains across the map and back.
- **Monitor:** the Services tab is now **Groups**: home trains and trains needed, trains working on it now (home or
  lent), routes, and what each home train does. The Overview shows the groups short of trains, or says the idle
  trains have nothing they fit to move.
- **Commands:** `/st group` lists the groups, `/st group <item>` shows one, and `/st group <item> trains <least>
  <most>` sets limits (saved per item, so they survive re-planning). `/st train stay on|off` keeps a train's home
  group. The locomotive menu's **Stay in its home group** replaces **Stay in this service**.
- **Removed:** service loops, spacing and loop locks (`/st service`), **Keep out of services** (switch a train's
  management off instead), and code left from earlier versions: the roster and shuttles, platform requests (their
  hidden button too), repeat and loop jobs, the unused horizon search and train assignment, and the conversions for
  saves from 0.6.8 and older.
- **Saves:** services, their settings and train service flags from 0.9.x are dropped; groups form from the first flow
  plan after loading (about 30 s). Saves from 0.6.8 or older should be loaded once in 0.9.5 first.

## 0.9.5 (beta)

- **Fixed: a service train clearing other cargo could be sent off on unrelated trips.** A train joining a service first
  delivers (or dumps) cargo that isn't the service's. When that trip was planned again from scratch, for example
  because another train needed its station, it was planned like any free train's and picked up new work: on the IB
  save, one drop became a 5-stop nitrogen and sulfur trip. It now stays deliveries-only, as it was planned, and its
  timetable is rewritten less often (each rewrite makes Auto Trains plan the train again).

- **Fixed: a train standing in a station could be given that station as its next stop, and then stood there for
  good.** The game doesn't dock a train that is already in the station, so it waited "at its goal" and held the
  station track. On the IB save four trains queued behind one for up to 12 minutes. A train counted as being at a
  station only while docked or just after leaving; now any vehicle on the station's or its platforms' tracks counts.

## 0.9.4 (beta)

- **Services whose flows dip keep their loop.** A service used to end after about two minutes without flows (three
  flow plans), which happens whenever a consumer reaches its target or rates are measured again after a load, and came
  back minutes later as a new service with a new number, without its lock, spacing or train limits. It now keeps its
  loop for 15 minutes without flows. Meanwhile it asks for no trains beyond the player's "at least", so its trains
  serve other services at once instead of one of them standing parked in an empty loop.
- **Fixed: a service cycle could be dropped after its first stop with the cargo on board.** After each stop the rest of
  a trip is checked again, and that check refused it when the next station had no room to wait before its switch, a
  rule meant for choosing new trips. A service cycle then ended on the spot: on the IB save, a train loaded 3200 copper
  ingots and then abandoned the 7 stops that would have used them. A trip under way now keeps its stops and waits.
- **Trains with the same name are told apart.** Trains sharing a name (every train nobody named is "Train") show the
  end of their actor name in the log and menus, as in `Train #5678`. The number is kept in the save, and Auto Trains
  1.4.13 uses the same one, so the two mods' log lines about a train can be matched.

## 0.9.3 (beta)

- **Fixed: trains of a service with more than 6 stops never left.** Services merge loops up to 8 stops and an hour, but
  each cycle was still checked against the trip limits ("Most stops per trip", at least 6, and "Longest trip"), so every
  train of such a service parked with "nothing to move this cycle (too many stops)". On the IB save, 12 trains of an
  8-stop service stood idle while the monitor reported the layout 14 trains short. A service's cycles now use the
  service's own limits, and the re-plan of a trip under way is checked against its own length.

## 0.9.2 (beta)

- **Fixed: dismantling a station a managed train was heading for crashed the server**, or left the train with "next
  stop invalid". The game drops a dismantled station from timetables; SmartTrains then wrote the train's job back with
  the station that no longer exists, and building station bookings read it. Now a job's stops whose station is gone are
  left out (the job ends if none is left and the train is planned again), bookings skip them, a lasting "next stop
  invalid" gets the timetable written again, and a service with a station that is gone ends and is designed again.

## 0.9.1 (beta)

- **Uses Auto Trains' congestion data** (Auto Trains 1.4.12 or later): how busy the switches and crossings around each
  station are over the next three minutes, and how long trains already wait there.
  - A stop at a station whose way in is busy costs more, so trains clearing cargo go elsewhere when they can.
  - A service doesn't send its next train into a way in that is fully booked with trains already waiting, unless the
    service is well behind its spacing.
  - The station menu shows how busy its way in is.

## 0.9.0 (beta)

**Services run the network.** SmartTrains no longer plans trains trip by trip. It turns the flow plan into services:
loops of stations that trains run as real, looping timetables, adjusted as the factory changes.

- **What a service is:** a loop of pickups and drops, run by trains of one car layout, with each car's work at each
  stop. A factory's mixed inputs come in one loop (car 1 iron, car 2 coal...), and one train can drop different cars at
  different consumers along the way (spacer platforms).
- **How they form:** every consumer station gets a gathering loop (its suppliers, then it) on the car layout that
  carries the most of it. Loops of the same layout merge into one bigger loop when that saves trains, for example two
  plants at opposite ends of the map served by one loop instead of two that each run back empty. They change only when
  that clearly pays, and end when their flows stay gone.
- **Trains:** each service gets the trains its flows need, spaced evenly around its loop. Trains left over are spread
  over the services of their layout as extra trains, so they keep carrying something instead of sitting in depots;
  depots are optional, for trains no service can use.
- **Joining and leaving:** a train that joins a service first clears what isn't the service's cargo: delivered, or
  dumped into a sink on its way when the goods aren't needed soon (needed goods are always delivered).
- **Each cycle** loads what the forecasts call for; a pickup that would load less than its platform's **Least per
  visit** is left out of that cycle, so the service keeps its spacing instead of waiting.
- **Monitor:** a Services tab (each loop, its trains, spacing, loop time, what each train is doing), tiles for
  services, short services and flows not covered, and the fleet by car layout with advice on which trains to add.
- **Menus:** the platform menu says which services serve it (or why none does); the station menu lists the services
  calling there, its room to wait and the stations sharing its switch; the locomotive menu shows the train's role and
  has **Stay in this service** and **Keep out of services**.
- **Commands:** `/st service`, `/st service S3`, `/st service S3 lock|unlock|spacing <minutes>|trains <least> <most>`,
  `/st service <item> dedicated|auto`, `/st train stay|reserve on|off`.
- Removed: the trip-by-trip planner for free trains, the roster and per-item shuttles, the Services and roster switch.

## 0.8.0 (beta)

One way of deciding instead of many: the parts that each patched a problem of their own are replaced by a few
general rules.

- **One planner.** The horizon planner, which plans every free train against a forecast of every platform, is the
  only planner; the classic planner and the request fallback are gone (the planner already empties a train for a
  platform that runs short). Every trip is scored the same way: what it is worth, less what the train's time costs.
- **Idle trains park.** A train with nothing to do goes to a free depot, or parks where it is and moves when a trip
  needs that station. Repeating and looping the last trip are gone, with their settings.
- **Room to wait comes from the track.** SmartTrains measures the track in front of each station up to its switch and
  plans no trip that would make more trains wait there than fit. A station with no room in front (like a short depot
  siding) never gets a queue on the main line, whatever the trains come for. Stations reached through the same switch
  count each other's trains as traffic.
- **Sinks take only what has nowhere else to go:** cargo a car can't unload at any consumer of it (no consumer, or
  none where that car stops beside the right platform), and production nobody on the network uses. Everything else
  waits for its consumer.
- **Cars load only what the trip delivers.** No more leftovers loaded on purpose, which tied cars to one item.
- **Services.** An item whose flow keeps a whole train busy gets dedicated trains that run all of its routes, picking
  up at a steady spacing; they stay through short dips. `/st service` lists them and lets you pin an item, keep it in
  the pool, set its spacing or choose its trains.
- **Recipes.** SmartTrains reads the machines behind each platform. A starved consumer's or full supplier's rate comes
  from their recipes, and a consumer whose machines wait on another missing input counts its shortage less until
  that input arrives (the monitor names these).
- **Snapshots** (`/st snapshot`, admin): writes the planner's inputs to a file that the automated tests can replay.
- Removed settings: Repeat the last job instead of parking, Horizon planner, Request fallback, Re-plan threshold,
  Request a train this early. The platform menu's Request a train button is hidden.

## 0.7.7 (beta)

- **Sinks only get cargo nobody needs.** Cargo a train's current trip didn't deliver counted as unwanted after a few
  minutes, and then all of it could go to a sink, even items consumers were waiting for. Once the server's depot
  sinks became reachable, trains dumped coal, concrete, copper, sulfur and even AI Limiters there and queued onto the
  main line for the depot stations. Now an item only goes to a sink if no consumer needs it within the hour.
- The UNREACHABLE warning says to check which way the station faces first: a station built backwards also reads as
  "unreachable with signals".

## 0.7.6 (beta)

- **A shuttle that can't run no longer blocks its item.** The copper shuttle was holding leftover cargo nobody
  wanted, so it couldn't run copper and kept looping its last trip, while other trains were kept off every copper
  route: copper consumers starved with full suppliers and idle trains. Other trains are now kept off a shuttle's routes
  only while it actually runs them, and a train only becomes a new shuttle with empty cars or cars holding its item.
- **Unreachable stations are left out.** When the game finds no way to the station a train is heading for (for
  example a one-way signal passed from behind on the way into a depot) for 20 seconds, that train leaves the station
  out for 30 minutes and goes elsewhere, instead of standing there. The log names the station (UNREACHABLE).

## 0.7.5 (beta)

- **Idle trains stop moving cargo nobody planned.** With no free depot, a train with nothing to do keeps driving its
  last trip so it doesn't block the line, but its stops no longer load or unload. On the server these loops were
  almost half of all jobs and nearly all of them delivered nothing, while loading cargo no one asked for.
- **Depots hold one train each.** An idle train only goes to a depot no other train is at or heading for, and a train
  moved out of a busy depot goes to another free depot first. The monitor says how many trains loop because no depot
  is free.
- **Full suppliers count properly.** A full platform can't take anything from its belts, so its measured supply was
  only what trains took (coal: 207/min counted while it was backing up, against 685/min of demand). A full supplier
  now also offers its stock, so the flow plan gives it the trains it needs.
- **Shuttles per item.** Shuttles are now sized by everything an item needs, not per supplier and consumer pair: sulfur
  needed two trains over three routes, so no route alone kept its shuttle. A shuttle now runs all of its item's routes.
- **Shuttles carry full loads.** A shuttle takes the route that delivers most, and only leaves with at least half a
  train; before, a quarter of one car was enough.
- **No tiny pickups.** A car doesn't load less than a twentieth of a car of an item.

## 0.7.4 (beta)

- **Shuttles actually shuttle.** In 0.7.3 a train made a shuttle in the middle of a trip kept getting new stops added
  at every stop, so it never ran its route (on the server the sulfur shuttle spent 22 minutes on other cargo), while
  other trains were kept off that route. Now a new shuttle drops its other pickups, delivers what it carries and starts
  its route; other trains are kept off the route only while the shuttle is running it.
- **The flow plan sticks with its routes.** When two suppliers are about as close, the plan no longer swaps between
  them every few minutes (the copper shuttle swapped routes four times in 15 minutes).
- **Plans far ahead don't block trips.** Only trains arriving within five minutes count towards the queue limit;
  long plans booked stations 20 minutes ahead and new trips were turned away although trains hardly ever stood still.
- **Fewer trips to full platforms.** A platform that took much less than planned (it isn't drained by its belts as
  fast as the station's use suggested) only counts its free room for the next 30 minutes.

## 0.7.3 (beta)

- **Shuttles.** A route big enough to keep a whole train busy, like sulfur from Crater Lake to RockPow on the server,
  now gets a train whose cars all fit it, running only that route. One dock fills every car, instead of several
  trains each picking up a car or two and queueing for the station. Other trains leave that pickup and delivery to
  the shuttle unless the supplier is full. The roster shows shuttles in the log (ROSTER) and in the monitor.
- **Every stop costs a little**, more at a station other trains are using at the time. Before, a trip's value only
  counted how full its cars got, so three trains bringing a car each scored like one train bringing three, and each
  visit blocked the station for the others. Trips now gather more per stop and make fewer stops.
- **Trips that leave cars empty are preferred.** A car still holding cargo after a trip can only take that item
  next; a trip that empties a car counts that as a gain, one that leaves leftovers as a cost (less when the leftover
  is wanted somewhere soon). No train detours just to dump a few items.
- **Monitor: Congested instead of Fleet saturated.** A train standing still on a trip (queueing for a station or at
  signals) was counted as busy, so the monitor said to build more trains while the fleet queued at a few stations.
  Standing still is now shown apart, with a **Congested** line when it is 15 % of the time or more.

## 0.7.2 (beta)

- **The roster really stays steady.** 0.7.1 worked every duty out again whenever the flow plan's list of routes
  changed, which on the server was 50 times in 30 minutes while its measurements filled in. Now a route joins the
  roster once the flow plan has had it three times in a row; routes keep their trains and shares while the trains they
  need change by less than a quarter, and only what they need more is taken from spare trains. A new route doesn't move
  the other trains' duties. The log names only the trains whose duty changed.
- **The horizon planner spends its time better.** It only tries emptying a train's car for trains carrying cargo,
  and only for platforms that fall below target within 30 minutes, and its search stops after six tries that found
  nothing better. On the server it used its whole planning time in nearly every round.
- **Monitor:**
  - **Unreachable** platforms: a supply platform holding stock, or a demand platform that ran out, that no managed
    train has a car of its kind beside. Its goods are never picked up or delivered there; the row says which position
    needs a fluid or freight car.
  - **Fleet saturated**: shown when trains are on trips 85 % of the time or more; then items waiting for trains need
    more trains, not better planning.
  - **Requested** rows only for platforms that fall below target within 15 minutes, at most 10.

## 0.7.1 (beta)

- **New: steady roster** (Mods menu **Steady roster (beta)**, on, with the horizon planner). When rates hold steady,
  the best routing repeats like a timetable, so trains shouldn't keep switching what they do. The flow plan's routes
  are now shared out over the trains whose cars fit them, and each train runs its routes in turn, sharing a train
  between small routes. The roster stays the same while the routes and how many trains they need hardly change, and
  is logged (ROSTER) and shown per train in the monitor. The horizon planner only plans trains without a roster trip
  worth running (it delivers less than a quarter of a car) and those without a roster, to correct for what the
  roster doesn't cover.
- **The same situation gives the same plans.** The horizon planner's search no longer depends on the clock, and
  trains free at the same moment are taken in a fixed order.
- **Trips change less after a stop.** The rest of a trip is only replaced if the new plan is also worth clearly more
  (5 car-load minutes), so small changes in measured rates or travel times don't switch trips.

## 0.7.0 (beta)

- **New: horizon planner** (Mods menu **Horizon planner (beta)**, on). The classic planner gave each free train its
  best next trip, one train after another, so anything that paid off later needed a rule of its own. The horizon
  planner looks at every platform's stock over the next hour and plans all free trains together:
  - **What a delivery is worth** is how much it shortens the time platforms spend below their target over the next
    hour, weighted by priority and counted in car loads (a car of sulfur counts like a car of concrete). The sooner a
    delivery ends a shortfall, the more it is worth; one to a platform that stays above target is worth nothing. This
    replaces the old urgency and fairness weights, for both planners.
  - **Plans may hold several trips** (up to 6 stops), re-planned after every stop.
  - **A train can be emptied** to serve one of the platforms that will be shortest, when that does more good than
    its other trips.
  - **It searches**: each round it plans one or two trains again in another order and keeps the result if the
    network as a whole ends up less short.
  - **Classic planner**: switch Horizon planner off.
- **Requests stay as a fallback** (Mods menu **Request fallback**, on). With the horizon planner on, a request that
  fires is logged "missed by the horizon planner".
- **Requests: fixed a platform being skipped as "covered" when no train could reach it at all**, and requests are
  only planned for platforms that fall below target within the next half hour, which also saves planning time.
- **Production lost at a full supplier counts very little.** On a network where most suppliers are full and nobody
  needs their goods, hauling them away isn't worth a train.

## 0.6.10 (beta)

- **Requests, reworked.** A demand platform (**Request a train**, Automatic by default) now gets a train emptied
  for it when it needs one, not once it has run dry:
  - **Each platform asks on its own.** A station with several platforms for one item was judged as a whole, so one
    empty platform beside full ones never asked.
  - **It asks ahead.** It works out when its stock, with the deliveries already on the way to it, falls below its
    target at its use rate (On: below 90 %).
  - **Only if no other train makes it.** If a train with a car that lines up with it, empty or already holding the
    item, can bring it before then, busy or not, a normal trip does that and no train is emptied.
  - **Started in time, not too early.** A train is emptied for it once its request trip would otherwise deliver
    less than **Request a train this early** (Mods menu, 5 minutes) before the platform falls below its target;
    until then the train keeps working.
  - **Whatever empties the car soonest**, consumers and sinks alike: two nearby consumers that take it all beat a
    far sink, and a near sink beats two far consumers.
  - **The request's cars stay clean.** The cars a request uses only unload other items and then load the requested
    one, without a minimum batch. Before the pickup their contents are checked: transfers are only measured
    afterwards, so if some of the old item is left, the rest of the trip is planned again from what they hold, and
    the pickup is cancelled rather than mixing cargo. Other cars of the train may still load on the way.
  - **One trip can serve several requests** that the same train can deliver.
  - **A train serving a request** keeps it through saves, waits for its next request trip between them instead of
    repeating its last job, and shows in the monitor: Trains tab "Emptying for a request" or "Bringing a request",
    Platforms tab "Requested" rows with the train on it, or why there is none yet.
- **The platform settings window keeps its size.** It grew and shrank with what it showed, so it jumped when the
  role changed; it is now always the same height and its content scrolls.
- **Pickups wait for half a load by default.** **Send at % of a load** on supply platforms now defaults to 50 %
  instead of a full load. Platforms where you chose a value keep it. As before, a station 90 % full ships what it has,
  and a Critical consumer gets even a partial load.
- **No priority on supply platforms.** Priority only ever counted where cargo is delivered, so the button is gone
  from supply platforms and their readout no longer shows one.

## 0.6.9 (beta)

- **Demand platforms can ask for a train to be emptied for them** (new platform setting **Request a train**:
  Automatic, On, Off; click steps forward, right click back). A train whose car for that platform held another item
  was never sent: the pickup scored nothing until the car was empty, and emptying it was only planned when that
  delivery was worth something by itself. Now a platform that asks gets a free train: the trip first unloads the
  other item at its consumers, then at sinks if they can't take it all, then picks up and delivers. If that doesn't
  fit in one trip (4 stops), the train only empties its car first and is kept for the platform until it can bring
  it. The train's other cars may still load on the way. **Automatic** (default) asks when the platform has been
  empty for 30 s and nothing is on the way; **On** asks whenever it is below its target and nothing is on the way;
  **Off** never asks. The log has REQUEST lines, and the platform's readout says which train is emptying a car for
  it, or why none can.
- **Sink is a role of its own.** A sink platform takes any cargo no consumer wants; it was a demand platform with
  "Any item" picked. Existing ones become Sink when the save loads. "Any item" is no longer in the item picker.
- **Platform menu: one Role button** that steps through Off, Supply, Demand and Sink (right click goes back), and
  **Copy to the station's other platforms** moved down beside Copy and Paste. Copy, Paste and Copy to the station
  carry every setting of the platform, the request setting included.
- **Station menu: the depot switch is on the first tab**, under the station's name ("SmartTrains depot (rail yard
  for waiting trains)"). It was only at the bottom of the train and station lists.
- **Fixed: trains skipping a stop after a very short dock.** A dock with nothing to move lasts about 0.3 s, a few
  frames on a busy server, and SmartTrains checked docking every 0.25 s, so it sometimes missed one. It then wrote
  the next timetable a stop behind, and the train drove past a stop ("legs were missed" in the log). Docks are now
  seen when they start.
- **Quieter log for trains running their last trip again.** A repeat that moves nothing at a full platform is
  expected, so its "moved nothing" line is only in the detailed log.

## 0.6.8 (beta)

- **Queue limit counts trains, not seconds** (new setting **Most trains waiting before a station**, 2; it replaces
  **Longest wait on the line**). A trip is no longer planned when more than 2 trains, itself included, would wait on
  the line before a station. The old 60 s limit stacked each train's estimated stay and the arrival gap, so it really
  allowed one train ahead, and it was by far the most common reason trips were rejected on the server. A longer wait still makes a
  trip score lower, since it counts as trip time.
- **Removed: setting back a timetable the game moved on right after it was written.** It hasn't fired since jobs
  chosen while docked are written as the train leaves.

## 0.6.7 (beta)

- **A newly managed train gets its first trip at once, also when it stands docked at a station.** A docked train
  without a job only counted as free once the station's estimated stay had passed (about a minute), and then waited
  out its old timetable's stop rules. It is now free at once, and the stay ends as soon as it has a trip.
- **Monitor: the Platforms tab says which platforms.** Each row is one station's platforms for one item, judged
  together; it showed only the station's name. Under the name it now lists those platforms by position (P1 is the
  first from the station building, as in the log) with how full each is now, for example "4 platforms: P1 empty,
  P2 46%, P3 empty, P4 empty". The column is "Station and its platforms", and the tab's note explains the rows.
- **Monitor: "Partly starved".** A station counted as starved as soon as one of its platforms for an item was
  empty, so RockPow- Sulfur SNK showed "Starved" while another of its sulfur platforms held stock. "Starved" now
  means all of them were empty most of the time; "Partly starved" means some were empty while others held stock.
  The details give both: "some of its platforms were empty 86% of the time, all of them 10%".

## 0.6.6 (beta)

- **Repeats are planned, not copied.** A train with no new trip still runs its last trip again instead of parking,
  but the repeat is now simulated like a new trip, from what its cars hold and what the stations have now:
  - stops that would move nothing are left out (an empty supply, a full consumer), and amounts are real, not copied
    from the old plan. Repeats used to run with empty cars: one delivered 213 of 7.2 million litres planned;
  - a repeat isn't run if another train already runs the same stations. Several trains looped on the nitrogen
    route at once and filled its stations;
  - repeats don't book stations, so new trips are no longer turned away because of them;
  - a repeat is looked at again at every stop it leaves, so the train takes a new trip as soon as there is one.
  When the repeat has nothing worth doing, a train goes to a depot if there is one (the monitor says "Going to
  wait") and tries again from there every 30 s. With no depot, it keeps running its last trip as it was until it
  gets a new one (it takes a new trip at any time, and is looked at again at every stop), so it never stands still on
  a line. It no longer parks because other trains head for its stations. `REPEAT` log lines
  say why a planned repeat isn't run.
- **Monitor: "Low supply".** An item whose demand platforms are starved and whose supply takes over 30 minutes to fill
  one freight car is "Low supply", with how long a car takes. A trip for it carries a nearly empty car, so trains
  rarely go. It used to show "No trips planned", since starved platforms use nothing and their demand can't be
  measured.
- **Monitor:** a starved platform whose item is fine elsewhere now says so ("other demand platforms for it are fine;
  this one gets too few trips") instead of pointing at the item's "OK".
- **Log:** `PLAYER` lines show when a player sits in a managed train's driver seat: with autopilot on it keeps getting
  trips; driving it by hand (autopilot off) holds it until autopilot is on again.

## 0.6.5 (beta)

- **Fixed: fluid trips beat everything else.** Deliveries were valued by amount, and fluids count in litres, so a
  car of fluid was worth about 500 times a car of sulfur. Trains kept choosing fluid trips, and starved items stayed
  starved even at Critical priority. A delivery's value now counts only how full it makes the car, solid or fluid:
  100 sulfur is worth 500 concrete, and a full car is worth the same whatever it carries. High-stack items like
  concrete no longer outscore low-stack ones either.
- **Fixed: wrong car capacity for cars that last carried fluid.** Such a car counted as holding 1,600,000 of a solid,
  so the monitor showed "needs about 0.0 trains", and the planner could plan more cargo into a car than it holds. A
  car's capacity now comes from its wagon type. The log shows the size it reads once ("Freight car size").
- **Fixed: trips to unload cargo that was already unloaded.** The next trip of a docked train was planned from the
  cargo on board while it was still unloading, so it could drive to another station with an empty car, dock for 0 s
  and leave. Platforms keep loading and unloading while a train is docked, so what a stop moved is only known once
  the train leaves. A train whose last stop moves cargo now gets its next trip as it leaves, planned from what its
  cars really hold.
- **No more top-up trips to full platforms.** A train doesn't fill part-full stacks, and the stay ends at once when a
  platform has no room the moment the train docks. A car now unloads at least 2 slots' worth of an item (or all it
  holds of it), into free slots only. Small deliveries to full platforms made up most of the 0-second stops.
- **Fixed: a train with a player in it got no new trips.** A player sitting in the locomotive now only holds the
  train while driving it by hand (autopilot off). With autopilot on, the train keeps getting trips.
- **Monitor: starvation or congestion.** A starved platform now says which: "Starved: trains held up" when a
  delivery was on its way most of the time it was empty (trains held up on the way or queueing at the station, with
  how late arrivals there are), or "Starved: no trips" when none was (no train was sent; see the item's verdict). The
  item's details give the same split over all its consumers.
- **Monitor:** the item verdict "Blocked" is now "No trips planned": its supply is there and trains are free, but
  SmartTrains plans no trip for it.
- **Monitor:** the items tab's Trains column is now "Needed / able": trains the flow plan needs, and managed trains
  that could serve the item's routes. It was easy to read the second number as trains sent there.

## 0.6.4 (beta)

- **No more queues before busy stations** (new setting **Longest wait on the line**, 60 s). While trains leave
  stations at once, a trip is no longer planned if a train would wait longer than this before any of its stops,
  because other trains are booked or queued there. A repeat doesn't head for a station other trains are already on
  their way to. Ten or more trains had queued for Aluminum Ingot RSC across a crossing and deadlocked there.
- **Monitor: bottleneck stations.** A station that several managed trains head for at once on average is flagged
  "Bottleneck", with how many are on their way and advice (more bays, a second station, or a waiting bay).
- **Fixed: "needs about 0.0 trains"** in the monitor for items. Trains needed per route now count a car's capacity
  as its slots times the item's stack size, as the planner does.
- **Fewer leftover trips:** deliveries promised to a consumer now count against the platform they're planned at, like
  pickups. Two trains no longer both plan to fill the same platform's room, where the second one would unload nothing
  and then need a trip for its leftovers. A platform's room also counts what its machines use before the train
  arrives.
- **Steadier trip times:** once a station pair has been driven twice, one slow trip (a queue or a deadlock) counts at
  most 1.5 times the estimate.
- **Fixed: a supply platform only some trains can reach was left full.** Pickups promised to trains counted against
  the whole station, so trains loading from platforms 1-3 also used up platform 4's share. A train whose car beside
  platform 4 could load then found nothing left, and that car skipped the stop. Seen at the sulfur stations, where most
  trains' 4th car is a fluid car. Promised pickups now count against the platform they're planned at.
- **Repeats run the whole trip:** a train repeats the last trip it was given that picks up and delivers, as planned.
  It no longer parks because its last job ended early, or was only a delivery of leftovers.
- **Log:**
  - When a stop moves none of what was planned (`NOPROGRESS`), the log lists every platform of that station: load or
    unload, role, slots used and what it holds, so you can see why.
  - Self-driving errors are logged only once they last 5 s. Short "No Path" blips as trains re-route on leaving a
    station no longer fill the log.
- **Platform readouts:** "N managed trains fit" counts every train whose cars line up with the platforms, also while
  it carries something else (it delivers that first). It used to count only trains that were empty right now, and it
  called trains repeating their last job busy. The monitor's "No train fits" check and the fleet advice count the same
  way.
- **Monitor:** trains repeating their last job count as free, not busy ("repeating their last job (free for new
  trips)", tile "Free now"). Arrivals on repeats no longer make stations look hours late.

**Good to know**

- Everyone in a multiplayer session needs SmartTrains 0.6.4.

## 0.6.3 (beta)

- **Fixed: a train docked at the same platform over and over.** A train that finished at a consumer set to keep 100%
  still held some cargo, and was sent straight back to dock there again, blocking the trains behind it. A trip no
  longer starts at the station the train left in the last minute; its leftovers go elsewhere.
- **Fixed: a trip's first stop was sometimes skipped** ("legs were missed" in the log). A timetable written as the
  train pulled out could be moved on by the game's departure right after. For 10 s after a write SmartTrains now puts
  the current stop back (`TIMETABLE ... set back to stop ...`).
- **Trains leave stations at once** (new setting, on by default). Every stop is load/unload once: a train moves what it
  can in one transfer and leaves. A train with a trip starts it straight away, instead of holding in the station while
  its next stop is busy or Auto Trains sees no way yet.
- **No more parking** (new setting **Repeat the last job instead of parking**, on by default). A train with no new trip
  runs its last job again, like a timetable loop. It takes a new trip as soon as one is worth it. Only a train that
  never had a job yet parks.
- **Fixed: trains stayed docked for minutes after their work was done.** A train that had unloaded what the platform
  had room for waited out the whole "Delivery: longest wait" and more. Meanwhile it blocked the station for trains
  behind it, and you couldn't edit it or its platforms.
  - A stay now ends as soon as every car has moved what was planned for that stop.
  - Otherwise it ends when nothing has moved for 20 s.
  - Cargo a car keeps for a later stop no longer holds up "fully load/unload".
  - Shorter stays also make SmartTrains' trip time estimates realistic again, so fewer trips are turned down as too
    long.
- **`/st emptycars`** (admin): deletes all cargo in the train you drive or look at; `/st emptycars all confirm` empties
  every managed train. Useful for cars left with mixed or unwanted cargo.
- Detailed log: each free train's best moves and their scores, and why deliveries to High and Critical consumers
  score nothing by themselves (`PLANNER <train>: best moves alone: ...`).
- **Migration shares items out between platforms.** Some platforms' belts lead to machines that use several items,
  e.g. Copper Ingot and Caterium Ingot for one cable factory, and nothing they hold decides between them. Those
  platforms now get different items instead of the same one. Platforms count together when their belts reach the same
  machines, also at different stations. A platform's own stock still decides first. Changed platforms say "check it".

**Good to know**

- Everyone in a multiplayer session needs SmartTrains 0.6.3.

## 0.6.2 (beta)

- **Fixed: empty platforms could get a role.** Modular Stations' empty platforms can't move freight or fluid. They
  now show as "Empty platform" in the migration window, can't be set there, and are refused a role everywhere else:
  the platform menu, pasted settings, `/st platform` and the copy to the station's other platforms. Freight and fluid
  platforms with nothing attached yet can still be set, so a station can be migrated before it's connected to the
  factory.

**Good to know**

- Everyone in a multiplayer session needs SmartTrains 0.6.2.

## 0.6.1 (beta)

- **Fixed: cars came out with mixed cargo.** A car holding one item could load another into its free slots, e.g. a
  stack of concrete beside aluminium ingots. It would then have unloaded both wherever the concrete was going, and
  clogged that factory.
  - A car holding cargo now only tops up the item it holds.
  - A car only stops at an unloading platform that takes everything it holds.
  - A platform with one item only gives that item.
  - Cars only come out mixed from a platform with several items selected.
- Cars that are already mixed are skipped at stops that would take only part of their cargo. Empty them by hand, or
  let them go to a sink (a demand platform set to any item).

**Good to know**

- Everyone in a multiplayer session needs SmartTrains 0.6.1.

## 0.6.0 (beta)

- **Set platforms by hand in the migration window:** in the Stations tab, click a station to open its platforms.
  Click a platform's role to change it, or `[items]` to pick its items from a searchable list. Applying the station
  uses your setting, and a new Preview keeps it.

**Good to know**

- Everyone in a multiplayer session needs SmartTrains 0.6.0.

## 0.5.0 (beta)

- **Admin-gated controls** for multiplayer and dedicated servers:
  - Always admin only: changing settings, migration apply and undo, test copies and backups. An admin is the host,
    or on a dedicated server a player signed in with the admin password.
  - New setting **Only admins change SmartTrains** (off by default): only admins can then change platforms, stations
    and trains.
  - Refused changes are answered in chat or under the menu, and logged with the player's name.
- **Server settings in game:** `/st settings` lists the server's settings, and `/st set <setting> <value>` changes one
  (admins). On a dedicated server your own Mods menu doesn't reach the server's settings.
- **Fixed: the migration window's Preview did nothing on a dedicated server.** The preview of a large network was too
  big for one network message, so the server's answer never arrived. It now comes in parts. The monitor window is
  kept under the same limit on very large networks.

**Good to know**

- Everyone in a multiplayer session needs SmartTrains 0.5.0.

## 0.4.0 (beta)

First release. Trains without fixed timetables: give platforms a role and items, and managed trains move them from
supply to demand.

- **Platform settings:** freight and fluid platforms get a role (Supply, Demand or Off) and their items, each with a
  priority, a target and a minimum batch. "Open SmartTrains settings" beside the platform menu opens them; the
  section there shows the platform's items with their icons. The game's copy and paste settings carries them too.
- **Managed trains:** switch **Managed by SmartTrains** on in the locomotive menu. SmartTrains writes the train's
  timetable for each trip, and the game (or Auto Trains) drives it. Switching it off brings the old timetable back.
- **Trips planned car by car:** one trip can visit up to 4 stations and serve several platforms and items. Train
  length, car order and platform order are checked for every stop. Trains with a locomotive at each end are handled
  both ways round. After every stop the rest of the trip is planned again from what the cars really hold.
- **Who gets served:** trips are chosen by stock, production rate, distance and how long each consumer has waited.
  Free trains are matched to trips by an exact assignment.
- **Traffic:**
  - Trains are spaced at stations (**Gap between trains at a station**, 30 s by default).
  - A train whose next station is busy waits where it is instead of queueing on the line.
  - Parked trains move to a depot or a free station when a trip needs their station.
  - In a dead-end station, a parked train keeps the station until it leaves.
- **Fluids:** fluid cars and platforms use their real capacity. Fluid deliveries unload once instead of waiting out
  the stop's timeout.
- **`/st monitor`:** a window with Overview, Items, Stations, Platforms and Trains tabs. Per item it shows what limits
  deliveries: supply, trains, fit or a congested station, each with advice.
- **`/st migrate`:** reads your network and proposes roles, items and managed trains, with preview, apply and undo.
  It traces belts and pipes back to the machines behind each platform. It also reads DynamicTimeTable's station
  groups.
- **Beta tools:** `/st testcopy` saves your game as a separate session to try SmartTrains on. `/st backup` makes a
  backup save.
- **Commands:** `/st help`, `/st status`, `/st jobs` and `/st fit`.

**Highly recommended**

- **[Auto Trains](https://ficsit.app/mod/AutoTrains)** 1.3.9 or later. Before a train leaves a station, SmartTrains
  asks Auto Trains whether the way is clear, including trains coming the other way on a single track. Its station
  queues and travel times feed into the trip timing.
- **[Freight Car Control](https://ficsit.app/mod/FreightCarControl)** 1.1.0 or later. Cars can skip a stop, so a
  train can stop where only some of its cars have work. Without it, every car must fit the platform it stops beside.

**Good to know**

- Beta: try it on a copy of your save first (`/st testcopy`).
- Don't keep DynamicTimeTable installed with managed trains. Both mods would write the same timetables.
- Everyone in a multiplayer session needs SmartTrains 0.4.0.
