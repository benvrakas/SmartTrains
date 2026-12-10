#include "STChatCommand.h"
#include "Buildables/FGBuildableConveyorAttachment.h"
#include "Buildables/FGBuildableMAM.h"
#include "Buildables/FGBuildablePortalBase.h"
#include "Buildables/FGBuildableResourceSink.h"
#include "Buildables/FGBuildableResourceSinkShop.h"
#include "Buildables/FGBuildableSpaceElevator.h"
#include "Buildables/FGBuildableTradingPost.h"
#include "Components/SplineComponent.h"
#include "Buildables/FGBuildableConveyorBase.h"
#include "Buildables/FGBuildablePipeline.h"
#include "Buildables/FGBuildablePipelineAttachment.h"
#include "Buildables/FGBuildableRailroadStation.h"
#include "FGConveyorChainActor.h"
#include "FGConveyorItem.h"
#include "FGFluidIntegrantInterface.h"
#include "FGInventoryComponent.h"
#include "FGPipeConnectionComponent.h"
#include "FGPipeSubsystem.h"
#include "Buildables/FGBuildableTrainPlatformCargo.h"
#include "Command/CommandSender.h"
#include "EngineUtils.h"
#include "FGCharacterPlayer.h"
#include "FGPlayerController.h"
#include "FGRailroadSubsystem.h"
#include "FGRailroadVehicle.h"
#include "FGTrain.h"
#include "FGTrainStationIdentifier.h"
#include "GameFramework/PlayerState.h"
#include "Resources/FGItemDescriptor.h"
#include "SmartTrains.h"
#include "STAccess.h"
#include "STConfig.h"
#include "STLayout.h"
#include "STMigration.h"
#include "STRemoteCallObject.h"
#include "STSubsystem.h"
#include "UObject/UObjectIterator.h"

namespace
{
	FString SenderName(UCommandSender* Sender)
	{
		const AFGPlayerController* Controller = Sender ? Sender->GetPlayer() : nullptr;
		const APlayerState* State = Controller ? Controller->GetPlayerState<APlayerState>() : nullptr;
		return State ? State->GetPlayerName() : FString(TEXT("server"));
	}

	void Send(UCommandSender* Sender, const TArray<FString>& Lines, const FLinearColor& Color = FLinearColor::White)
	{
		for (const FString& Line : Lines)
		{
			Sender->SendChatMessage(Line, Color);
		}
	}

	// The actor of class T nearest to where the player looks, within 60 m and 12 m of the line of sight.
	template <typename T>
	T* FindAimed(UCommandSender* Sender)
	{
		AFGPlayerController* Controller = Sender ? Sender->GetPlayer() : nullptr;
		UWorld* World = Controller ? Controller->GetWorld() : nullptr;
		if (!World)
		{
			return nullptr;
		}
		FVector Origin;
		FRotator Rotation;
		Controller->GetPlayerViewPoint(Origin, Rotation);
		const FVector Direction = Rotation.Vector();
		T* Best = nullptr;
		double BestScore = TNumericLimits<double>::Max();
		for (TActorIterator<T> It(World); It; ++It)
		{
			const FVector Offset = It->GetActorLocation() - Origin;
			const double Along = FVector::DotProduct(Offset, Direction);
			if (Along < 0.0 || Along > 6000.0)
			{
				continue;
			}
			const double Across = (Offset - Direction * Along).Size();
			if (Across > 1200.0)
			{
				continue;
			}
			const double Score = Across + Along * 0.1;
			if (Score < BestScore)
			{
				BestScore = Score;
				Best = *It;
			}
		}
		return Best;
	}

	// The train the player drives, else the one they look at.
	AFGTrain* FindTrain(UCommandSender* Sender)
	{
		AFGPlayerController* Controller = Sender ? Sender->GetPlayer() : nullptr;
		const AFGCharacterPlayer* Character = Controller ? Cast<AFGCharacterPlayer>(Controller->GetCharacter()) : nullptr;
		const AFGRailroadVehicle* Vehicle = Character ? Cast<AFGRailroadVehicle>(Character->GetDrivenVehicle()) : nullptr;
		if (!Vehicle && Controller)
		{
			Vehicle = Cast<AFGRailroadVehicle>(Controller->GetPawn());
		}
		if (!Vehicle)
		{
			Vehicle = FindAimed<AFGRailroadVehicle>(Sender);
		}
		return Vehicle ? Vehicle->GetTrain() : nullptr;
	}

	// The station the player looks at, directly or through one of its platforms.
	AFGTrainStationIdentifier* FindStation(UCommandSender* Sender)
	{
		const AFGBuildableRailroadStation* Station = FindAimed<AFGBuildableRailroadStation>(Sender);
		AFGBuildableTrainPlatformCargo* Platform = FindAimed<AFGBuildableTrainPlatformCargo>(Sender);
		AFGPlayerController* Controller = Sender ? Sender->GetPlayer() : nullptr;
		FVector Origin = FVector::ZeroVector;
		FRotator Rotation;
		if (Controller)
		{
			Controller->GetPlayerViewPoint(Origin, Rotation);
		}
		if (Platform && (!Station || FVector::DistSquared(Platform->GetActorLocation(), Origin) < FVector::DistSquared(Station->GetActorLocation(), Origin)))
		{
			Station = STLayout::FindStation(Platform);
		}
		return STLayout::GetIdentifier(Station);
	}

