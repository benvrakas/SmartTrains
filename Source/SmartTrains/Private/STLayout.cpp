#include "STLayout.h"
#include "Buildables/FGBuildableRailroadTrack.h"
#include "FGRailroadTrackConnectionComponent.h"
#include "RailroadNavigation.h"
#include "Algo/Reverse.h"
#include "Buildables/FGBuildableConveyorAttachment.h"
#include "Buildables/FGBuildableDockingStation.h"
#include "Buildables/FGBuildableRailroadSignal.h"
#include "Buildables/FGBuildableRailroadStation.h"
#include "Buildables/FGBuildableTrainPlatform.h"
#include "Buildables/FGBuildableTrainPlatformCargo.h"
#include "EngineUtils.h"
#include "FGFactoryConnectionComponent.h"
#include "FGFreightWagon.h"
#include "FGInventoryComponent.h"
#include "FGLocomotive.h"
#include "FGPipeConnectionComponent.h"
#include "FGRailroadVehicle.h"
#include "FGRailroadVehicleMovementComponent.h"
#include "FGTrain.h"
#include "FGTrainPlatformConnection.h"
#include "FGTrainStationIdentifier.h"
#include "Patching/NativeHookManager.h"
#include "Resources/FGItemDescriptor.h"
#include "SmartTrains.h"
#include "STPerf.h"
#include "STDepotSignal.h"
#include "STSubsystem.h"
#include "STTypes.h"
#include "Resources/FGNoneDescriptor.h"

EFreightCargoType FSTPlatformAccess::GetCargoType(const AFGBuildableTrainPlatformCargo* Platform)
{
	return Platform ? Platform->mFreightCargoType : EFreightCargoType::FCT_NONE;
}

bool FSTPlatformAccess::FollowPath(AFGTrain* Train, const TArray<UFGRailroadTrackConnectionComponent*>& Route)
{
	if (!IsValid(Train) || Route.Num() == 0)
	{
		return false;
	}
	FRailroadPathSharedPtr Path = MakeShared<FRailroadPath>();
	Path->PathPoints.SetNum(Route.Num());
	float DistanceToEnd = 0.f;
	for (int32 Index = Route.Num() - 1; Index >= 0; --Index)
	{
		Path->PathPoints[Index].TrackConnection = Route[Index];
		Path->PathPoints[Index].Distance = DistanceToEnd;
		const AFGBuildableRailroadTrack* Track = Route[Index] ? Route[Index]->GetTrack() : nullptr;
		DistanceToEnd += Track ? Track->GetLength() : 0.f;
	}
	FRailroadPathFindingResult Result;
	Result.Locomotive = Train->GetMultipleUnitMaster();
	Result.Goal = Route.Last();
	Result.Path = Path;
	Result.Result = ERailroadPathFindingResult::RPFR_Success;
	if (!Train->mAtcData.SetPath(Result))
	{
		return false;
	}
	Train->GotoSelfDrivingState(ESelfDrivingLocomotiveState::SDLS_FollowPath);
	return true;
}

bool FSTPlatformAccess::DockWhereItStands(AFGTrain* Train, AFGLocomotive* Locomotive, UFGRailroadTrackConnectionComponent* Ahead, AFGBuildableRailroadStation* Station)
{
	if (!IsValid(Train) || !IsValid(Locomotive) || !Ahead || !IsValid(Station))
	{
		return false;
	}
	// Switching autopilot on clears the path; switching it off had cleared the lead too.
	if (!Train->IsSelfDrivingEnabled())
	{
		Train->SetSelfDrivingEnabled(true);
	}
	if (Train->mMultipleUnitMaster != Locomotive)
	{
		Train->mMultipleUnitMaster = Locomotive;
		Train->OnMultipleUnitMasterChanged();
	}
	FRailroadPathSharedPtr Path = MakeShared<FRailroadPath>();
	Path->Station = Station;
	Path->PathPoints.SetNum(1);
	Path->PathPoints[0].TrackConnection = Ahead;
	Path->PathPoints[0].Distance = 0.f;
	FRailroadPathFindingResult Result;
	Result.Locomotive = Locomotive;
	Result.Goal = Ahead;
	Result.Path = Path;
	Result.Result = ERailroadPathFindingResult::RPFR_Success;
	if (!Train->mAtcData.SetPath(Result))
	{
		return false;
	}
	Train->GotoSelfDrivingState(ESelfDrivingLocomotiveState::SDLS_FollowPath);
	return true;
}

