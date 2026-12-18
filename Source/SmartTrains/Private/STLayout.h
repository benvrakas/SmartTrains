#pragma once

#include "CoreMinimal.h"
#include "FGFreightWagon.h"

class AFGBuildableRailroadStation;
class AFGBuildableTrainPlatform;
class AFGBuildableTrainPlatformCargo;
class AFGLocomotive;
class AFGRailroadVehicle;
class AFGTrain;
class AFGTrainStationIdentifier;
class UFGItemDescriptor;

// Reads protected cargo platform fields (friend of AFGBuildableTrainPlatformCargo through Config/AccessTransformers.ini).
class FSTPlatformAccess
{
public:
	static EFreightCargoType GetCargoType(const AFGBuildableTrainPlatformCargo* Platform);

	// Depot signals without Auto Trains (Docs/Architecture.md, "Depot signals"). Gives Train's automatic control the path
	// along Route (track exits in order, no station at the end) and has it follow it: the game follows a path with no
	// station only in its follow-path state. False if the train refused it.
	static bool FollowPath(AFGTrain* Train, const TArray<class UFGRailroadTrackConnectionComponent*>& Route);
	// Has Train dock where it stands in Station: autopilot on, Locomotive its lead, and a path of the one connection
	// Ahead (the station's, just ahead of Locomotive), so the game docks it as on arriving. False if the train refused it.
	static bool DockWhereItStands(AFGTrain* Train, AFGLocomotive* Locomotive, class UFGRailroadTrackConnectionComponent* Ahead, AFGBuildableRailroadStation* Station);
	// True if Train follows a path ending at Goal.
	static bool IsFollowing(const AFGTrain* Train, const class UFGRailroadTrackConnectionComponent* Goal);
	// True if the rest of the path Train's automatic control follows runs over one of Tracks.
	static bool PathRunsOver(const AFGTrain* Train, const TSet<const class AFGBuildableRailroadTrack*>& Tracks);
	// Shows Signal at stop (bHold), so trains brake for it, or back at the aspect its block gives.
	static void HoldSignal(class AFGBuildableRailroadSignal* Signal, bool bHold);
	// Sets the connection a signal not yet spawned guards, as the build gun's hologram does (SmartTrains.PlaceDepotSignal).
	static void GuardConnection(class AFGBuildableRailroadSignal* Signal, class UFGRailroadTrackConnectionComponent* Connection);
	// Keeps held signals at stop when their block changes (server only; not in editor builds).
	static void InstallSignalHook();
	// Hard check on car-platform transfers (server only; not in editor builds): a Supply platform loads only its items
	// and a Demand platform unloads only its items, whatever train docks (Docs/Architecture.md, "Transfer check").
	static void InstallTransferCheck();
	// Narrows Platform's load or unload filter to its SmartTrains items, or blocks the transfer if none are left.
	static void LimitTransfer(AFGBuildableTrainPlatformCargo* Platform);

	// The stay of the train docked at Station (Docs/Architecture.md, "Leaving the anchor"). bHold: it stays until
	// released, unloading as room appears, for at most Seconds more; otherwise it leaves once its platforms finish the
	// transfer under way. Changes only the station's copy of the docked stop's rules, which its platforms read on every
	// docking update, not the timetable.
	static void SetDockStay(AFGBuildableRailroadStation* Station, bool bHold, float Seconds);
	// Whether the docked train's rules at Station are the stay SetDockStay holds it with.
	static bool IsDockStayHeld(const AFGBuildableRailroadStation* Station);
	// The locomotive Station counts as docked (nullptr if none); while it is set, the game docks no other train there.
	static AFGLocomotive* GetDockingLocomotive(const AFGBuildableRailroadStation* Station);
	// How many platforms Station still waits on in its docking sequence.
	static int32 GetDockingPlatformCount(const AFGBuildableRailroadStation* Station);
	// The station Train counts as docked at (nullptr if none).
	static AFGBuildableRailroadStation* GetDockedAtStation(const AFGTrain* Train);

private:
	// Sets Signal's aspect to stop, with its lights.
	static void ShowStop(class AFGBuildableRailroadSignal* Signal);

public:

	// Counts the platform's belt or pipe inputs and outputs that are connected to something.
	static void CountConnections(const AFGBuildableTrainPlatformCargo* Platform, int32& OutInputs, int32& OutOutputs);

	// The platform's connected pipe connections that fill it (bInputs) or empty it.
	static TArray<class UFGPipeConnectionComponent*> GetPipeConnections(const AFGBuildableTrainPlatformCargo* Platform, bool bInputs);

	// Index of Connection among a splitter's or merger's outputs, as its sort rules count them, or INDEX_NONE.
	static int32 GetAttachmentOutputIndex(const class AFGBuildableConveyorAttachment* Attachment, const class UFGFactoryConnectionComponent* Connection);

	// A truck station's connected belt and pipe connections that fill it (bInputs) or empty it, without its fuel inputs.
	static void GetDockConnections(const class AFGBuildableDockingStation* Station, bool bInputs, TArray<class UFGFactoryConnectionComponent*>& OutBelts,
		TArray<class UFGPipeConnectionComponent*>& OutPipes);
	// True if Connection is one of the truck station's fuel inputs.
	static bool IsDockFuel(const class AFGBuildableDockingStation* Station, const class UFGFactoryConnectionComponent* Connection);
};