	AFGTrainStationIdentifier* FindStationByName(UWorld* World, const FString& Name)
	{
		AFGRailroadSubsystem* Railroad = AFGRailroadSubsystem::Get(World);
		TArray<AFGTrainStationIdentifier*> Stations;
		if (Railroad)
		{
			Railroad->GetAllTrainStations(Stations);
		}
		AFGTrainStationIdentifier* Partial = nullptr;
		int32 Partials = 0;
		for (AFGTrainStationIdentifier* Station : Stations)
		{
			const FString StationName = STLayout::Name(Station);
			if (StationName.Equals(Name, ESearchCase::IgnoreCase))
			{
				return Station;
			}
			if (StationName.Contains(Name, ESearchCase::IgnoreCase))
			{
				Partial = Station;
				++Partials;
			}
		}
		return Partials == 1 ? Partial : nullptr;
	}

	// Finds an item by its display name: an exact match, else the only one containing Name. "any" is the any-item sink.
	bool FindItem(const FString& Name, TSubclassOf<UFGItemDescriptor>& OutItem, FString& OutError)
	{
		const FString Wanted = Name.TrimStartAndEnd();
		if (Wanted.Equals(TEXT("any"), ESearchCase::IgnoreCase) || Wanted.Equals(TEXT("anything"), ESearchCase::IgnoreCase))
		{
			OutItem = nullptr;
			return true;
		}
		TArray<UClass*> Partial;
		for (TObjectIterator<UClass> It; It; ++It)
		{
			UClass* Class = *It;
			if (!Class->IsChildOf(UFGItemDescriptor::StaticClass()) || Class->HasAnyClassFlags(CLASS_Abstract | CLASS_NewerVersionExists)
				|| Class->GetName().StartsWith(TEXT("SKEL_")) || Class->GetName().StartsWith(TEXT("REINST_")))
			{
				continue;
			}
			const FString ItemName = UFGItemDescriptor::GetItemName(Class).ToString();
			if (ItemName.IsEmpty())
			{
				continue;
			}
			if (ItemName.Equals(Wanted, ESearchCase::IgnoreCase))
			{
				OutItem = Class;
				return true;
			}
			if (ItemName.Contains(Wanted, ESearchCase::IgnoreCase))
			{
				Partial.AddUnique(Class);
			}
		}
		if (Partial.Num() == 1)
		{
			OutItem = Partial[0];
			return true;
		}
		OutError = Partial.Num() == 0 ? FString::Printf(TEXT("no item called '%s'"), *Wanted)
			: FString::Printf(TEXT("'%s' matches %d items, e.g. %s and %s"), *Wanted, Partial.Num(), *UFGItemDescriptor::GetItemName(Partial[0]).ToString(),
				*UFGItemDescriptor::GetItemName(Partial[1]).ToString());
		return false;
	}

	// Returns true if Sender may make the change; otherwise tells them why.
	bool Allowed(UCommandSender* Sender, const ASTSubsystem& Subsystem, STAccess::EChange Change, const TCHAR* Action)
	{
		FString Why;
		if (STAccess::MayChange(Subsystem, Sender ? Sender->GetPlayer() : nullptr, Change, Action, Why))
		{
			return true;
		}
		Sender->SendChatMessage(Why, FLinearColor::Red);
		return false;
	}

	bool IsOn(const FString& Word)
	{
		return Word.Equals(TEXT("on"), ESearchCase::IgnoreCase) || Word.Equals(TEXT("yes"), ESearchCase::IgnoreCase) || Word.Equals(TEXT("true"), ESearchCase::IgnoreCase);
	}

	// Largest radius /st clear takes. [m]
	constexpr double ClearMaxRadius = 1000.0;
	// Most items taken off one belt line in one go.
	constexpr int32 ClearMaxItemsPerChain = 100000;

	// What /st clear found (bApply false) or emptied.
	struct FClearCount
	{
		int32 BeltLines = 0;
		int64 BeltItems = 0;
		int32 Attachments = 0;
		int64 AttachmentItems = 0;
		int32 Buildings = 0;
		int64 BuildingItems = 0;
		int32 Pipes = 0;
		double Fluid = 0.0;
	};

	// Longest a belt, lift or pipe reaches from its actor location. [cm]
	constexpr double ClearReach = 10000.0;

	// Distance from Center to the actor: along its spline for belts and pipes, else its bounds, else its location (1.0
	// draws most buildings as instances, so they have no bounds of their own).
	double DistanceSquared(const AActor* Actor, const FVector& Center)
	{
		if (const USplineComponent* Spline = Actor->FindComponentByClass<USplineComponent>())
		{
			return FVector::DistSquared(Spline->FindLocationClosestToWorldLocation(Center, ESplineCoordinateSpace::World), Center);
		}
		const FBox Box = Actor->GetComponentsBoundingBox(true);
		return Box.IsValid ? Box.ComputeSquaredDistanceToPoint(Center) : FVector::DistSquared(Actor->GetActorLocation(), Center);
	}

	bool IsWithin(const AActor* Actor, const FVector& Center, double Radius)
	{
		return Actor && FVector::DistSquared(Actor->GetActorLocation(), Center) <= FMath::Square(Radius + ClearReach) && DistanceSquared(Actor, Center) <= Radius * Radius;
	}