bool FSTPlatformAccess::IsFollowing(const AFGTrain* Train, const UFGRailroadTrackConnectionComponent* Goal)
{
	return IsValid(Train) && Train->mSelfDrivingData.State == ESelfDrivingLocomotiveState::SDLS_FollowPath && Train->mAtcData.HasPath()
		&& Train->mAtcData.Path->PathPoints.Num() > 0 && Train->mAtcData.Path->PathPoints.Last().TrackConnection.Get() == Goal;
}

bool FSTPlatformAccess::PathRunsOver(const AFGTrain* Train, const TSet<const AFGBuildableRailroadTrack*>& Tracks)
{
	if (!IsValid(Train) || !Train->mAtcData.HasPath())
	{
		return false;
	}
	const TArray<FRailroadPathPoint>& Points = Train->mAtcData.Path->PathPoints;
	for (int32 Index = FMath::Max(Train->mAtcData.CurrentPathSegment, 0); Index < Points.Num(); ++Index)
	{
		const UFGRailroadTrackConnectionComponent* Connection = Points[Index].TrackConnection.Get();
		if (Connection && Tracks.Contains(Connection->GetTrack()))
		{
			return true;
		}
	}
	return false;
}

void FSTPlatformAccess::SetDockStay(AFGBuildableRailroadStation* Station, bool bHold, float Seconds)
{
	if (!IsValid(Station))
	{
		return;
	}
	FTrainDockingRuleSet& Rules = Station->mCurrentDockedWithRuleSet;
	if (bHold)
	{
		// Fully unload and the duration both: it unloads whatever fits and waits out the duration.
		Rules.DockingDefinition = ETrainDockingDefinition::TDD_FullyLoadUnload;
		Rules.IsDurationAndRule = true;
		Rules.DockForDuration = Station->mCurrentDockForDuration + Seconds;
		return;
	}
	Rules.DockingDefinition = ETrainDockingDefinition::TDD_LoadUnloadOnce;
	Rules.IsDurationAndRule = false;
	Rules.DockForDuration = 0.f;
}

bool FSTPlatformAccess::IsDockStayHeld(const AFGBuildableRailroadStation* Station)
{
	if (!IsValid(Station))
	{
		return false;
	}
	const FTrainDockingRuleSet& Rules = Station->mCurrentDockedWithRuleSet;
	return Rules.DockingDefinition == ETrainDockingDefinition::TDD_FullyLoadUnload && Rules.IsDurationAndRule && Rules.DockForDuration > 0.f;
}

AFGLocomotive* FSTPlatformAccess::GetDockingLocomotive(const AFGBuildableRailroadStation* Station)
{
	return IsValid(Station) ? Station->mDockingLocomotive.Get() : nullptr;
}

int32 FSTPlatformAccess::GetDockingPlatformCount(const AFGBuildableRailroadStation* Station)
{
	return IsValid(Station) ? Station->mDockedPlatformList.Num() : 0;
}

AFGBuildableRailroadStation* FSTPlatformAccess::GetDockedAtStation(const AFGTrain* Train)
{
	return IsValid(Train) ? Train->mDockedAtStation.Get() : nullptr;
}

void FSTPlatformAccess::HoldSignal(AFGBuildableRailroadSignal* Signal, bool bHold)
{
	if (!IsValid(Signal))
	{
		return;
	}
	if (bHold)
	{
		ShowStop(Signal);
		return;
	}
	Signal->UpdateAspect();
}

void FSTPlatformAccess::GuardConnection(AFGBuildableRailroadSignal* Signal, UFGRailroadTrackConnectionComponent* Connection)
{
	if (IsValid(Signal) && Connection)
	{
		Signal->AddGuardedConnection(Connection);
	}
}

void FSTPlatformAccess::ShowStop(AFGBuildableRailroadSignal* Signal)
{
	const ERailroadSignalAspect Previous = Signal->mAspect;
	if (Previous == ERailroadSignalAspect::RSA_Stop)
	{
		return;
	}
	Signal->mAspect = ERailroadSignalAspect::RSA_Stop;
	// Its lights and sounds, as when the aspect arrives on a client (the game doesn't export the function behind it).
	if (UFunction* OnRep = Signal->FindFunction(TEXT("OnRep_Aspect")))
	{
		ERailroadSignalAspect Params = Previous;
		Signal->ProcessEvent(OnRep, &Params);
	}
}

void FSTPlatformAccess::InstallSignalHook()
{
#if WITH_EDITOR
	ST_LOG(Log, TEXT("Editor build: signal hold hook not installed"));
#else
	static bool bInstalled = false;
	if (bInstalled)
	{
		return;
	}
	bInstalled = true;
	SUBSCRIBE_METHOD_AFTER(AFGBuildableRailroadSignal::UpdateAspect, [](AFGBuildableRailroadSignal* Self)
	{
		ST_PERF_SCOPE(SignalHook);
		if (Self && STDepots::IsHeld(Self))
		{
			ShowStop(Self);
		}
	});
	ST_LOG(Log, TEXT("Signal hold hook installed"));
#endif
}