// Station layouts and consists, read the way the game docks a train (Docs/Architecture.md, "Fit model").
namespace STLayout
{
	// Platforms of Station counted from the station along its output side, as the game walks them when docking.
	// Stops at the next station or after 64 pieces.
	TArray<AFGBuildableTrainPlatform*> GetPlatforms(const AFGBuildableRailroadStation* Station);

	// Returns the station Platform belongs to and its position in that station's chain, or nullptr.
	AFGBuildableRailroadStation* FindStation(const AFGBuildableTrainPlatform* Platform, int32* OutIndex = nullptr);

	// Whether a vehicle of Train is on the tracks of Station or its platforms (standing in it, docked or not).
	bool IsTrainAt(const AFGTrain* Train, const AFGTrainStationIdentifier* Station);

	// Vehicles of Train from its first vehicle to its last, as coupled.
	TArray<AFGRailroadVehicle*> GetVehicles(const AFGTrain* Train);
	// Freight cars of Train, front to back.
	TArray<AFGFreightWagon*> GetCars(const AFGTrain* Train);
	// The items held in Inventory, by class (fluids in inventory units).
	TMap<UClass*, int32> GetHeld(const class UFGInventoryComponent* Inventory);
	// The items held in Car, by class.
	TMap<UClass*, int32> GetCarCargo(const AFGFreightWagon* Car);
	// Share of the freight cars' room Train's cargo fills, 0..1 (each car by GetCarFill).
	double GetFillShare(const AFGTrain* Train);
	// Share of Car's room its cargo fills, 0..1: each item it holds over a car full of that item, so a sushi car's items
	// share its slots.
	double GetCarFill(const AFGFreightWagon* Car);
	// How much more of Item Car takes on top of what it holds: solids, a stack per empty slot; fluids, its free share.
	double GetCarRoom(const AFGFreightWagon* Car, TSubclassOf<UFGItemDescriptor> Item);
	// Length of Train's vehicles together. [cm]
	float GetTrainLength(const AFGTrain* Train);
	// Train's car layout: its vehicle classes in order, read from whichever end gives the smaller text, so trains built
	// the same way share it whichever way round they stand.
	FString GetLayoutKey(const AFGTrain* Train);

	// Vehicles behind Locomotive, nearest first: the vehicles that stand beside platforms 0, 1, 2... when it docks.
	TArray<AFGRailroadVehicle*> GetVehiclesBehind(const AFGLocomotive* Locomotive);

	// Locomotives that may be at a station when Train docks: its MU master and any locomotive at an end of the train
	// whose back faces the rest of the train.
	TArray<AFGLocomotive*> GetPossibleDockingLocomotives(const AFGTrain* Train);

	// Returns the cargo type a car can take: none if it is empty, else what it carries.
	EFreightCargoType GetCargoType(const AFGFreightWagon* Car);

	// Returns how much of Item the inventory holds in total when full.
	int32 GetCapacity(const class UFGInventoryComponent* Inventory, TSubclassOf<UFGItemDescriptor> Item);
	// How much of Item one slot of Inventory holds: the item's stack size, or the slot's own size where the inventory
	// sets one (fluid platforms and fluid cars hold far more than a fluid's stack).
	int32 GetSlotSize(const class UFGInventoryComponent* Inventory, TSubclassOf<UFGItemDescriptor> Item);

	// Freight car size from its type, not its inventory now (a car set up for a fluid has one big slot).
	int32 GetWagonSlots(const AFGFreightWagon* Wagon);
	int64 GetWagonFluidCapacity(const AFGFreightWagon* Wagon);
	// How much of Item a freight car holds when empty.
	double GetCarCapacity(const AFGFreightWagon* Wagon, TSubclassOf<UFGItemDescriptor> Item);
	// Train's speed, from its first vehicle's railroad movement (the actor's velocity reads 0 on a dedicated server). [cm/s]
	float GetTrainSpeed(const AFGTrain* Train);
	// Below this a train counts as standing still. [cm/s]
	constexpr float StandingSpeed = 100.f;
	// How much of Item fills one car slot: its stack size, or for a fluid the car's fluid room per slot.
	double GetCarSlotAmount(const AFGFreightWagon* Wagon, TSubclassOf<UFGItemDescriptor> Item);

	// Returns true if Item can be put on a platform or car of cargo type Type.
	bool ItemFitsCargoType(TSubclassOf<UFGItemDescriptor> Item, EFreightCargoType Type);

	// Returns the platform's cargo type (solid or fluid).
	EFreightCargoType GetPlatformCargoType(const AFGBuildableTrainPlatformCargo* Platform);

	// True if Platform can move freight or fluid: it has an inventory and belt or pipe connectors, attached or not.
	// Empty platform pieces built on the cargo platform class (Modular Stations) have neither.
	bool CanMoveCargo(const AFGBuildableTrainPlatformCargo* Platform);

	// Station identifier of Station, or nullptr.
	AFGTrainStationIdentifier* GetIdentifier(const AFGBuildableRailroadStation* Station);

	// "Name" of the station, or "?".
	FString Name(const AFGTrainStationIdentifier* Station);
	FString Name(const AFGBuildableRailroadStation* Station);
	FString Name(const AFGTrain* Train);
	// "P2 of Name" for a station's second platform, or the platform's object name.
	FString DescribePlatform(const AFGBuildableTrainPlatform* Platform);

	// "car 3" for the third freight car counted from the front of Train, or the vehicle's object name.
	FString DescribeVehicle(const AFGTrain* Train, const AFGRailroadVehicle* Vehicle);
}