	// Buildings /st clear leaves alone: game progress, coupons and portal fuel rather than goods.
	bool KeepsItsInventory(const AActor* Actor)
	{
		return Actor->IsA<AFGBuildableSpaceElevator>() || Actor->IsA<AFGBuildableTradingPost>() || Actor->IsA<AFGBuildableMAM>()
			|| Actor->IsA<AFGBuildableResourceSink>() || Actor->IsA<AFGBuildableResourceSinkShop>() || Actor->IsA<AFGBuildablePortalBase>();
	}

	int64 CountItems(const UFGInventoryComponent* Inventory)
	{
		int64 Count = 0;
		if (Inventory)
		{
			TArray<FInventoryStack> Stacks;
			Inventory->GetInventoryStacks(Stacks);
			for (const FInventoryStack& Stack : Stacks)
			{
				Count += Stack.NumItems;
			}
		}
		return Count;
	}

	int32 PipeNetwork(IFGFluidIntegrantInterface* Integrant)
	{
		for (const UFGPipeConnectionComponent* Connection : Integrant->GetPipeConnections())
		{
			if (Connection && Connection->GetPipeNetworkID() != INDEX_NONE)
			{
				return Connection->GetPipeNetworkID();
			}
		}
		return INDEX_NONE;
	}

	// Empties everything within Radius of Center: belts and lifts (their whole belt line, up to the next machine,
	// splitter or merger), every building inventory but power shard and Somersloop slots, and pipes, pumps, valves,
	// junctions and fluid buffers. bApply false only counts. A pipe network wholly inside is flushed with its fluid type.
	FClearCount ClearAround(UWorld* World, const FVector& Center, double Radius, bool bApply)
	{
		FClearCount Count;
		TSet<AFGConveyorChainActor*> Chains;
		TMap<int32, TArray<AActor*>> Inside;
		TMap<int32, int32> Total;
		for (TActorIterator<AFGBuildable> It(World); It; ++It)
		{
			AFGBuildable* Building = *It;
			if (IFGFluidIntegrantInterface* Integrant = Cast<IFGFluidIntegrantInterface>(Building))
			{
				const int32 Network = PipeNetwork(Integrant);
				++Total.FindOrAdd(Network);
				if (IsWithin(Building, Center, Radius))
				{
					Inside.FindOrAdd(Network).Add(Building);
					const FFluidBox* Box = Integrant->GetFluidBox();
					Count.Fluid += Box ? Box->Content : 0.0;
					++Count.Pipes;
				}
			}
			if (KeepsItsInventory(Building) || !IsWithin(Building, Center, Radius))
			{
				continue;
			}
			if (AFGBuildableConveyorBase* Belt = Cast<AFGBuildableConveyorBase>(Building))
			{
				if (AFGConveyorChainActor* Chain = Belt->GetConveyorChainActor())
				{
					Chains.Add(Chain);
				}
				else if (bApply)
				{
					Belt->EmptyBelt();
				}
				continue;
			}
			const AFGBuildableFactory* Factory = Cast<AFGBuildableFactory>(Building);
			const UFGInventoryComponent* Potential = Factory ? Factory->GetPotentialInventory() : nullptr;
			TInlineComponentArray<UFGInventoryComponent*> Inventories;
			Building->GetComponents(Inventories);
			int32 Emptied = 0;
			int64 Held = 0;
			for (UFGInventoryComponent* Inventory : Inventories)
			{
				if (!Inventory || Inventory == Potential)
				{
					continue;
				}
				++Emptied;
				Held += CountItems(Inventory);
				if (bApply)
				{
					Inventory->Empty();
				}
			}
			if (Emptied == 0)
			{
				continue;
			}
			if (Building->IsA<AFGBuildableConveyorAttachment>())
			{
				++Count.Attachments;
				Count.AttachmentItems += Held;
			}
			else
			{
				++Count.Buildings;
				Count.BuildingItems += Held;
			}
		}
		for (AFGConveyorChainActor* Chain : Chains)
		{
			++Count.BeltLines;
			if (!bApply)
			{
				Count.BeltItems += Chain->GetNumActualItems();
				continue;
			}
			for (int32 Taken = 0; Taken < ClearMaxItemsPerChain; ++Taken)
			{
				int32 Index = INDEX_NONE;
				const FConveyorBeltItem* Item = Chain->FindItemClosestToOffset(0.f, TNumericLimits<float>::Max(), false, Index);
				if (!Item || Index == INDEX_NONE)
				{
					break;
				}
				Chain->Factory_RemoveItemAt(Index, Item->Item.GetItemClass());
				++Count.BeltItems;
			}
		}
		AFGPipeSubsystem* Pipes = bApply ? AFGPipeSubsystem::Get(World) : nullptr;
		for (const TPair<int32, TArray<AActor*>>& Each : Inside)
		{
			if (!Pipes)
			{
				break;
			}
			if (Each.Key != INDEX_NONE && Each.Value.Num() == Total.FindRef(Each.Key))
			{
				Pipes->FlushPipeNetwork(Each.Key);
				continue;
			}
			for (AActor* Actor : Each.Value)
			{
				Pipes->FlushIntegrant(Actor);
			}
		}
		return Count;
	}