void FSTPlatformAccess::InstallTransferCheck()
{
#if WITH_EDITOR
	ST_LOG(Log, TEXT("Editor build: transfer check not installed"));
#else
	static bool bInstalled = false;
	if (bInstalled)
	{
		return;
	}
	bInstalled = true;
	// The game sets the platform's load and unload item filters for a docked car here; its transfer and its check for a
	// finished transfer both read them.
	SUBSCRIBE_METHOD_AFTER(AFGBuildableTrainPlatformCargo::EvaluateRuleSet, [](AFGBuildableTrainPlatformCargo* Self)
	{
		ST_PERF_SCOPE(TransferHook);
		if (Self && Self->HasAuthority())
		{
			LimitTransfer(Self);
		}
	});
	ST_LOG(Log, TEXT("Transfer check installed"));
#endif
}

void FSTPlatformAccess::LimitTransfer(AFGBuildableTrainPlatformCargo* Platform)
{
	const ASTSubsystem* Subsystem = ASTSubsystem::Get(Platform);
	if (!Subsystem || Subsystem->GetSettings().bObserveOnly)
	{
		return;
	}
	const FSTPlatformConfig* Config = Subsystem->FindPlatformConfig(Platform);
	const AFGFreightWagon* Car = Cast<AFGFreightWagon>(Platform->mDockedRailroadVehicle);
	// A platform SmartTrains doesn't use (no role, or Off): a train it manages moves nothing there, as its plans never
	// do; other trains as the game has it.
	const bool bUsed = Config && Config->Role != ESTRole::Off;
	if (!bUsed)
	{
		const FSTTrainState* State = Car ? Subsystem->FindTrainState(Car->GetTrain()) : nullptr;
		if (!State || !State->bManaged)
		{
			return;
		}
	}
	const bool bLoad = Platform->GetIsInLoadMode();
	// A supplier never takes cargo in and a consumer or sink never gives it out, whatever switched the platform's mode.
	const bool bOwnWay = bUsed && (bLoad ? Config->Role == ESTRole::Supply : STNames::Unloads(Config->Role));
	TArray<TSubclassOf<UFGItemDescriptor>> Allowed;
	if (bOwnWay)
	{
		for (const FSTItemRule& Rule : Config->Items)
		{
			// An any-item rule takes everything.
			if (!Rule.Item)
			{
				return;
			}
			Allowed.AddUnique(Rule.Item);
		}
		if (Allowed.Num() == 0)
		{
			return;
		}
	}
	// A car holding an item the platform isn't set to loads nothing: cars never mix items, but for the items one platform
	// is set to together.
	FString Mixed;
	if (bLoad && bOwnWay && Car && Car->GetFreightInventory())
	{
		TArray<FInventoryStack> Held;
		Car->GetFreightInventory()->GetInventoryStacks(Held);
		for (const FInventoryStack& Stack : Held)
		{
			const TSubclassOf<UFGItemDescriptor> Item = Stack.Item.GetItemClass();
			if (Item && !Allowed.Contains(Item))
			{
				Mixed = UFGItemDescriptor::GetItemName(Item).ToString();
				Allowed.Reset();
				break;
			}
		}
	}
	const TSubclassOf<UFGItemDescriptor> Nothing = UFGNoneDescriptor::StaticClass();
	TArray<TSubclassOf<UFGItemDescriptor>>& Filter = bLoad ? Platform->mLoadItemFilter : Platform->mUnloadItemFilter;
	// Already blocked (Freight Car Control's skip, or a timetable rule of none).
	if (Filter.Contains(Nothing))
	{
		return;
	}
	TArray<TSubclassOf<UFGItemDescriptor>> Kept;
	for (const TSubclassOf<UFGItemDescriptor>& Item : Allowed)
	{
		// The game's "any item" filter is the base UFGItemDescriptor class, so an entry matches its subclasses.
		const bool bPasses = Filter.Num() == 0 || Filter.ContainsByPredicate([&Item](const TSubclassOf<UFGItemDescriptor>& Entry)
		{
			return Entry && Item->IsChildOf(Entry);
		});
		if (bPasses)
		{
			Kept.Add(Item);
		}
	}
	// What the side giving holds that the platform doesn't take, for the log.
	const UFGInventoryComponent* From = bLoad ? Platform->GetInventory() : (Car ? Car->GetFreightInventory() : nullptr);
	TSet<FString> Refused;
	if (From)
	{
		TArray<FInventoryStack> Stacks;
		From->GetInventoryStacks(Stacks);
		for (const FInventoryStack& Stack : Stacks)
		{
			const TSubclassOf<UFGItemDescriptor> Item = Stack.Item.GetItemClass();
			if (Item && !Kept.Contains(Item))
			{
				Refused.Add(UFGItemDescriptor::GetItemName(Item).ToString());
			}
		}
	}
	if (Kept.Num() == 0)
	{
		Filter.Reset();
		Filter.Add(Nothing);
		Platform->mTransferBlockedByNoneFilter = true;
		Platform->mHasFullyLoadUnloadRule = false;
	}
	else
	{
		Filter = Kept;
	}
	if (Refused.Num() > 0)
	{
		ST_LOG(Log, TEXT("TRANSFER %s, %s: won't %s %s; the platform is set to %s%s"), *GetNameSafe(Platform), *STLayout::Name(Car ? Car->GetTrain() : nullptr),
			bLoad ? TEXT("load") : TEXT("unload"), *FString::Join(Refused.Array(), TEXT(", ")), Config ? *STNames::Settings(Config->Role, Config->Items) : TEXT("nothing"),
			!bUsed ? TEXT(", where a managed train moves nothing") : !Mixed.IsEmpty() ? *FString::Printf(TEXT(", and the car holds %s"), *Mixed)
			: bOwnWay ? TEXT("") : bLoad ? TEXT(", which never gives cargo to a train") : TEXT(", which never takes cargo from a train"));
	}
}

