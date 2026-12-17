## SmartTrains

Trains that serve your factories on their own. Mark which platforms supply and which unload, and SmartTrains gives every
consumer station trains that carry its car pattern, running between its suppliers and it. How many trains each consumer
gets follows how much it needs compared with the rest of your network. You don't plan a train per factory.

**Beta.** Try it on a copy of your save first (`/st testcopy`).

**Highly recommended:** [Auto Trains](https://ficsit.app/mod/AutoTrains) and
[Freight Car Control](https://ficsit.app/mod/FreightCarControl). SmartTrains works without them (see below).

<details>
<summary><b>Screenshots</b> (click to open)</summary>

A supplier station's SmartTrains tab: its platforms, the services it loads for, the trains due and what it offers.

![Station SmartTrains tab](https://raw.githubusercontent.com/benvrakas/SmartTrains/bc7c2740b663c55aa27bae91febb370812e39ef0/Docs/Release/Screenshots/station-tab.jpg)

The monitor (`/st monitor`): how much of what your factories use the network can supply, and what to build next.

![SmartTrains monitor](https://raw.githubusercontent.com/benvrakas/SmartTrains/bc7c2740b663c55aa27bae91febb370812e39ef0/Docs/Release/Screenshots/monitor.jpg)

A Demand platform: its item, how much the station uses and the trains on its service.

![Freight platform menu](https://raw.githubusercontent.com/benvrakas/SmartTrains/bc7c2740b663c55aa27bae91febb370812e39ef0/Docs/Release/Screenshots/platform-menu.jpg)

A managed train's locomotive menu: its service and car pattern, with the Auto Trains card below.

![Locomotive menu](https://raw.githubusercontent.com/benvrakas/SmartTrains/bc7c2740b663c55aa27bae91febb370812e39ef0/Docs/Release/Screenshots/locomotive-menu.jpg)

</details>

### How it works

- **Platforms:** open a freight or fluid platform: the SmartTrains panel beside it shows its role, items, rate, the
  train docked there and the next one due, with when it arrives; **Settings** opens the editor, which also lists the
  services taking from a supply platform and where a demand platform's items come from.
  - **Supply:** managed trains pick items up here.
  - **Demand:** managed trains deliver here.
  - Several items on one platform make a **sushi group**: a cargo of its own, carried mixed in one car, loaded only at
    Supply platforms set to exactly those items and unloaded only at Demand platforms set to exactly them. Shown as
    "Sushi: Fused Modular Frame + 6". For hubs fed by sushi belts.
  - **Sink:** cargo a train no longer needs after switching services (any item or fluid) that no station took within
    **Send leftovers to a Sink after** (Mods menu, 10 minutes) is deleted from the car beside it as soon as the train
    docks and earns its AWESOME Sink points (fluids as their packaged item). Nothing needs to be connected to the
    platform. One train per Sink at a time. **Make it a Sink station** in the station menu sets every platform of a
    station to Sink at once.
  - **Off:** vanilla.
  - **Copy**, **Paste** and **Copy to the station's other platforms** carry the platform's settings.
- **Set up a station from its factory:** build the station and its platforms, connect the belts and pipes, and open
  the station menu. **Autodetect** (per platform, or **Autodetect all platforms** under the station's name) follows
  the belts and pipes to the machines and sets each platform's role and item; the item a platform holds wins.
  **Rename station from its factory** names it from what the factory makes, its map area, a number and its most per
  minute, e.g. "Grass Fields Modular Frame Out 1 (288)". A station unloading one item also names what its factory
  makes from it, e.g. "Rocky Desert Nitric Acid Silica In 1 (150)". Each shows what it would do first; click again to do it.
  `/st setup all` does every station; the name format and words are yours (`/st setup format`, `/st setup words`).
- **Station menu:** its **SmartTrains** tab shows the station's platforms, the trains due there and what each loads
  or unloads, its service and its suppliers, and the services taking from it.
- **Priority:** a consumer station's SmartTrains tab has **Low**, **Medium** and **High**, for when there aren't enough trains
  for every factory: High takes trains from other services until it has enough for its factory's full input, Low waits
  until every Medium and High service has.
- **Trains:** in the locomotive menu, switch **Managed** on. SmartTrains writes its timetable; the game, or Auto
  Trains, drives it. The menu shows the whole train car by car, locomotives included: each car's item, how full it is
  and at which of its service's stops it loads and unloads (or that the service doesn't use it), then the stops and how
  many trains share its pattern; while you ride it, the same shows as a card at the top right of the screen.
- **Depot Signals** (build menu, next to the Block Signal): when a factory runs well below its most (machines on
  standby, without power or backed up), its spare trains fill up at its suppliers and wait full at the nearest free
  depot signal's passing siding, then deliver straight away when it picks up. Without one they keep circulating.
- **Car patterns:** a consumer station's unloading platforms, in order from the station, make its pattern: car 1 iron,
  car 2 wire, and so on. Every train serving that station carries exactly that pattern, so a car only ever carries
  its one item (or one of its group). A train only serves stations its cars line up with, and goes first to stations
  its whole consist matches: as many cars as the pattern, and as long as the station and its platforms, locomotives
  at the front and back included.
- **Services:** each train serving a consumer runs one service, over and over: it loads what each supplier of its
  pattern has, then unloads what fits at the consumer, and goes round again. It never waits at a platform for more cargo
  or room, so it doesn't hold up the trains behind it; partly filled cars just mean another round. Its timetable repeats
  by itself.
- **Merged services:** consumers whose services together need fewer trains share one route. Two stations that
  supply each other get one train that runs full both ways; consumers fed from one supplier get trains that load there
  and drop each consumer its share; a car carrying the same item for two consumers unloads at each. No setting: it
  happens where it saves at least a quarter of a train, and the station menu shows the route.
- **Where a train waits:** between rounds a train waits at a station only its own service uses, so it blocks no one:
  usually its consumer, or the supplier it alone loads at. It goes when its round will move full cars (each car
  counted by how full it is, whatever it carries), or as soon as a consumer on its round would otherwise run out before
  it got there, with whatever it has for it, and at once if another train needs the station. So slow items like
  Pressure Conversion Cubes ride along on their consumer's clock instead of holding a train for half a car, and a
  train of several items leaves when its most urgent consumer needs it. While it waits it docks again as cargo can
  move. It waits standing in the station with its autopilot
  off, not docked, so you can open the train and the platforms. The Mods menu setting **Wait for full cars** (off by
  default) makes it wait at loading stops until its cars are full and at its waiting station until they are full or
  empty.
- **How many trains each consumer gets:** what its factory uses at most, its theoretical rate from the belts and
  machines behind it (the same scan that names stations), in car loads per minute, times how long its service takes. A
  station unloading into storage or a sink counts what its own belts or pipes carry; one whose machines have no
  recipe yet waits until they do.
  Every managed train is shared out over the consumers in that proportion: a consumer using twice as much, or twice as
  far from its suppliers, gets twice the trains. Because the rate is the factory's most, not what it happens to use
  right now, a factory starting up doesn't send trains back and forth.
- **Suppliers:** each item comes from the nearest supplier with rate to spare, then the next nearest for the rest;
  a supplier's most rate is shared out over the consumers that use it. A consumer whose suppliers can't keep up gets
  trains only for what they can give, so no train runs near empty.
- **A stalled supplier is worked around:** a supplier counts only the machines that can make its item now: running,
  or just waiting for a train to take their output. When its factory stops (no power, no ore, a byproduct backed up),
  its consumers take that item from other suppliers within a few minutes, and come back once it runs again. A factory
  fed by trains isn't judged by its inputs: the trains bring those.
- **Shortest round:** a service visits its stations in the order that makes the whole round shortest, the way back
  included. A train passes a supplier when the cars that load there already hold enough to fill their platforms at the
  consumer, counting what the factory can use at most before the train arrives.
- **Fewer trains than consumers:** the consumers with the smallest needs get none, Low priority ones first; the
  monitor lists them as unserved and says why.
- **Changes are slow and clean:** trains are only shared out again when a factory's rate, a station's pattern or the
  set of managed trains changes, and then as few trains as possible change station. A train switching station first
  unloads what it holds at stations that use it, its old one first, loading nothing; only what no station took within
  **Send leftovers to a Sink after** goes to a Sink platform, one train per Sink at a time, so no train queues for
  one. Then it starts its new service, empty. A car still holding something loads nothing until that is gone: cars
  never mix items, unless they are a sushi group.

### Highly recommended mods

Both are optional: SmartTrains finds them while the game runs and uses them when they're there.

**[Auto Trains](https://ficsit.app/mod/AutoTrains)** drives the trains without signals. SmartTrains uses its travel
times for each service's round trip and tells it when a timetable changes. Without it, the game's own self-driving and
your signals keep trains apart, as in vanilla: you need a properly signalled network.

**[Freight Car Control](https://ficsit.app/mod/FreightCarControl)** (1.1.0 or later) lets each car skip a stop: at a
supplier only the cars loading its item stop at its platforms, so no car picks up an item it doesn't carry. Without
it, every car loads or unloads at the platform it stops beside, as in vanilla, so services work best where each
supplier's platforms line up with the cars that load there.

### Tools

- **Migration** (`/st migrate`): sets up a whole network at once, with preview, apply and undo: every station's
  platforms as Autodetect would, optionally every station's name, and which trains SmartTrains manages. Pick what Apply
  changes (platform roles, station names, managed trains, any mix), search and filter the stations and trains, and see
  what Apply will do before you press it. Stations already set up show as No change.
- **Monitor** (`/st monitor`): tiles, then Overview, Network, Consumers, Suppliers and Trains tabs.
  - **Overview:** how much of what your factories use the network can supply, the items that are short, how many
    trains would carry everything, and the biggest bottlenecks with what to build.
  - **Network:** every item on the rail network, what is made and used and the balance, biggest bottleneck first:
    the place to look for what factory to build next.
  - **Consumers and Suppliers:** each consumer's pattern as icons, a pip per train against its share, its rate, round
    trip and how much of its use it can get; each supplier's rate, what the services take and taken per made. Sort them,
    for example by what is most out of balance.
  - **Trains:** each train's service, or why it has none. **More** on a row opens its details.
- **Depots** (`/st depots`): each depot signal's spot, or why it can't be used, and the train parked there.
- **Status, jobs, fit, patterns** (`/st status`, `/st jobs`, `/st fit`, `/st patterns`): the service plan in chat, each
  train's service, which consumers a train fits, and every consumer's pattern with its trains.
- **Empty cars** (`/st emptycars`, admin): deletes the cargo of the train you drive or look at;
  `/st emptycars all confirm` empties every managed train.
- **Clear a factory** (`/st clear <radius m> confirm`, admin): deletes everything the belts, pipes, splitters,
  load balancers, platforms, storage and machines around you hold (power shards and Somersloops stay), to clear out
  wrong goods.
  Without `confirm` it only counts them.
- **Platforms only take their own items.** A Supply platform loads only its items and a Demand platform unloads only
  its items, whatever train docks there, so a car holding something else keeps it.
- **Hold / Resume** in a managed train's locomotive menu: a held train stops and gets no service until Resume.
- **Manage new trains** (Mods menu, off by default): new trains with freight cars and no timetable are managed 30 s
  after you last added a car.
- **Place a train to pick its station:** a train you manage within 50 m of a station whose pattern its cars fit starts
  on that station's service (Mods menu, **Join a station's service within**). Elsewhere it gets one at the next
  share-out.

### Works with

- **Auto Trains** (highly recommended).
- **Freight Car Control** (highly recommended).
- **Modular Stations.**
- **DynamicTimeTable, Dynamic Train Routes, RailDispatch**: they also steer trains, so don't keep them installed
  with managed trains. SmartTrains names any it finds in chat after loading.

### Updating from 0.43 or earlier

0.50.0 replaces trip-by-trip dispatching with services. Loading an older save drops the trips trains were on; each
managed train then gets its service. Platform roles and items carry over; the removed settings (targets, least per
visit, priority, manual rates) are ignored. Depot Signals (0.52.0) now only hold spare trains of a factory running below
its most.

### Multiplayer

All settings live on the host. Every player's menus show the host's state, and edits are logged with the player's
name.

- **Server settings in game:** on a dedicated server, an admin's changes in their own Mods menu go to the server.
  `/st settings` lists the server's settings and `/st set <setting> <value>` changes one.
- **Always admin only:** settings, migration apply and undo, test copies and backups. An admin is the host, or a
  player signed in with the server's admin password.
- **Optional:** with **Only admins change SmartTrains** on, only admins can change platforms, stations and trains.