	FString DescribeClear(const FClearCount& Count)
	{
		return FString::Printf(TEXT("%d belt lines (%lld items), %d splitters, mergers and load balancers (%lld items), %d platforms, storage, machines and other buildings (%lld items; fluids in litres), %d pipes, pumps, valves, junctions and fluid buffers (%.0f m3)"),
			Count.BeltLines, Count.BeltItems, Count.Attachments, Count.AttachmentItems, Count.Buildings, Count.BuildingItems, Count.Pipes, Count.Fluid);
	}

	const TCHAR* Help[] = {
		TEXT("/st status | jobs | fit"),
		TEXT("/st monitor [text]   (consumers, suppliers and trains of the loop plan; text prints it in chat)"),
		TEXT("/st depots   (each depot signal's spot, or why it can't be used, and the train parked there)"),
		TEXT("/st platform [supply|demand|sink|off] [item, item...] | /st platform push|pull | /st platform priority low|medium|high | /st platform copy"),
		TEXT("/st station | /st station priority low|medium|high   (every Demand platform of the station)"),
		TEXT("/st distribution push|pull   (every Supply platform: its station's trains take its items to consumers, or consumers' loops fetch them)"),
		TEXT("/st setup [apply] [keepname]   (platform roles, items and a name for the station you look at, from its factory)"),
		TEXT("/st setup all [apply] [keepname]   (every station; report in Saved/SmartTrains; apply is admin only)"),
		TEXT("/st setup format <text> | words <loads> <unloads several> <unloads one> [both] | default   (how stations are named)"),
		TEXT("/st train [manage|unmanage] [keepvanilla on|off] [hold|resume]"),
		TEXT("/st patterns   (every consumer's pattern and the trains on its loop)"),
		TEXT("/st migrate   (opens the migration window)"),
		TEXT("/st migrate preview | apply all [rename | namesonly] [confirm] | apply stations 1,2 trains 3 | undo"),
		TEXT("/st testcopy [session name] | /st backup"),
		TEXT("/st settings | /st set <setting> <value>   (the server's settings; changing them is admin only)"),
		TEXT("/st emptycars | /st emptycars all confirm   (deletes the cargo of the train you drive or look at, or of every managed train; admin only)"),
		TEXT("/st clear <radius m> [confirm]   (deletes what belts, pipes, platforms, storage, machines and every other building around you hold, but power shards and Somersloops; admin only)"),
	};
}

ASTChatCommand::ASTChatCommand()
{
	CommandName = TEXT("st");
	Aliases.Add(TEXT("smarttrains"));
	MinNumberOfArguments = 0;
	bOnlyUsableByPlayer = false;
	Usage = NSLOCTEXT("SmartTrains", "ChatUsage", "/st help");
}