void FSTPlatformAccess::CountConnections(const AFGBuildableTrainPlatformCargo* Platform, int32& OutInputs, int32& OutOutputs)
{
	OutInputs = 0;
	OutOutputs = 0;
	if (!Platform)
	{
		return;
	}
	TInlineComponentArray<UFGFactoryConnectionComponent*> Belts;
	Platform->GetComponents(Belts);
	for (const UFGFactoryConnectionComponent* Belt : Belts)
	{
		if (!Belt || !Belt->IsConnected())
		{
			continue;
		}
		if (Belt->GetDirection() == EFactoryConnectionDirection::FCD_INPUT)
		{
			++OutInputs;
		}
		else if (Belt->GetDirection() == EFactoryConnectionDirection::FCD_OUTPUT)
		{
			++OutOutputs;
		}
	}
	for (const UFGPipeConnectionComponent* Pipe : Platform->mPipeInputConnections)
	{
		OutInputs += Pipe && Pipe->IsConnected() ? 1 : 0;
	}
	for (const UFGPipeConnectionComponent* Pipe : Platform->mPipeOutputConnections)
	{
		OutOutputs += Pipe && Pipe->IsConnected() ? 1 : 0;
	}
}

TArray<UFGPipeConnectionComponent*> FSTPlatformAccess::GetPipeConnections(const AFGBuildableTrainPlatformCargo* Platform, bool bInputs)
{
	TArray<UFGPipeConnectionComponent*> Out;
	if (Platform)
	{
		for (UFGPipeConnectionComponent* Pipe : bInputs ? Platform->mPipeInputConnections : Platform->mPipeOutputConnections)
		{
			if (Pipe && Pipe->IsConnected())
			{
				Out.Add(Pipe);
			}
		}
	}
	return Out;
}

int32 FSTPlatformAccess::GetAttachmentOutputIndex(const AFGBuildableConveyorAttachment* Attachment, const UFGFactoryConnectionComponent* Connection)
{
	return Attachment ? Attachment->mOutputs.IndexOfByKey(Connection) : INDEX_NONE;
}

void FSTPlatformAccess::GetDockConnections(const AFGBuildableDockingStation* Station, bool bInputs, TArray<UFGFactoryConnectionComponent*>& OutBelts,
	TArray<UFGPipeConnectionComponent*>& OutPipes)
{
	if (!Station)
	{
		return;
	}
	// Inputs: its storage inputs when it lists them, else every input but the fuel ones.
	TInlineComponentArray<UFGFactoryConnectionComponent*> Belts;
	Station->GetComponents(Belts);
	const EFactoryConnectionDirection Wanted = bInputs ? EFactoryConnectionDirection::FCD_INPUT : EFactoryConnectionDirection::FCD_OUTPUT;
	for (UFGFactoryConnectionComponent* Belt : Belts)
	{
		const bool bStorage = !bInputs || Station->mStorageInputConnections.Num() == 0 || Station->mStorageInputConnections.Contains(Belt);
		if (Belt && Belt->IsConnected() && Belt->GetDirection() == Wanted && bStorage && !IsDockFuel(Station, Belt))
		{
			OutBelts.AddUnique(Belt);
		}
	}
	for (const FDockingStationTaggedFluidConnection& Tagged : bInputs ? Station->mFluidInputConnections : Station->mFluidOutputConnections)
	{
		if (Tagged.Connection && Tagged.Connection->IsConnected())
		{
			OutPipes.AddUnique(Tagged.Connection);
		}
	}
}