EExecutionStatus ASTChatCommand::ExecuteCommand_Implementation(UCommandSender* Sender, const TArray<FString>& Arguments, const FString& Label)
{
	ASTSubsystem* Subsystem = ASTSubsystem::Get(this);
	UWorld* World = GetWorld();
	if (!Subsystem || !World)
	{
		Sender->SendChatMessage(TEXT("SmartTrains isn't ready in this world."), FLinearColor::Red);
		return EExecutionStatus::UNCOMPLETED;
	}
	const FString Who = SenderName(Sender);
	const FString Verb = Arguments.Num() > 0 ? Arguments[0].ToLower() : FString(TEXT("help"));
	UE_LOG(LogSmartTrains, Log, TEXT("/st %s by %s"), *FString::Join(Arguments, TEXT(" ")), *Who);

	if (Verb == TEXT("help"))
	{
		for (const TCHAR* Line : Help)
		{
			Sender->SendChatMessage(Line);
		}
		return EExecutionStatus::COMPLETED;
	}
	if (Verb == TEXT("depots"))
	{
		Send(Sender, Subsystem->DescribeDepots());
		return EExecutionStatus::COMPLETED;
	}
	if (Verb == TEXT("status"))
	{
		Send(Sender, Subsystem->DescribeStatus());
		return EExecutionStatus::COMPLETED;
	}
	if (Verb == TEXT("monitor"))
	{
		AFGPlayerController* Controller = Sender ? Sender->GetPlayer() : nullptr;
		USTRemoteCallObject* RCO = Controller ? Controller->GetRemoteCallObjectOfClass<USTRemoteCallObject>() : nullptr;
		const bool bText = Arguments.Num() > 1 && Arguments[1].Equals(TEXT("text"), ESearchCase::IgnoreCase);
		if (RCO && !bText)
		{
			RCO->Client_OpenMonitorWindow();
		}
		else
		{
			Send(Sender, Subsystem->DescribeMonitor());
		}
		return EExecutionStatus::COMPLETED;
	}
	if (Verb == TEXT("settings"))
	{
		const AFGPlayerController* Controller = Sender ? Sender->GetPlayer() : nullptr;
		Sender->SendChatMessage(TEXT("SmartTrains settings on this server (* = changed from the default):"));
		Send(Sender, USTConfig::DescribeForChat(Subsystem->GetSettings()));
		Sender->SendChatMessage(FString::Printf(TEXT("You: %s. Change one with /st set <setting> <value>."), *STAccess::Describe(Controller)));
		if (World->GetNetMode() == NM_DedicatedServer)
		{
			Sender->SendChatMessage(TEXT("Your own Mods menu doesn't change a dedicated server's settings."));
		}
		return EExecutionStatus::COMPLETED;
	}
	if (Verb == TEXT("set"))
	{
		if (Arguments.Num() < 3)
		{
			Sender->SendChatMessage(TEXT("Usage: /st set <setting> <value>, e.g. /st set AverageSpeedKmh 100. /st settings lists them."), FLinearColor::Red);
			return EExecutionStatus::BAD_ARGUMENTS;
		}
		if (!Allowed(Sender, *Subsystem, STAccess::EChange::Network, TEXT("change SmartTrains' settings")))
		{
			return EExecutionStatus::UNCOMPLETED;
		}
		FString Message;
		const bool bOk = USTConfig::Write(this, Arguments[1], Arguments[2], Message);
		UE_LOG(LogSmartTrains, Log, TEXT("Settings: /st set %s %s by %s: %s"), *Arguments[1], *Arguments[2], *Who, *Message);
		Sender->SendChatMessage(Message, bOk ? FLinearColor::White : FLinearColor::Red);
		return bOk ? EExecutionStatus::COMPLETED : EExecutionStatus::BAD_ARGUMENTS;
	}
	if (Verb == TEXT("emptycars"))
	{
		if (!Allowed(Sender, *Subsystem, STAccess::EChange::Network, TEXT("empty trains' freight cars")))
		{
			return EExecutionStatus::UNCOMPLETED;
		}
		const bool bAll = Arguments.Num() > 1 && Arguments[1].Equals(TEXT("all"), ESearchCase::IgnoreCase);
		if (bAll)
		{
			const TArray<AFGTrain*> Trains = Subsystem->GetManagedTrains();
			if (!(Arguments.Num() > 2 && Arguments[2].Equals(TEXT("confirm"), ESearchCase::IgnoreCase)))
			{
				Sender->SendChatMessage(FString::Printf(TEXT("This deletes all cargo in the freight cars of %d managed trains, with no undo. Type /st emptycars all confirm to do it."), Trains.Num()), FLinearColor::Red);
				return EExecutionStatus::BAD_ARGUMENTS;
			}
			int64 Removed = 0;
			for (AFGTrain* Train : Trains)
			{
				Removed += Subsystem->EmptyTrainCars(Train, Who);
			}
			Sender->SendChatMessage(FString::Printf(TEXT("Emptied the freight cars of %d managed trains (%lld items and m3 deleted)."), Trains.Num(), Removed));
			return EExecutionStatus::COMPLETED;
		}
		AFGTrain* Train = FindTrain(Sender);
		if (!Train)
		{
			Sender->SendChatMessage(TEXT("Drive or look at a train first, or use /st emptycars all confirm."), FLinearColor::Red);
			return EExecutionStatus::UNCOMPLETED;
		}
		const int32 Removed = Subsystem->EmptyTrainCars(Train, Who);
		Sender->SendChatMessage(FString::Printf(TEXT("Emptied the freight cars of %s (%d items and m3 deleted)."), *STLayout::Name(Train), Removed));
		return EExecutionStatus::COMPLETED;
	}
	if (Verb == TEXT("clear"))
	{
		if (!Allowed(Sender, *Subsystem, STAccess::EChange::Network, TEXT("clear belts and pipes")))
		{
			return EExecutionStatus::UNCOMPLETED;
		}
		const AFGPlayerController* Controller = Sender ? Sender->GetPlayer() : nullptr;
		const APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
		const double Radius = Arguments.Num() > 1 ? FCString::Atod(*Arguments[1]) : 0.0;
		if (!Pawn || Radius <= 0.0 || Radius > ClearMaxRadius)
		{
			Sender->SendChatMessage(FString::Printf(TEXT("Use /st clear <radius in metres, up to %.0f> [confirm], standing in the factory."), ClearMaxRadius), FLinearColor::Red);
			return EExecutionStatus::BAD_ARGUMENTS;
		}
		bool bConfirm = false;
		for (int32 Index = 2; Index < Arguments.Num(); ++Index)
		{
			bConfirm |= Arguments[Index].Equals(TEXT("confirm"), ESearchCase::IgnoreCase);
		}
		const FVector Center = Pawn->GetActorLocation();
		const FClearCount Count = ClearAround(World, Center, Radius * 100.0, bConfirm);
		const FString Described = DescribeClear(Count);
		UE_LOG(LogSmartTrains, Log, TEXT("CLEAR %s by %s within %.0f m of %s: %s"), bConfirm ? TEXT("done") : TEXT("preview"), *Who, Radius, *Center.ToCompactString(), *Described);
		if (!bConfirm)
		{
			Sender->SendChatMessage(FString::Printf(TEXT("Within %.0f m: %s. Belts empty along their whole line, up to the next machine, splitter or merger; power shards and Somersloops stay. This deletes it all, with no undo: add confirm to do it."),
				Radius, *Described), FLinearColor::Red);
			return EExecutionStatus::COMPLETED;
		}
		Sender->SendChatMessage(FString::Printf(TEXT("Cleared within %.0f m: %s."), Radius, *Described));
		return EExecutionStatus::COMPLETED;
	}
	if (Verb == TEXT("jobs"))
	{
		Send(Sender, Subsystem->DescribeJobs());
		return EExecutionStatus::COMPLETED;
	}
	if (Verb == TEXT("fit"))
	{
		AFGTrain* Train = FindTrain(Sender);
		if (!Train)
		{
			Sender->SendChatMessage(TEXT("Drive or look at a train first."), FLinearColor::Red);
			return EExecutionStatus::UNCOMPLETED;
		}
		Send(Sender, Subsystem->DescribeTrain(Train));
		Send(Sender, Subsystem->DescribeFit(Train));
		return EExecutionStatus::COMPLETED;
	}

	if (Verb == TEXT("platform"))
	{
		AFGBuildableTrainPlatformCargo* Platform = FindAimed<AFGBuildableTrainPlatformCargo>(Sender);
		if (!Platform)
		{
			Sender->SendChatMessage(TEXT("Look at a freight or fluid platform first."), FLinearColor::Red);
			return EExecutionStatus::UNCOMPLETED;
		}
		if (Arguments.Num() >= 2 && !Allowed(Sender, *Subsystem, STAccess::EChange::Edit, TEXT("change platform settings")))
		{
			return EExecutionStatus::UNCOMPLETED;
		}
		if (Arguments.Num() >= 2 && Arguments[1].Equals(TEXT("copy"), ESearchCase::IgnoreCase))
		{
			FString Result;
			const int32 Copied = Subsystem->CopyPlatformToStation(Platform, Who + TEXT(" (copy)"), Result);
			Sender->SendChatMessage(Result, Copied < 0 ? FLinearColor::Red : FLinearColor::White);
			return Copied < 0 ? EExecutionStatus::UNCOMPLETED : EExecutionStatus::COMPLETED;
		}
		if (Arguments.Num() >= 2 && (Arguments[1].Equals(TEXT("push"), ESearchCase::IgnoreCase) || Arguments[1].Equals(TEXT("pull"), ESearchCase::IgnoreCase)))
		{
			Subsystem->SetPlatformDistribution(Platform, Arguments[1].Equals(TEXT("push"), ESearchCase::IgnoreCase) ? ESTDistribution::Push : ESTDistribution::Pull, Who);
			Send(Sender, Subsystem->DescribePlatform(Platform));
			return EExecutionStatus::COMPLETED;
		}
		if (Arguments.Num() >= 2 && Arguments[1].Equals(TEXT("priority"), ESearchCase::IgnoreCase))
		{
			const TOptional<ESTPriority> Priority = Arguments.Num() >= 3 ? STNames::ParsePriority(Arguments[2]) : TOptional<ESTPriority>();
			if (!Priority.IsSet())
			{
				Sender->SendChatMessage(TEXT("Usage: /st platform priority low|medium|high   (counts on Demand platforms)"), FLinearColor::Red);
				return EExecutionStatus::BAD_ARGUMENTS;
			}
			Subsystem->SetPlatformPriority(Platform, Priority.GetValue(), Who);
			Send(Sender, Subsystem->DescribePlatform(Platform));
			return EExecutionStatus::COMPLETED;
		}
		if (Arguments.Num() >= 2)
		{
			const TOptional<ESTRole> WantedRole = STNames::ParseRole(Arguments[1]);
			if (!WantedRole.IsSet())
			{
				Sender->SendChatMessage(TEXT("Role must be supply, demand, sink or off."), FLinearColor::Red);
				return EExecutionStatus::BAD_ARGUMENTS;
			}
			if (WantedRole.GetValue() != ESTRole::Off && !STLayout::CanMoveCargo(Platform))
			{
				Sender->SendChatMessage(TEXT("This platform can't move freight or fluid, so it can't have a role."), FLinearColor::Red);
				return EExecutionStatus::UNCOMPLETED;
			}
			const FSTPlatformConfig* Existing = Subsystem->FindPlatformConfig(Platform);
			TArray<FSTItemRule> Rules = Existing ? Existing->Items : TArray<FSTItemRule>();
			FString ItemText;
			for (int32 Index = 2; Index < Arguments.Num(); ++Index)
			{
				ItemText += (ItemText.IsEmpty() ? TEXT("") : TEXT(" ")) + Arguments[Index];
			}
			if (!ItemText.IsEmpty())
			{
				Rules.Reset();
				TArray<FString> Names;
				ItemText.ParseIntoArray(Names, TEXT(","));
				for (const FString& Name : Names)
				{
					TSubclassOf<UFGItemDescriptor> Item;
					FString Error;
					if (!FindItem(Name, Item, Error))
					{
						Sender->SendChatMessage(Error, FLinearColor::Red);
						return EExecutionStatus::BAD_ARGUMENTS;
					}
					if (!Item)
					{
						Sender->SendChatMessage(TEXT("Name an item: a Sink platform takes any item by itself (/st platform sink)."), FLinearColor::Red);
						return EExecutionStatus::BAD_ARGUMENTS;
					}
					if (Item && !STLayout::ItemFitsCargoType(Item, STLayout::GetPlatformCargoType(Platform)))
					{
						Sender->SendChatMessage(FString::Printf(TEXT("%s doesn't fit this kind of platform."), *STNames::Item(Item)), FLinearColor::Red);
						return EExecutionStatus::BAD_ARGUMENTS;
					}
					FSTItemRule& Rule = Rules.AddDefaulted_GetRef();
					Rule.Item = Item;
				}
			}
			if (WantedRole.GetValue() != ESTRole::Off && WantedRole.GetValue() != ESTRole::Sink && Rules.Num() == 0)
			{
				Sender->SendChatMessage(TEXT("Name at least one item, e.g. /st platform supply Iron Plate"), FLinearColor::Red);
				return EExecutionStatus::BAD_ARGUMENTS;
			}
			Subsystem->SetPlatformConfig(Platform, WantedRole.GetValue(), WantedRole.GetValue() == ESTRole::Off ? TArray<FSTItemRule>() : Rules, Who);
		}
		Send(Sender, Subsystem->DescribePlatform(Platform));
		return EExecutionStatus::COMPLETED;
	}

	if (Verb == TEXT("station"))
	{
		AFGTrainStationIdentifier* Station = FindStation(Sender);
		if (!Station)
		{
			Sender->SendChatMessage(TEXT("Look at a station or one of its platforms first."), FLinearColor::Red);
			return EExecutionStatus::UNCOMPLETED;
		}
		if (Arguments.Num() >= 2 && Arguments[1].Equals(TEXT("priority"), ESearchCase::IgnoreCase))
		{
			const TOptional<ESTPriority> Priority = Arguments.Num() >= 3 ? STNames::ParsePriority(Arguments[2]) : TOptional<ESTPriority>();
			if (!Priority.IsSet())
			{
				Sender->SendChatMessage(TEXT("Usage: /st station priority low|medium|high   (sets every Demand platform of the station)"), FLinearColor::Red);
				return EExecutionStatus::BAD_ARGUMENTS;
			}
			if (!Allowed(Sender, *Subsystem, STAccess::EChange::Edit, TEXT("change platform settings")))
			{
				return EExecutionStatus::UNCOMPLETED;
			}
			const int32 Changed = Subsystem->SetStationPriority(Station, Priority.GetValue(), Who);
			Sender->SendChatMessage(FString::Printf(TEXT("%d Demand platforms of %s set to %s priority."), Changed, *STLayout::Name(Station), STNames::Priority(Priority.GetValue())));
		}
		Send(Sender, Subsystem->DescribeStation(Station));
		return EExecutionStatus::COMPLETED;
	}

	if (Verb == TEXT("distribution"))
	{
		const FString Mode = Arguments.Num() > 1 ? Arguments[1].ToLower() : FString();
		if (Mode != TEXT("push") && Mode != TEXT("pull"))
		{
			Sender->SendChatMessage(TEXT("Usage: /st distribution push|pull   (sets every Supply platform)"), FLinearColor::Red);
			return EExecutionStatus::BAD_ARGUMENTS;
		}
		if (!Allowed(Sender, *Subsystem, STAccess::EChange::Network, TEXT("switch every Supply platform between push and pull")))
		{
			return EExecutionStatus::UNCOMPLETED;
		}
		const ESTDistribution Distribution = Mode == TEXT("push") ? ESTDistribution::Push : ESTDistribution::Pull;
		const int32 Changed = Subsystem->SetAllDistribution(Distribution, Who);
		Sender->SendChatMessage(FString::Printf(TEXT("%d Supply platforms set to %s.%s"), Changed, STNames::Distribution(Distribution),
			Distribution == ESTDistribution::Push ? TEXT(" Push isn't active yet: loops still fetch from every platform.") : TEXT("")));
		return EExecutionStatus::COMPLETED;
	}

	if (Verb == TEXT("setup"))
	{
		auto Has = [&Arguments](const TCHAR* Word)
		{
			return Arguments.ContainsByPredicate([Word](const FString& Each) { return Each.Equals(Word, ESearchCase::IgnoreCase); });
		};
		const FString Step = Arguments.Num() > 1 ? Arguments[1].ToLower() : FString();
		if (Step == TEXT("format") || Step == TEXT("words") || Step == TEXT("default"))
		{
			if (!Allowed(Sender, *Subsystem, STAccess::EChange::Edit, TEXT("change how stations are named")))
			{
				return EExecutionStatus::UNCOMPLETED;
			}
			TArray<FString> Words = Arguments;
			Words.RemoveAt(0);
			FString Message;
			const bool bDone = Subsystem->SetNaming(Words, Who, Message);
			Sender->SendChatMessage(Message, bDone ? FLinearColor::White : FLinearColor::Red);
			return bDone ? EExecutionStatus::COMPLETED : EExecutionStatus::BAD_ARGUMENTS;
		}
		const bool bApply = Has(TEXT("apply"));
		const bool bRename = !Has(TEXT("keepname"));
		if (Step == TEXT("all"))
		{
			if (bApply && !Allowed(Sender, *Subsystem, STAccess::EChange::Network, TEXT("set up every station")))
			{
				return EExecutionStatus::UNCOMPLETED;
			}
			Send(Sender, Subsystem->SetUpAllStations(bApply, bRename, Who));
			return EExecutionStatus::COMPLETED;
		}
		AFGTrainStationIdentifier* Station = FindStation(Sender);
		if (!Station)
		{
			Sender->SendChatMessage(TEXT("Look at a station or one of its platforms first (or /st setup all)."), FLinearColor::Red);
			return EExecutionStatus::UNCOMPLETED;
		}
		if (bApply && !Allowed(Sender, *Subsystem, STAccess::EChange::Edit, TEXT("set up stations")))
		{
			return EExecutionStatus::UNCOMPLETED;
		}
		Send(Sender, Subsystem->SetUpStation(Station, bApply, bRename, true, Who));
		if (!bApply)
		{
			Sender->SendChatMessage(TEXT("/st setup apply to set it up like this (add keepname to keep the station's name)."));
		}
		return EExecutionStatus::COMPLETED;
	}

	if (Verb == TEXT("train"))
	{
		AFGTrain* Train = FindTrain(Sender);
		if (!Train)
		{
			Sender->SendChatMessage(TEXT("Drive or look at a train first."), FLinearColor::Red);
			return EExecutionStatus::UNCOMPLETED;
		}
		if (Arguments.Num() >= 2 && !Allowed(Sender, *Subsystem, STAccess::EChange::Edit, TEXT("change train settings")))
		{
			return EExecutionStatus::UNCOMPLETED;
		}
		for (int32 Index = 1; Index < Arguments.Num(); ++Index)
		{
			const FString Word = Arguments[Index].ToLower();
			FString Why;
			if (Word == TEXT("manage") || Word == TEXT("unmanage"))
			{
				if (!Subsystem->SetTrainManaged(Train, Word == TEXT("manage"), Who, Why, true))
				{
					Sender->SendChatMessage(FString::Printf(TEXT("Can't manage %s: %s"), *STLayout::Name(Train), *Why), FLinearColor::Red);
				}
			}
			else if (Word == TEXT("keepvanilla") && Index + 1 < Arguments.Num())
			{
				Subsystem->SetTrainKeepVanilla(Train, IsOn(Arguments[++Index]), Who);
			}
			else if (Word == TEXT("hold") || Word == TEXT("resume"))
			{
				Subsystem->SetTrainHeld(Train, Word == TEXT("hold"), Who);
			}
		}
		Send(Sender, Subsystem->DescribeTrain(Train));
		return EExecutionStatus::COMPLETED;
	}

	if (Verb == TEXT("patterns"))
	{
		Send(Sender, Subsystem->DescribePatterns());
		return EExecutionStatus::COMPLETED;
	}

	if (Verb == TEXT("migrate"))
	{
		AFGPlayerController* Controller = Sender ? Sender->GetPlayer() : nullptr;
		USTRemoteCallObject* RCO = Controller ? Controller->GetRemoteCallObjectOfClass<USTRemoteCallObject>() : nullptr;
		// A player without a step gets the window; the server console gets the preview.
		const FString Step = Arguments.Num() > 1 ? Arguments[1].ToLower() : FString(RCO ? TEXT("window") : TEXT("preview"));
		if (Step == TEXT("window"))
		{
			if (!RCO)
			{
				Sender->SendChatMessage(TEXT("The migration window needs a player; use /st migrate preview."), FLinearColor::Red);
				return EExecutionStatus::UNCOMPLETED;
			}
			RCO->Client_OpenMigrationWindow();
		}
		else if (Step == TEXT("preview"))
		{
			Send(Sender, STMigration::Preview(Subsystem, World));
		}
		else if ((Step == TEXT("apply") || Step == TEXT("undo"))
			&& !Allowed(Sender, *Subsystem, STAccess::EChange::Network, Step == TEXT("apply") ? TEXT("apply a migration") : TEXT("undo a migration")))
		{
			return EExecutionStatus::UNCOMPLETED;
		}
		else if (Step == TEXT("apply"))
		{
			Send(Sender, STMigration::Apply(Subsystem, World, TArray<FString>(Arguments.GetData() + 2, FMath::Max(0, Arguments.Num() - 2)), Who));
		}
		else if (Step == TEXT("undo"))
		{
			Send(Sender, STMigration::Undo(Subsystem, World, Who));
		}
		else
		{
			Sender->SendChatMessage(TEXT("/st migrate [window] | preview | apply ... | undo"), FLinearColor::Red);
			return EExecutionStatus::BAD_ARGUMENTS;
		}
		return EExecutionStatus::COMPLETED;
	}

	if (Verb == TEXT("testcopy") || Verb == TEXT("backup"))
	{
		if (!Allowed(Sender, *Subsystem, STAccess::EChange::Network, Verb == TEXT("backup") ? TEXT("make a backup save") : TEXT("make a test copy")))
		{
			return EExecutionStatus::UNCOMPLETED;
		}
		if (!Subsystem->GetSettings().bBetaTools)
		{
			Sender->SendChatMessage(TEXT("Turn on 'Beta testing tools' first (Mods menu, or /st set BetaTools on)."), FLinearColor::Red);
			return EExecutionStatus::UNCOMPLETED;
		}
		FString Message;
		const bool bOk = Verb == TEXT("backup") ? STSaveTools::Backup(World, Message)
			: STSaveTools::TestCopy(World, FString::Join(TArray<FString>(Arguments.GetData() + 1, Arguments.Num() - 1), TEXT(" ")), Message);
		Subsystem->bMadeBackupThisSession |= bOk;
		Sender->SendChatMessage(Message, bOk ? FLinearColor::White : FLinearColor::Red);
		return bOk ? EExecutionStatus::COMPLETED : EExecutionStatus::UNCOMPLETED;
	}

	PrintCommandUsage(Sender);
	return EExecutionStatus::BAD_ARGUMENTS;
}