bool FSTPlatformAccess::IsDockFuel(const AFGBuildableDockingStation* Station, const UFGFactoryConnectionComponent* Connection)
{
	return Station && Connection && Station->mFuelConnections.Contains(Connection);
}

TArray<AFGBuildableTrainPlatform*> STLayout::GetPlatforms(const AFGBuildableRailroadStation* Station)
{
	TArray<AFGBuildableTrainPlatform*> Platforms;
	UFGTrainPlatformConnection* Connection = Station ? const_cast<AFGBuildableRailroadStation*>(Station)->GetStationOutputConnection() : nullptr;
	while (Connection && Platforms.Num() < 64)
	{
		UFGTrainPlatformConnection* Other = Connection->GetConnectedTo();
		AFGBuildableTrainPlatform* Platform = Other ? Other->GetPlatformOwner() : nullptr;
		if (!Platform || Platform->IsA<AFGBuildableRailroadStation>() || Platforms.Contains(Platform))
		{
			break;
		}
		Platforms.Add(Platform);
		Connection = Platform->GetConnectionInOppositeDirection(Other);
	}
	return Platforms;
}

bool STLayout::IsTrainAt(const AFGTrain* Train, const AFGTrainStationIdentifier* Station)
{
	AFGBuildableRailroadStation* Building = Station ? Station->GetStation() : nullptr;
	if (!Train || !Building)
	{
		return false;
	}
	TSet<const AFGBuildableRailroadTrack*> Tracks;
	Tracks.Add(Building->GetTrackPosition().Track.Get());
	for (const AFGBuildableTrainPlatform* Platform : GetPlatforms(Building))
	{
		Tracks.Add(Platform->GetTrackPosition().Track.Get());
	}
	Tracks.Remove(nullptr);
	for (const AFGRailroadVehicle* Vehicle : GetVehicles(Train))
	{
		if (Vehicle && Tracks.Contains(Vehicle->GetTrackPosition().Track.Get()))
		{
			return true;
		}
	}
	return false;
}

AFGBuildableRailroadStation* STLayout::FindStation(const AFGBuildableTrainPlatform* Platform, int32* OutIndex)
{
	if (!Platform)
	{
		return nullptr;
	}
	// Walks both ways along the chain to a station, then checks the platform is on its output side.
	TInlineComponentArray<UFGTrainPlatformConnection*> Connections;
	Platform->GetComponents(Connections);
	for (UFGTrainPlatformConnection* Connection : Connections)
	{
		UFGTrainPlatformConnection* Next = Connection;
		for (int32 Step = 0; Step < 64 && Next; ++Step)
		{
			UFGTrainPlatformConnection* Other = Next->GetConnectedTo();
			AFGBuildableTrainPlatform* Neighbour = Other ? Other->GetPlatformOwner() : nullptr;
			if (!Neighbour)
			{
				break;
			}
			if (AFGBuildableRailroadStation* Station = Cast<AFGBuildableRailroadStation>(Neighbour))
			{
				const int32 Index = GetPlatforms(Station).IndexOfByKey(Platform);
				if (Index != INDEX_NONE)
				{
					if (OutIndex)
					{
						*OutIndex = Index;
					}
					return Station;
				}
				break;
			}
			Next = Neighbour->GetConnectionInOppositeDirection(Other);
		}
	}
	return nullptr;
}

FString STLayout::GetLayoutKey(const AFGTrain* Train)
{
	TArray<FString> Parts;
	for (const AFGRailroadVehicle* Vehicle : GetVehicles(Train))
	{
		FString Name = GetNameSafe(Vehicle ? Vehicle->GetClass() : nullptr);
		Name.RemoveFromStart(TEXT("BP_"));
		Name.RemoveFromStart(TEXT("Build_"));
		Name.RemoveFromEnd(TEXT("_C"));
		Parts.Add(Name);
	}
	const FString Forward = FString::Join(Parts, TEXT("-"));
	Algo::Reverse(Parts);
	const FString Backward = FString::Join(Parts, TEXT("-"));
	return Forward < Backward ? Forward : Backward;
}

float STLayout::GetTrainLength(const AFGTrain* Train)
{
	float Length = 0.f;
	for (const AFGRailroadVehicle* Vehicle : GetVehicles(Train))
	{
		Length += Vehicle ? Vehicle->GetLength() : 0.f;
	}
	return Length;
}

TArray<AFGRailroadVehicle*> STLayout::GetVehicles(const AFGTrain* Train)
{
	TArray<AFGRailroadVehicle*> Vehicles;
	AFGRailroadVehicle* Current = Train ? Train->GetFirstVehicle() : nullptr;
	const AFGRailroadVehicle* Previous = nullptr;
	while (Current && Vehicles.Num() < 256 && !Vehicles.Contains(Current))
	{
		Vehicles.Add(Current);
		AFGRailroadVehicle* Front = Current->GetCoupledVehicleAt(ERailroadVehicleCoupler::RVC_FRONT);
		AFGRailroadVehicle* Back = Current->GetCoupledVehicleAt(ERailroadVehicleCoupler::RVC_BACK);
		AFGRailroadVehicle* Next = Front && Front != Previous ? Front : (Back != Previous ? Back : nullptr);
		Previous = Current;
		Current = Next;
	}
	return Vehicles;
}

TArray<AFGFreightWagon*> STLayout::GetCars(const AFGTrain* Train)
{
	TArray<AFGFreightWagon*> Cars;
	for (AFGRailroadVehicle* Vehicle : GetVehicles(Train))
	{
		if (AFGFreightWagon* Car = Cast<AFGFreightWagon>(Vehicle))
		{
			Cars.Add(Car);
		}
	}
	return Cars;
}

TMap<UClass*, int32> STLayout::GetHeld(const UFGInventoryComponent* Inventory)
{
	TMap<UClass*, int32> Held;
	if (!Inventory)
	{
		return Held;
	}
	TArray<FInventoryStack> Stacks;
	Inventory->GetInventoryStacks(Stacks);
	for (const FInventoryStack& Stack : Stacks)
	{
		if (Stack.HasItems() && Stack.Item.GetItemClass())
		{
			Held.FindOrAdd(Stack.Item.GetItemClass()) += Stack.NumItems;
		}
	}
	return Held;
}

TMap<UClass*, int32> STLayout::GetCarCargo(const AFGFreightWagon* Car)
{
	return GetHeld(Car ? Car->GetFreightInventory() : nullptr);
}

double STLayout::GetFillShare(const AFGTrain* Train)
{
	double Sum = 0.0;
	int32 Cars = 0;
	for (const AFGFreightWagon* Car : GetCars(Train))
	{
		if (Car->GetFreightInventory())
		{
			++Cars;
			Sum += GetCarFill(Car);
		}
	}
	return Cars > 0 ? Sum / Cars : 0.0;
}

double STLayout::GetCarFill(const AFGFreightWagon* Car)
{
	double Share = 0.0;
	for (const TPair<UClass*, int32>& Held : GetCarCargo(Car))
	{
		const double Capacity = GetCarCapacity(Car, Held.Key);
		Share += Capacity > 0.0 ? Held.Value / Capacity : 0.0;
	}
	return FMath::Min(1.0, Share);
}

double STLayout::GetCarRoom(const AFGFreightWagon* Car, TSubclassOf<UFGItemDescriptor> Item)
{
	const UFGInventoryComponent* Inventory = Car ? Car->GetFreightInventory() : nullptr;
	if (!Item || !Inventory || STNames::IsFluid(Item))
	{
		return FMath::Max(0.0, 1.0 - GetCarFill(Car)) * GetCarCapacity(Car, Item);
	}
	// Platforms load whole stacks, each into an empty slot: a part-filled slot takes no more.
	int32 Empty = 0;
	for (int32 Index = 0; Index < Inventory->GetSizeLinear(); ++Index)
	{
		Empty += Inventory->IsIndexEmpty(Index) ? 1 : 0;
	}
	return static_cast<double>(Empty) * GetCarSlotAmount(Car, Item);
}

TArray<AFGRailroadVehicle*> STLayout::GetVehiclesBehind(const AFGLocomotive* Locomotive)
{
	TArray<AFGRailroadVehicle*> Vehicles;
	if (!Locomotive)
	{
		return Vehicles;
	}
	const bool bReversed = Locomotive->IsOrientationReversed();
	AFGRailroadVehicle* Current = Locomotive->GetCoupledVehicleAt(ERailroadVehicleCoupler::RVC_BACK);
	while (Current && Vehicles.Num() < 256 && !Vehicles.Contains(Current) && Current != Locomotive)
	{
		Vehicles.Add(Current);
		const bool bSameWay = Current->IsOrientationReversed() == bReversed;
		Current = Current->GetCoupledVehicleAt(bSameWay ? ERailroadVehicleCoupler::RVC_BACK : ERailroadVehicleCoupler::RVC_FRONT);
	}
	return Vehicles;
}

TArray<AFGLocomotive*> STLayout::GetPossibleDockingLocomotives(const AFGTrain* Train)
{
	TArray<AFGLocomotive*> Result;
	if (!Train)
	{
		return Result;
	}
	if (AFGLocomotive* Master = Train->GetMultipleUnitMaster())
	{
		Result.Add(Master);
	}
	const TArray<AFGRailroadVehicle*> Vehicles = GetVehicles(Train);
	if (Vehicles.Num() == 0)
	{
		return Result;
	}
	for (AFGRailroadVehicle* End : {Vehicles[0], Vehicles.Last()})
	{
		AFGLocomotive* Locomotive = Cast<AFGLocomotive>(End);
		if (!Locomotive || Result.Contains(Locomotive))
		{
			continue;
		}
		// A locomotive leads from this end only if the rest of the train is behind it.
		if (Vehicles.Num() == 1 || GetVehiclesBehind(Locomotive).Num() == Vehicles.Num() - 1)
		{
			Result.Add(Locomotive);
		}
	}
	return Result;
}

EFreightCargoType STLayout::GetCargoType(const AFGFreightWagon* Car)
{
	const UFGInventoryComponent* Inventory = Car ? Car->GetFreightInventory() : nullptr;
	if (!Inventory || Inventory->IsEmpty())
	{
		return EFreightCargoType::FCT_NONE;
	}
	return Car->GetFreightCargoType();
}

int32 STLayout::GetCapacity(const UFGInventoryComponent* Inventory, TSubclassOf<UFGItemDescriptor> Item)
{
	if (!Inventory || !Item)
	{
		return 0;
	}
	int64 Total = 0;
	for (int32 Index = 0; Index < Inventory->GetSizeLinear(); ++Index)
	{
		Total += Inventory->GetSlotSize(Index, Item);
	}
	return static_cast<int32>(FMath::Min<int64>(Total, MAX_int32));
}

int32 STLayout::GetSlotSize(const UFGInventoryComponent* Inventory, TSubclassOf<UFGItemDescriptor> Item)
{
	if (!Item)
	{
		return 1;
	}
	if (!Inventory || Inventory->GetSizeLinear() == 0)
	{
		return FMath::Max(1, UFGItemDescriptor::GetStackSize(Item));
	}
	return FMath::Max(1, Inventory->GetSlotSize(0, Item));
}

int32 STLayout::GetWagonSlots(const AFGFreightWagon* Wagon)
{
	static const FIntProperty* Property = FindFProperty<FIntProperty>(AFGFreightWagon::StaticClass(), TEXT("mInventorySize"));
	const int32 Slots = Property && Wagon ? Property->GetPropertyValue_InContainer(Wagon) : 0;
	return Slots > 0 ? Slots : 32;
}

int64 STLayout::GetWagonFluidCapacity(const AFGFreightWagon* Wagon)
{
	const int64 Capacity = Wagon ? Wagon->GetScaledFluidStackSize() : 0;
	// Logged once, from the first wagon seen.
	static bool bLogged = false;
	if (Wagon && !bLogged)
	{
		bLogged = true;
		ST_LOG(Log, TEXT("Freight car size: %d slots, %lld fluid (%s)"), GetWagonSlots(Wagon), Capacity, *GetNameSafe(Wagon->GetClass()));
	}
	return Capacity > 0 ? Capacity : 1600000;
}

float STLayout::GetTrainSpeed(const AFGTrain* Train)
{
	const AFGRailroadVehicle* First = Train ? Train->GetFirstVehicle() : nullptr;
	const UFGRailroadVehicleMovementComponent* Movement = First ? First->GetRailroadVehicleMovementComponent() : nullptr;
	return Movement ? FMath::Abs(Movement->GetForwardSpeed()) : 0.f;
}

double STLayout::GetCarCapacity(const AFGFreightWagon* Wagon, TSubclassOf<UFGItemDescriptor> Item)
{
	if (!Item)
	{
		return 0.0;
	}
	return STNames::IsFluid(Item) ? static_cast<double>(GetWagonFluidCapacity(Wagon))
		: static_cast<double>(GetWagonSlots(Wagon)) * FMath::Max(1, UFGItemDescriptor::GetStackSize(Item));
}

double STLayout::GetCarSlotAmount(const AFGFreightWagon* Wagon, TSubclassOf<UFGItemDescriptor> Item)
{
	if (!Item)
	{
		return 1.0;
	}
	return STNames::IsFluid(Item) ? static_cast<double>(GetWagonFluidCapacity(Wagon)) / GetWagonSlots(Wagon)
		: static_cast<double>(FMath::Max(1, UFGItemDescriptor::GetStackSize(Item)));
}

bool STLayout::ItemFitsCargoType(TSubclassOf<UFGItemDescriptor> Item, EFreightCargoType Type)
{
	if (Type == EFreightCargoType::FCT_NONE || !Item)
	{
		return true;
	}
	return STNames::IsFluid(Item) == (Type == EFreightCargoType::FCT_Liquid);
}

EFreightCargoType STLayout::GetPlatformCargoType(const AFGBuildableTrainPlatformCargo* Platform)
{
	return FSTPlatformAccess::GetCargoType(Platform);
}

bool STLayout::CanMoveCargo(const AFGBuildableTrainPlatformCargo* Platform)
{
	if (!Platform)
	{
		return false;
	}
	const UFGInventoryComponent* Inventory = Platform->GetInventory();
	TInlineComponentArray<UFGFactoryConnectionComponent*> Belts;
	Platform->GetComponents(Belts);
	TInlineComponentArray<UFGPipeConnectionComponent*> Pipes;
	Platform->GetComponents(Pipes);
	return Inventory && Inventory->GetSizeLinear() > 0 && Belts.Num() + Pipes.Num() > 0;
}

AFGTrainStationIdentifier* STLayout::GetIdentifier(const AFGBuildableRailroadStation* Station)
{
	return Station ? Station->GetStationIdentifier() : nullptr;
}

FString STLayout::Name(const AFGTrainStationIdentifier* Station)
{
	return Station ? Station->GetStationName().ToString() : FString(TEXT("?"));
}

FString STLayout::Name(const AFGBuildableRailroadStation* Station)
{
	return Name(GetIdentifier(Station));
}

FString STLayout::DescribePlatform(const AFGBuildableTrainPlatform* Platform)
{
	int32 Index = INDEX_NONE;
	const AFGBuildableRailroadStation* Station = Platform ? FindStation(Platform, &Index) : nullptr;
	return Station ? FString::Printf(TEXT("P%d of %s"), Index + 1, *Name(Station)) : GetNameSafe(Platform);
}

namespace
{
	// How many trains carry each name, counted once per frame (on the game thread).
	TMap<FString, int32> GTrainNameCounts;
	uint64 GTrainNameFrame = MAX_uint64;
	TWeakObjectPtr<UWorld> GTrainNameWorld;

	bool IsTrainNameShared(const AFGTrain* Train, const FString& Name)
	{
		UWorld* World = Train->GetWorld();
		if (!World || !IsInGameThread())
		{
			return false;
		}
		if (GTrainNameFrame != GFrameCounter || GTrainNameWorld.Get() != World)
		{
			GTrainNameCounts.Reset();
			GTrainNameFrame = GFrameCounter;
			GTrainNameWorld = World;
			for (TActorIterator<AFGTrain> It(World); It; ++It)
			{
				++GTrainNameCounts.FindOrAdd(It->GetTrainName().ToString());
			}
		}
		return GTrainNameCounts.FindRef(Name) > 1;
	}
}

FString STLayout::Name(const AFGTrain* Train)
{
	if (!Train)
	{
		return TEXT("?");
	}
	// Trains sharing a name (every train nobody named is "Train") get the end of their actor's name, which the save
	// keeps, so log lines and menus tell them apart; Auto Trains names them the same way.
	const FString Name = Train->GetTrainName().ToString();
	return IsTrainNameShared(Train, Name) ? FString::Printf(TEXT("%s #%s"), *Name, *Train->GetName().Right(4)) : Name;
}

FString STLayout::DescribeVehicle(const AFGTrain* Train, const AFGRailroadVehicle* Vehicle)
{
	if (!Vehicle)
	{
		return TEXT("-");
	}
	int32 CarNumber = 0;
	for (const AFGRailroadVehicle* Each : GetVehicles(Train))
	{
		if (Each && Each->IsA<AFGFreightWagon>())
		{
			++CarNumber;
		}
		if (Each == Vehicle)
		{
			return Vehicle->IsA<AFGFreightWagon>() ? FString::Printf(TEXT("car %d"), CarNumber) : FString(TEXT("loco"));
		}
	}
	return Vehicle->GetName();
}
