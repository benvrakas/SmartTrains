// Depot signals (Docs/Architecture.md, "Depot signals"): a copy of the vanilla block signal whose siding behind it is a
// depot, its content classes made from the vanilla block signal's at load, the siding check and the route to a depot.

#include "STDepotSignal.h"
#include "Algo/Reverse.h"
#include "Buildables/FGBuildableRailroadTrack.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "FGCategory.h"
#include "FGColoredInstanceMeshProxy.h"
#include "FGLocomotive.h"
#include "FGRailroadTrackConnectionComponent.h"
#include "FGRecipeManager.h"
#include "FGSchematicCategory.h"
#include "EngineUtils.h"
#include "FGBuildableSubsystem.h"
#include "HAL/IConsoleManager.h"
#include "FGTrain.h"
#include "SmartTrains.h"
#include "UObject/GCObject.h"
#include "UObject/UObjectArray.h"
#include "STBridges.h"
#include "STLayout.h"
#include "UObject/UnrealType.h"

#define LOCTEXT_NAMESPACE "SmartTrains"

namespace
{
	const TCHAR* BlockSignalClass = TEXT("/Game/FactoryGame/Buildable/Factory/Train/Signal/Build_RailroadBlockSignal.Build_RailroadBlockSignal_C");
	const TCHAR* BlockSignalDesc = TEXT("/Game/FactoryGame/Buildable/Factory/Train/Signal/Desc_RailroadBlockSignal.Desc_RailroadBlockSignal_C");
	const TCHAR* BlockSignalRecipe = TEXT("/Game/FactoryGame/Buildable/Factory/Train/Signal/Recipe_RailroadBlockSignal.Recipe_RailroadBlockSignal_C");
	const TCHAR* BlockSignalMesh = TEXT("/Game/FactoryGame/Buildable/Factory/TrainSignalType1/Mesh/SM_TrainSignalType01_01.SM_TrainSignalType01_01");
	const TCHAR* BlockSignalIcon = TEXT("/Game/FactoryGame/Buildable/Factory/Train/Signal/UI/IconDesc_BlockSignal_512.IconDesc_BlockSignal_512");
	const TCHAR* BuildGun = TEXT("/Game/FactoryGame/Equipment/BuildGun/BP_BuildGun.BP_BuildGun_C");
	// Route search: most track exits looked at. [connections]
	constexpr int32 RouteSearchLimit = 50000;
	// Siding walk: most tracks from the signal back to its entry signal.
	constexpr int32 SidingWalkLimit = 200;

	// Copies From's editable property values declared in FirstOwner and its subclasses up to Common onto To; object
	// references to From's own subobjects (components) are left out. Returns how many were copied.
	int32 CopyEditable(const UObject* From, UObject* To, const UClass* Common, const UClass* FirstOwner, const TSet<FName>& Skip)
	{
		int32 Copied = 0;
		for (TFieldIterator<FProperty> It(Common, EFieldIteratorFlags::IncludeSuper); It; ++It)
		{
			FProperty* Property = *It;
			const UClass* Owner = Property->GetOwnerClass();
			if (!Owner || !Owner->IsChildOf(FirstOwner) || !Property->HasAnyPropertyFlags(CPF_Edit) || Property->HasAnyPropertyFlags(CPF_Transient)
				|| Skip.Contains(Property->GetFName()) || Property->IsA<FMulticastDelegateProperty>())
			{
				continue;
			}
			if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
			{
				const UObject* Value = ObjectProperty->GetObjectPropertyValue_InContainer(From);
				if (Value && Value->GetOuter() == From)
				{
					continue;
				}
			}
			Property->CopyCompleteValue_InContainer(To, From);
			++Copied;
		}
		return Copied;
	}

	// A signal at the joint of Connection (facing or trailing, on it or on a connection joined to it) other than Except.
	const AFGBuildableRailroadSignal* SignalAt(const UFGRailroadTrackConnectionComponent* Connection, const AFGBuildableRailroadSignal* Except)
	{
		auto Found = [Except](const UFGRailroadTrackConnectionComponent* Each) -> const AFGBuildableRailroadSignal*
		{
			if (!Each)
			{
				return nullptr;
			}
			if (Each->GetFacingSignal() && Each->GetFacingSignal() != Except)
			{
				return Each->GetFacingSignal();
			}
			return Each->GetTrailingSignal() && Each->GetTrailingSignal() != Except ? Each->GetTrailingSignal() : nullptr;
		};
		if (const AFGBuildableRailroadSignal* Signal = Found(Connection))
		{
			return Signal;
		}
		for (const UFGRailroadTrackConnectionComponent* Other : Connection ? Connection->GetConnections() : TArray<UFGRailroadTrackConnectionComponent*>())
		{
			if (const AFGBuildableRailroadSignal* Signal = Found(Other))
			{
				return Signal;
			}
		}
		return nullptr;
	}

	// The signal a train passes when it leaves its track through Connection, or null.
	AFGBuildableRailroadSignal* SignalFacing(const UFGRailroadTrackConnectionComponent* Connection)
	{
		TArray<UFGRailroadTrackConnectionComponent*> Candidates = {const_cast<UFGRailroadTrackConnectionComponent*>(Connection)};
		Candidates.Append(Connection ? Connection->GetConnections() : TArray<UFGRailroadTrackConnectionComponent*>());
		for (const UFGRailroadTrackConnectionComponent* Each : Candidates)
		{
			if (AFGBuildableRailroadSignal* Signal = Each ? Each->GetFacingSignal() : nullptr)
			{
				return Signal;
			}
		}
		return nullptr;
	}

	// Signals held at stop for trains driving to depot spots without Auto Trains.
	TSet<TWeakObjectPtr<const AFGBuildableRailroadSignal>>& HeldSignals()
	{
		static TSet<TWeakObjectPtr<const AFGBuildableRailroadSignal>> Held;
		return Held;
	}

	// The depot signal's class defaults and their default subobjects: made at start-up, inside the engine's "disregard
	// for GC" set, whose references the garbage collector doesn't follow.
	TArray<UObject*> DepotDefaults()
	{
		TArray<UObject*> Defaults = {GetMutableDefault<ASTBuildableDepotSignal>(), GetMutableDefault<USTDesc_DepotSignal>(), GetMutableDefault<USTRecipe_DepotSignal>()};
		for (int32 Index = 0, Count = Defaults.Num(); Index < Count; ++Index)
		{
			TArray<UObject*> Subobjects;
			Defaults[Index]->GetDefaultSubobjects(Subobjects);
			Defaults.Append(Subobjects);
		}
		return Defaults;
	}

	// Adds everything the depot signal's class defaults point at to Collector (game thread only: it looks up subobjects).
	void AddDefaultsReferences(FReferenceCollector& Collector)
	{
		for (UObject* Each : DepotDefaults())
		{
			Collector.AddPropertyReferences(Each->GetClass(), Each, Each);
		}
	}

	// Keeps the vanilla assets the depot signal's class defaults point at loaded (Docs/Debugging.md, "Depot signal build
	// menu crash"). Objects: filled on the game thread, read by the garbage collector.
	class FDepotDefaultsReferencer final : public FGCObject
	{
	public:
		TArray<TObjectPtr<UObject>> Objects;
		virtual void AddReferencedObjects(FReferenceCollector& Collector) override { Collector.AddReferencedObjects(Objects); }
		virtual FString GetReferencerName() const override { return TEXT("SmartTrains depot signal defaults"); }
	};

	// The collectable objects the class defaults pointed at after the last copy, for STDepots::CheckVanillaAssets.
	TArray<TPair<TWeakObjectPtr<UObject>, FString>>& CopiedReferences()
	{
		static TArray<TPair<TWeakObjectPtr<UObject>, FString>> Copied;
		return Copied;
	}

	// More than one track meets at the joint of Connection, on either side: a switch.
	bool IsSwitchAt(const UFGRailroadTrackConnectionComponent* Connection)
	{
		const TArray<UFGRailroadTrackConnectionComponent*> Joined = Connection ? Connection->GetConnections() : TArray<UFGRailroadTrackConnectionComponent*>();
		return Joined.Num() > 1 || (Joined.Num() == 1 && Joined[0] && Joined[0]->GetConnections().Num() > 1);
	}
}

//~ Siding

FSTDepotSiding STDepots::Check(const AFGBuildableRailroadSignal* Signal)
{
	FSTDepotSiding Siding;
	if (!IsValid(Signal))
	{
		Siding.Problem = TEXT("no signal");
		return Siding;
	}
	// The exit a train passes the signal from: of the connections at the signal, the one the signal faces.
	UFGRailroadTrackConnectionComponent* Approach = nullptr;
	for (UFGRailroadTrackConnectionComponent* Guarded : Signal->GetGuardedConnections())
	{
		TArray<UFGRailroadTrackConnectionComponent*> Candidates = {Guarded};
		Candidates.Append(Guarded ? Guarded->GetConnections() : TArray<UFGRailroadTrackConnectionComponent*>());
		for (UFGRailroadTrackConnectionComponent* Each : Candidates)
		{
			if (Each && Each->GetFacingSignal() == Signal)
			{
				Approach = Each;
				break;
			}
		}
		if (!Approach && Guarded)
		{
			Approach = Guarded;
		}
		if (Approach)
		{
			break;
		}
	}
	return CheckAt(Approach, Signal);
}

FSTDepotSiding STDepots::CheckAt(UFGRailroadTrackConnectionComponent* Approach, const AFGBuildableRailroadSignal* Signal)
{
	FSTDepotSiding Siding;
	if (!Approach || !Approach->GetTrack())
	{
		Siding.Problem = TEXT("not on a track yet");
		return Siding;
	}
	Siding.TrackGraph = Approach->GetTrack()->GetTrackGraphID();
	// Without Auto Trains, SmartTrains drives trains here along the game's signals (STDepots::Check's rules).
	const bool bSignalled = !STAt::IsInstalled();

	// Facing into a dead end: forward from the signal; the spot ends at the next signal facing in, or the track end.
	const TArray<UFGRailroadTrackConnectionComponent*> Next = Approach->GetConnections();
	if (Next.Num() == 1 && Next[0])
	{
		UFGRailroadTrackConnectionComponent* In = Next[0];
		TArray<AFGBuildableRailroadTrack*> Walked;
		float Length = 0.f;
		const AFGBuildableRailroadSignal* Ahead = nullptr;
		UFGRailroadTrackConnectionComponent* SpotEnd = nullptr;
		TArray<AFGBuildableRailroadTrack*> SpotTracks;
		float SpotLength = 0.f;
		bool bDeadEnd = false;
		for (int32 Step = 0; Step < SidingWalkLimit && In; ++Step)
		{
			AFGBuildableRailroadTrack* Track = In->GetTrack();
			if (!Track || Track->GetIsOwnedByPlatform())
			{
				break;
			}
			Walked.Add(Track);
			Length += Track->GetLength();
			UFGRailroadTrackConnectionComponent* Out = In->GetOpposite();
			if (!Out)
			{
				break;
			}
			if (!Ahead)
			{
				if (const AFGBuildableRailroadSignal* Found = SignalFacing(Out); Found && Found != Signal)
				{
					Ahead = Found;
					SpotEnd = Out;
					SpotTracks = Walked;
					SpotLength = Length;
				}
			}
			const TArray<UFGRailroadTrackConnectionComponent*> Joined = Out->GetConnections();
			if (Joined.Num() == 0)
			{
				bDeadEnd = true;
				if (!Ahead)
				{
					SpotEnd = Out;
					SpotTracks = Walked;
					SpotLength = Length;
				}
				break;
			}
			if (IsSwitchAt(Out))
			{
				break;
			}
			In = Joined[0];
		}
		if (bDeadEnd)
		{
			Siding.bDeadEnd = true;
			Siding.Goal = SpotEnd;
			Siding.Tracks = SpotTracks;
			Siding.Length = SpotLength;
			Siding.Neighbour = Ahead && Ahead->IsA<ASTBuildableDepotSignal>() ? Ahead : nullptr;
			Siding.StopSignal = Ahead;
			if (bSignalled && !Ahead)
			{
				Siding.Problem = TEXT("without Auto Trains, a dead-end depot needs a signal at its far end, facing in, for trains to stop at");
			}
			return Siding;
		}
	}

	// Passing siding: back from the signal along whole tracks until the siding's entry; a station or a track end on the
	// way makes it unusable.
	Siding.Goal = Approach;
	Siding.StopSignal = Signal;
	UFGRailroadTrackConnectionComponent* Exit = Approach;
	bool bEntry = false;
	for (int32 Step = 0; Step < SidingWalkLimit && Exit; ++Step)
	{
		AFGBuildableRailroadTrack* Track = Exit->GetTrack();
		if (!Track)
		{
			break;
		}
		if (Track->GetIsOwnedByPlatform())
		{
			Siding.Problem = TEXT("a station is on the siding behind it");
			break;
		}
		Siding.Tracks.Add(Track);
		Siding.Length += Track->GetLength();
		UFGRailroadTrackConnectionComponent* Entry = Exit->GetOpposite();
		if (!Entry)
		{
			break;
		}
		if (const AFGBuildableRailroadSignal* EntrySignal = SignalAt(Entry, Signal))
		{
			bEntry = true;
			Siding.Neighbour = EntrySignal->IsA<ASTBuildableDepotSignal>() ? EntrySignal : nullptr;
			break;
		}
		const TArray<UFGRailroadTrackConnectionComponent*> Before = Entry->GetConnections();
		if (Before.Num() == 0)
		{
			Siding.Problem = TEXT("the track behind it ends before a switch (a dead-end depot signal goes at the siding's entrance, facing in)");
			break;
		}
		if (IsSwitchAt(Entry))
		{
			if (bSignalled)
			{
				Siding.Problem = TEXT("without Auto Trains, the siding needs an entry signal after its switch, so a parked train doesn't hold up the main line");
				break;
			}
			bEntry = true;
			Siding.Entry = Entry;
			break;
		}
		Exit = Before[0];
	}
	if (Siding.Problem.IsEmpty() && !bEntry)
	{
		Siding.Problem = TEXT("no switch or entry signal found behind it within 200 tracks");
	}
	return Siding;
}

void STDepots::Hold(AFGBuildableRailroadSignal* Signal, bool bHold)
{
	if (!IsValid(Signal) || IsHeld(Signal) == bHold)
	{
		return;
	}
	if (bHold)
	{
		HeldSignals().Add(Signal);
	}
	else
	{
		HeldSignals().Remove(Signal);
	}
	FSTPlatformAccess::HoldSignal(Signal, bHold);
}

bool STDepots::IsHeld(const AFGBuildableRailroadSignal* Signal)
{
	return Signal && HeldSignals().Contains(Signal);
}

TArray<FSTDepotSpot> STDepots::Survey(UWorld* World)
{
	TArray<FSTDepotSpot> Spots;
	if (!World)
	{
		return Spots;
	}
	for (TActorIterator<ASTBuildableDepotSignal> It(World); It; ++It)
	{
		FSTDepotSpot& Spot = Spots.AddDefaulted_GetRef();
		Spot.Signal = *It;
		Spot.Siding = Check(*It);
	}
	for (int32 Index = 0; Index < Spots.Num(); ++Index)
	{
		const AFGBuildableRailroadSignal* Neighbour = Spots[Index].Siding.Neighbour;
		const int32 Other = Neighbour ? Spots.IndexOfByPredicate([Neighbour](const FSTDepotSpot& Each) { return Each.Signal == Neighbour; }) : INDEX_NONE;
		if (Other == INDEX_NONE || Other == Index)
		{
			continue;
		}
		if (Spots[Index].Siding.bDeadEnd)
		{
			Spots[Index].Ahead = Other;
			Spots[Other].Behind = Index;
		}
		else
		{
			Spots[Index].Behind = Other;
			Spots[Other].Ahead = Index;
		}
	}
	if (Spots.Num() == 0)
	{
		return Spots;
	}
	for (TActorIterator<AFGTrain> It(World); It; ++It)
	{
		for (const AFGRailroadVehicle* Vehicle : STLayout::GetVehicles(*It))
		{
			const AFGBuildableRailroadTrack* Track = Vehicle ? Vehicle->GetTrackPosition().Track.Get() : nullptr;
			for (FSTDepotSpot& Spot : Spots)
			{
				if (Track && Spot.Siding.Tracks.Contains(Track))
				{
					Spot.Trains.AddUnique(*It);
				}
			}
		}
	}
	return Spots;
}

FString STDepots::Describe(const FSTDepotSiding& Siding)
{
	if (!Siding.Problem.IsEmpty())
	{
		return FString::Printf(TEXT("SmartTrains depot: not usable: %s."), *Siding.Problem);
	}
	if (Siding.bDeadEnd)
	{
		return FString::Printf(TEXT("SmartTrains depot (dead end: trains with a locomotive at each end drive in and back out): ready, %.0f m (fits trains up to %.0f m)."),
			Siding.Length / 100.f, FMath::Max(0.f, Siding.Length - Margin) / 100.f);
	}
	return FString::Printf(TEXT("SmartTrains depot: ready, %.0f m of siding behind it (fits trains up to %.0f m)."), Siding.Length / 100.f,
		FMath::Max(0.f, Siding.Length - Margin) / 100.f);
}

//~ Route

TArray<UFGRailroadTrackConnectionComponent*> STDepots::FindRoute(const AFGLocomotive* Locomotive, const TSet<const UFGRailroadTrackConnectionComponent*>& Goals,
	const UFGRailroadTrackConnectionComponent*& OutGoal, float& OutLength)
{
	OutGoal = nullptr;
	OutLength = 0.f;
	TArray<UFGRailroadTrackConnectionComponent*> Route;
	if (!Locomotive || Goals.Num() == 0)
	{
		return Route;
	}
	const FRailroadTrackPosition& Position = Locomotive->GetTrackPosition();
	AFGBuildableRailroadTrack* Track = Position.Track.Get();
	if (!Track)
	{
		return Route;
	}
	// The exit ahead of the locomotive, the way it faces.
	UFGRailroadTrackConnectionComponent* Start = Track->GetConnection(Position.Forward >= 0.f ? 1 : 0);
	if (!Start)
	{
		return Route;
	}
	const float StartOffset = FMath::Abs(Start->GetTrackPosition().Offset - Position.Offset);
	// Dijkstra over track exits: from an exit, through each track joined there, to that track's other end.
	TMap<const UFGRailroadTrackConnectionComponent*, float> Distance;
	TMap<const UFGRailroadTrackConnectionComponent*, UFGRailroadTrackConnectionComponent*> Parent;
	TArray<TPair<float, UFGRailroadTrackConnectionComponent*>> Open;
	auto Push = [&Open](float Cost, UFGRailroadTrackConnectionComponent* Exit)
	{
		Open.HeapPush(TPair<float, UFGRailroadTrackConnectionComponent*>(Cost, Exit), [](const TPair<float, UFGRailroadTrackConnectionComponent*>& A, const TPair<float, UFGRailroadTrackConnectionComponent*>& B) { return A.Key < B.Key; });
	};
	Distance.Add(Start, StartOffset);
	Push(StartOffset, Start);
	int32 Visited = 0;
	while (Open.Num() > 0 && Visited < RouteSearchLimit)
	{
		TPair<float, UFGRailroadTrackConnectionComponent*> Top;
		Open.HeapPop(Top, [](const TPair<float, UFGRailroadTrackConnectionComponent*>& A, const TPair<float, UFGRailroadTrackConnectionComponent*>& B) { return A.Key < B.Key; });
		UFGRailroadTrackConnectionComponent* Exit = Top.Value;
		if (Top.Key > Distance.FindRef(Exit) + 1.f)
		{
			continue;
		}
		++Visited;
		if (Goals.Contains(Exit))
		{
			OutGoal = Exit;
			OutLength = Top.Key;
			for (UFGRailroadTrackConnectionComponent* Each = Exit; Each; Each = Parent.FindRef(Each))
			{
				Route.Add(Each);
			}
			Algo::Reverse(Route);
			return Route;
		}
		for (UFGRailroadTrackConnectionComponent* Entry : Exit->GetConnections())
		{
			UFGRailroadTrackConnectionComponent* Next = Entry ? Entry->GetOpposite() : nullptr;
			const AFGBuildableRailroadTrack* NextTrack = Next ? Next->GetTrack() : nullptr;
			if (!NextTrack)
			{
				continue;
			}
			const float Cost = Top.Key + NextTrack->GetLength();
			if (const float* Known = Distance.Find(Next); Known && *Known <= Cost)
			{
				continue;
			}
			Distance.Add(Next, Cost);
			Parent.Add(Next, Exit);
			Push(Cost, Next);
		}
	}
	return Route;
}

//~ Content

FText ASTBuildableDepotSignal::GetLookAtDecription_Implementation(AFGCharacterPlayer* ByCharacter, const FUseState& State) const
{
	const FText Vanilla = Super::GetLookAtDecription_Implementation(ByCharacter, State);
	const FString Depot = STDepots::Describe(STDepots::Check(this));
	return Vanilla.IsEmpty() ? FText::FromString(Depot) : FText::FromString(Vanilla.ToString() + TEXT("\n") + Depot);
}

void ASTBuildableDepotSignal::PostInitProperties()
{
	Super::PostInitProperties();
	if (HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
	{
		return;
	}
	const ASTBuildableDepotSignal* Defaults = GetDefault<ASTBuildableDepotSignal>();
	CopyEditable(Defaults, this, AFGBuildableRailroadSignal::StaticClass(), AFGBuildable::StaticClass(), {});
	mRailroadSignalSparesDataCDO = Defaults->mRailroadSignalSparesDataCDO;
	if (!mRailroadSignalSparesDataCDO)
	{
		ST_LOG(Error, TEXT("DEPOT signal %s: no signal data (the vanilla block signal's wasn't copied); it can't work"), *GetName());
	}
}

void ASTBuildableDepotSignal::ResolveVanillaAssets()
{
	UClass* Vanilla = LoadClass<AFGBuildableRailroadSignal>(nullptr, BlockSignalClass);
	ASTBuildableDepotSignal* Mine = GetMutableDefault<ASTBuildableDepotSignal>();
	if (!Vanilla)
	{
		ST_LOG(Error, TEXT("DEPOT signal: the vanilla block signal %s wasn't found; the depot signal can't be built"), BlockSignalClass);
		return;
	}
	const AFGBuildableRailroadSignal* Theirs = Vanilla->GetDefaultObject<AFGBuildableRailroadSignal>();
	const int32 Copied = CopyEditable(Theirs, Mine, AFGBuildableRailroadSignal::StaticClass(), AFGBuildable::StaticClass(),
		{TEXT("mDisplayName"), TEXT("mDescription")});
	// The left/right-handed meshes the signal and its hologram read (not an editable setting, so copied by hand).
	Mine->mRailroadSignalSparesDataCDO = Theirs->mRailroadSignalSparesDataCDO;
	if (!Mine->mRailroadSignalSparesDataCDO)
	{
		ST_LOG(Error, TEXT("DEPOT signal: the vanilla block signal has no signal sparse data; the depot signal can't be built safely"));
	}
	Mine->mDisplayName = LOCTEXT("DepotSignalName", "Depot Signal");
	Mine->mDescription = LOCTEXT("DepotSignalDescription",
		"A Block Signal that also marks the siding behind it as a SmartTrains depot: managed trains with nothing to do wait there.\n\n"
		"Build it at the exit of a siding that is a block of its own (an entry signal after the switch, no station on it), longer than your trains.");
	// The mesh: the vanilla component's, or the block signal mesh where the vanilla blueprint puts it.
	const UFGColoredInstanceMeshProxy* Source = Theirs->FindComponentByClass<UFGColoredInstanceMeshProxy>();
	if (Mine->mSignalComponent && Source && Source->GetStaticMesh())
	{
		Mine->mSignalComponent->SetStaticMesh(Source->GetStaticMesh());
		Mine->mSignalComponent->SetRelativeTransform(Source->GetRelativeTransform());
		Mine->mSignalComponent->OverrideMaterials = Source->OverrideMaterials;
	}
	else if (Mine->mSignalComponent)
	{
		if (UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, BlockSignalMesh))
		{
			Mine->mSignalComponent->SetStaticMesh(Mesh);
		}
		Mine->mSignalComponent->SetRelativeLocationAndRotation(FVector(0.f, 450.f, 0.f), FRotator(0.f, -90.f, 0.f));
	}
	ST_LOG(Log, TEXT("DEPOT signal: %d settings copied from the vanilla block signal, signal data %s, mesh %s (%s), hologram %s"), Copied,
		Mine->mRailroadSignalSparesDataCDO ? *Mine->mRailroadSignalSparesDataCDO->GetName() : TEXT("MISSING"),
		Mine->mSignalComponent && Mine->mSignalComponent->GetStaticMesh() ? *Mine->mSignalComponent->GetStaticMesh()->GetName() : TEXT("MISSING"),
		Source ? TEXT("from its component") : TEXT("by path"), Mine->mHologramClass ? *Mine->mHologramClass->GetName() : TEXT("MISSING"));
}

USTDesc_DepotSignal::USTDesc_DepotSignal()
{
	mBuildableClass = ASTBuildableDepotSignal::StaticClass();
}

void USTDesc_DepotSignal::ResolveVanillaAssets()
{
	USTDesc_DepotSignal* Mine = GetMutableDefault<USTDesc_DepotSignal>();
	if (UClass* Vanilla = LoadClass<UFGBuildingDescriptor>(nullptr, BlockSignalDesc))
	{
		CopyEditable(Vanilla->GetDefaultObject(), Mine, UFGBuildingDescriptor::StaticClass(), UFGItemDescriptor::StaticClass(),
			{TEXT("mBuildableClass"), TEXT("mDisplayName"), TEXT("mDescription")});
		Mine->mMenuPriority += 0.01f;
	}
	if (UTexture2D* Icon = LoadObject<UTexture2D>(nullptr, BlockSignalIcon))
	{
		Mine->mSmallIcon = Icon;
		Mine->mPersistentBigIcon = Icon;
	}
	Mine->mBuildableClass = ASTBuildableDepotSignal::StaticClass();
	TArray<FString> Subs;
	for (const TSubclassOf<UFGCategory>& Each : Mine->mSubCategories)
	{
		Subs.Add(Each->GetName());
	}
	ST_LOG(Log, TEXT("DEPOT signal descriptor: category %s, subcategories %s, icon %s"), Mine->mCategory ? *Mine->mCategory->GetName() : TEXT("none"),
		Subs.Num() > 0 ? *FString::Join(Subs, TEXT(", ")) : TEXT("none"), Mine->mSmallIcon ? *Mine->mSmallIcon->GetName() : TEXT("none"));
	if (!Mine->mCategory)
	{
		ST_LOG(Error, TEXT("DEPOT signal descriptor: no build menu category"));
	}
}

USTRecipe_DepotSignal::USTRecipe_DepotSignal()
{
	mProduct.Add(FItemAmount(USTDesc_DepotSignal::StaticClass(), 1));
	mManufactoringDuration = 1.0f;
	mManualManufacturingMultiplier = 1.0f;
	mProducedIn.Add(TSoftClassPtr<UObject>(FSoftObjectPath(BuildGun)));
}

void USTRecipe_DepotSignal::ResolveVanillaAssets()
{
	USTRecipe_DepotSignal* Mine = GetMutableDefault<USTRecipe_DepotSignal>();
	if (UClass* Vanilla = LoadClass<UFGRecipe>(nullptr, BlockSignalRecipe))
	{
		CopyEditable(Vanilla->GetDefaultObject(), Mine, UFGRecipe::StaticClass(), UFGRecipe::StaticClass(),
			{TEXT("mProduct"), TEXT("mDisplayName"), TEXT("mDisplayNameOverride")});
	}
	Mine->mProduct = {FItemAmount(USTDesc_DepotSignal::StaticClass(), 1)};
	ST_LOG(Log, TEXT("DEPOT signal recipe: %d ingredients"), Mine->mIngredients.Num());
}

USTUnlockRecipe_DepotSignal::USTUnlockRecipe_DepotSignal()
{
	mRecipes.Add(USTRecipe_DepotSignal::StaticClass());
}

USTSchematic_DepotSignal::USTSchematic_DepotSignal()
{
	mType = ESchematicType::EST_ResourceSink;
	mDisplayName = LOCTEXT("DepotSchematicName", "SmartTrains Depot Signal");
	mUnlocks.Add(CreateDefaultSubobject<USTUnlockRecipe_DepotSignal>(TEXT("UnlockDepotSignal")));
}

void STDepots::ResolveVanillaAssets()
{
	// Once, for the rest of the game's run (never deleted: it must outlive every garbage collection).
	static FDepotDefaultsReferencer* Referencer = nullptr;
	if (!Referencer)
	{
		Referencer = new FDepotDefaultsReferencer();
	}
	ASTBuildableDepotSignal::ResolveVanillaAssets();
	USTDesc_DepotSignal::ResolveVanillaAssets();
	USTRecipe_DepotSignal::ResolveVanillaAssets();
	TArray<UObject*> Found;
	FReferenceFinder Finder(Found);
	AddDefaultsReferences(Finder);
	TArray<TPair<TWeakObjectPtr<UObject>, FString>>& Copied = CopiedReferences();
	Copied.Reset();
	Referencer->Objects.Reset();
	for (UObject* Each : Found)
	{
		if (!Each->IsRooted() && !GUObjectArray.IsDisregardForGC(Each))
		{
			Copied.Emplace(Each, Each->GetPathName());
			Referencer->Objects.Add(Each);
		}
	}
	ST_LOG(Log, TEXT("DEPOT signal: its class defaults point at %d objects, %d of which the garbage collector may unload"), Found.Num(), Copied.Num());
}

void STDepots::CheckVanillaAssets()
{
	TArray<FString> Freed;
	for (const TPair<TWeakObjectPtr<UObject>, FString>& Each : CopiedReferences())
	{
		if (!Each.Key.IsValid())
		{
			Freed.Add(Each.Value);
		}
	}
	if (Freed.Num() > 0)
	{
		ST_LOG(Error, TEXT("DEPOT signal: %d of %d objects its class defaults point at were unloaded since start-up (its build menu entry and hologram would read freed memory): %s"),
			Freed.Num(), CopiedReferences().Num(), *FString::Join(Freed, TEXT(", ")));
	}
	else
	{
		ST_LOG(Log, TEXT("DEPOT signal: all %d objects its class defaults point at are still loaded"), CopiedReferences().Num());
	}
}

void STDepots::KeepUnlocked(UWorld* World)
{
	AFGRecipeManager* Recipes = World ? AFGRecipeManager::Get(World) : nullptr;
	const TSubclassOf<UFGRecipe> Vanilla = LoadClass<UFGRecipe>(nullptr, BlockSignalRecipe);
	if (!Recipes || !Vanilla || !Recipes->IsRecipeAvailable(Vanilla) || Recipes->IsRecipeAvailable(USTRecipe_DepotSignal::StaticClass()))
	{
		return;
	}
	Recipes->AddAvailableRecipe(USTRecipe_DepotSignal::StaticClass());
	ST_LOG(Log, TEXT("DEPOT signal unlocked: the block signal is unlocked"));
}

//~ Test saves

namespace
{
	// The connection Connection meets at a joint of exactly two tracks end to end with no signal (null otherwise).
	UFGRailroadTrackConnectionComponent* PlainMate(UFGRailroadTrackConnectionComponent* Connection)
	{
		if (!Connection || Connection->GetConnections().Num() != 1)
		{
			return nullptr;
		}
		UFGRailroadTrackConnectionComponent* Mate = Connection->GetConnections()[0];
		if (!Mate || Mate->GetConnections().Num() != 1 || Connection->GetFacingSignal() || Connection->GetTrailingSignal() || Mate->GetFacingSignal()
			|| Mate->GetTrailingSignal())
		{
			return nullptr;
		}
		const AFGBuildableRailroadTrack* Track = Connection->GetTrack();
		const AFGBuildableRailroadTrack* Other = Mate->GetTrack();
		return Track && Other && !Track->GetIsOwnedByPlatform() && !Other->GetIsOwnedByPlatform() ? Mate : nullptr;
	}

	// Builds a depot signal guarding Guarded (trains leaving its track pass it), as the build gun would.
	ASTBuildableDepotSignal* SpawnDepotSignal(UWorld* World, UFGRailroadTrackConnectionComponent* Guarded)
	{
		AFGBuildableSubsystem* Buildables = AFGBuildableSubsystem::Get(World);
		if (!Buildables)
		{
			return nullptr;
		}
		const FTransform Where(Guarded->GetConnectorNormal().Rotation(), Guarded->GetConnectorLocation());
		ASTBuildableDepotSignal* Signal = Cast<ASTBuildableDepotSignal>(Buildables->BeginSpawnBuildable(ASTBuildableDepotSignal::StaticClass(), Where));
		if (!Signal)
		{
			return nullptr;
		}
		Signal->SetBuiltWithRecipe(USTRecipe_DepotSignal::StaticClass());
		FSTPlatformAccess::GuardConnection(Signal, Guarded);
		Signal->FinishSpawning(Where);
		return Signal;
	}

	// The connection a train leaving through Exit enters at the next merge (a joint where several tracks end); null if a
	// track end, a station or a diverging switch comes first. OutLength: the way there [cm]; OutTracks gets its tracks.
	UFGRailroadTrackConnectionComponent* FindMerge(UFGRailroadTrackConnectionComponent* Exit, float& OutLength, TSet<const AFGBuildableRailroadTrack*>& OutTracks)
	{
		OutLength = 0.f;
		for (int32 Step = 0; Step < 200 && Exit; ++Step)
		{
			const TArray<UFGRailroadTrackConnectionComponent*> Next = Exit->GetConnections();
			if (Next.Num() != 1 || !Next[0])
			{
				return nullptr;
			}
			UFGRailroadTrackConnectionComponent* In = Next[0];
			if (In->GetConnections().Num() > 1)
			{
				return In;
			}
			const AFGBuildableRailroadTrack* Track = In->GetTrack();
			if (!Track || Track->GetIsOwnedByPlatform())
			{
				return nullptr;
			}
			OutTracks.Add(Track);
			OutLength += Track->GetLength();
			Exit = In->GetOpposite();
		}
		return nullptr;
	}

	// Shortest way from any of Starts (connections trains enter tracks by) to Target avoiding Avoid, at most MaxLength;
	// negative if none. [cm]
	float FindBypass(const TArray<UFGRailroadTrackConnectionComponent*>& Starts, const UFGRailroadTrackConnectionComponent* Target,
		const TSet<const AFGBuildableRailroadTrack*>& Avoid, float MaxLength)
	{
		using FEntry = TPair<float, UFGRailroadTrackConnectionComponent*>;
		auto Less = [](const FEntry& A, const FEntry& B) { return A.Key < B.Key; };
		TMap<const UFGRailroadTrackConnectionComponent*, float> Best;
		TArray<FEntry> Open;
		for (UFGRailroadTrackConnectionComponent* Start : Starts)
		{
			Open.HeapPush(FEntry(0.f, Start), Less);
			Best.Add(Start, 0.f);
		}
		for (int32 Pops = 0; Open.Num() > 0 && Pops < 5000; ++Pops)
		{
			FEntry Top;
			Open.HeapPop(Top, Less);
			if (Top.Value == Target)
			{
				return Top.Key;
			}
			const AFGBuildableRailroadTrack* Track = Top.Value->GetTrack();
			UFGRailroadTrackConnectionComponent* Out = Top.Value->GetOpposite();
			if (!Track || !Out || Avoid.Contains(Track) || Track->GetIsOwnedByPlatform())
			{
				continue;
			}
			const float Cost = Top.Key + Track->GetLength();
			if (Cost > MaxLength)
			{
				continue;
			}
			for (UFGRailroadTrackConnectionComponent* Next : Out->GetConnections())
			{
				const float* Known = Next ? Best.Find(Next) : nullptr;
				if (Next && (!Known || *Known > Cost))
				{
					Best.Add(Next, Cost);
					Open.HeapPush(FEntry(Cost, Next), Less);
				}
			}
		}
		return -1.f;
	}

	// SmartTrains.PlaceDepotSignal auto <count> [min length m]: builds depot signals on passing sidings that fit a train of
	// the minimum length (default: the longest train + the margin) and are the longer way round their service, so through
	// trains take the other branch; one per siding, longest spots first.
	void PlaceAutoDepotSignals(UWorld* World, int32 Count, float MinLength)
	{
		if (MinLength <= 0.f)
		{
			for (TActorIterator<AFGTrain> It(World); It; ++It)
			{
				MinLength = FMath::Max(MinLength, STLayout::GetTrainLength(*It));
			}
			MinLength += STDepots::Margin;
		}
		struct FCandidate
		{
			UFGRailroadTrackConnectionComponent* Approach = nullptr;
			float Length = 0.f;
			float Bypass = 0.f;
		};
		TMap<const UFGRailroadTrackConnectionComponent*, FCandidate> BySwitch;
		int32 Joints = 0;
		int32 Usable = 0;
		int32 Long = 0;
		int32 Splits = 0;
		int32 Merges = 0;
		int32 AnyWayRound = 0;
		int32 Services = 0;
		TArray<FString> Examples;
		for (TActorIterator<AFGBuildableRailroadTrack> It(World); It; ++It)
		{
			for (int32 End = 0; End < 2; ++End)
			{
				UFGRailroadTrackConnectionComponent* Approach = It->GetConnection(End);
				if (!PlainMate(Approach))
				{
					continue;
				}
				++Joints;
				const FSTDepotSiding Siding = STDepots::CheckAt(Approach, nullptr);
				if (!Siding.Problem.IsEmpty() || Siding.bDeadEnd || !Siding.Entry)
				{
					continue;
				}
				++Usable;
				if (Siding.Length < MinLength)
				{
					continue;
				}
				++Long;
				// The entry switch: one track comes in and splits; the other branches are the ways round.
				const TArray<UFGRailroadTrackConnectionComponent*> Before = Siding.Entry->GetConnections();
				UFGRailroadTrackConnectionComponent* Incoming = Before.Num() == 1 ? Before[0] : nullptr;
				if (!Incoming)
				{
					continue;
				}
				TArray<UFGRailroadTrackConnectionComponent*> Others = Incoming->GetConnections();
				Others.Remove(Siding.Entry);
				if (Others.Num() > 0)
				{
					++Splits;
				}
				TSet<const AFGBuildableRailroadTrack*> Branch;
				for (const AFGBuildableRailroadTrack* Track : Siding.Tracks)
				{
					Branch.Add(Track);
				}
				float Ahead = 0.f;
				const UFGRailroadTrackConnectionComponent* Merge = FindMerge(Approach, Ahead, Branch);
				if (Others.Num() == 0 || !Merge)
				{
					continue;
				}
				++Merges;
				const float Mine = Siding.Length + Ahead;
				const float Around = FindBypass(Others, Merge, Branch, 1000000.f);
				if (Around < 0.f)
				{
					continue;
				}
				++AnyWayRound;
				if (Examples.Num() < 5)
				{
					Examples.Add(FString::Printf(TEXT("%s: branch %.0f m, way round %.0f m"), *(Approach->GetConnectorLocation() / 100.0).ToCompactString(), Mine / 100.f,
						Around / 100.f));
				}
				const float Bypass = Around <= Mine + 100.f ? Around : -1.f;
				if (Bypass < 0.f)
				{
					continue;
				}
				++Services;
				FCandidate& Best = BySwitch.FindOrAdd(Incoming);
				if (Siding.Length > Best.Length)
				{
					Best.Approach = Approach;
					Best.Length = Siding.Length;
					Best.Bypass = Bypass;
				}
			}
		}
		TArray<FCandidate> Sidings;
		BySwitch.GenerateValueArray(Sidings);
		Sidings.Sort([](const FCandidate& A, const FCandidate& B) { return A.Length > B.Length; });
		ST_LOG(Log, TEXT("SmartTrains.PlaceDepotSignal auto: %d plain joint sides, %d make a passing-siding spot, %d at least %.0f m, %d behind a split, %d with a merge ahead, %d with a way round (any length; e.g. %s), %d the longer way round, on %d sidings"),
			Joints, Usable, Long, MinLength / 100.f, Splits, Merges, AnyWayRound, Examples.Num() > 0 ? *FString::Join(Examples, TEXT("; ")) : TEXT("none"), Services, Sidings.Num());
		int32 Built = 0;
		for (const FCandidate& Candidate : Sidings)
		{
			if (Built >= Count)
			{
				break;
			}
			if (!PlainMate(Candidate.Approach))
			{
				continue;
			}
			ASTBuildableDepotSignal* Signal = SpawnDepotSignal(World, Candidate.Approach);
			const FSTDepotSiding Siding = Signal ? STDepots::Check(Signal) : FSTDepotSiding();
			if (!Signal || !Siding.Problem.IsEmpty())
			{
				ST_LOG(Warning, TEXT("SmartTrains.PlaceDepotSignal auto: the signal at %s doesn't make the spot it should (%s)"),
					*Candidate.Approach->GetConnectorLocation().ToCompactString(), Signal ? *Siding.Problem : TEXT("not spawned"));
				if (Signal)
				{
					Signal->Destroy();
				}
				continue;
			}
			++Built;
			ST_LOG(Log, TEXT("SmartTrains.PlaceDepotSignal auto: built at %s: %s; the way round is %.0f m"), *Signal->GetActorLocation().ToCompactString(),
				*STDepots::Describe(Siding), Candidate.Bypass / 100.f);
		}
	}

	// SmartTrains.PlaceDepotSignal X Y Z [radius m]: builds a depot signal on the plain track joint nearest to the point
	// (world cm, as the log prints locations) that makes a usable parking spot, for test saves on a server without a
	// player (Docs/Testing.md, "Test saves").
	void RunPlaceDepotSignalCommand(const TArray<FString>& Args, UWorld* World)
	{
		if (World && World->GetNetMode() != NM_Client && Args.Num() >= 2 && Args[0] == TEXT("auto"))
		{
			PlaceAutoDepotSignals(World, FCString::Atoi(*Args[1]), Args.Num() > 2 ? FCString::Atof(*Args[2]) * 100.f : 0.f);
			return;
		}
		if (!World || World->GetNetMode() == NM_Client || Args.Num() < 3)
		{
			ST_LOG(Warning, TEXT("SmartTrains.PlaceDepotSignal: usage X Y Z [radius m] (world cm) or auto <count> [min length m], on the server"));
			return;
		}
		const FVector Point(FCString::Atod(*Args[0]), FCString::Atod(*Args[1]), FCString::Atod(*Args[2]));
		const double Radius = (Args.Num() > 3 ? FCString::Atod(*Args[3]) : 50.0) * 100.0;
		TArray<TPair<double, UFGRailroadTrackConnectionComponent*>> Joints;
		for (TActorIterator<AFGBuildableRailroadTrack> It(World); It; ++It)
		{
			for (int32 End = 0; End < 2; ++End)
			{
				UFGRailroadTrackConnectionComponent* Connection = It->GetConnection(End);
				const double Distance = Connection ? FVector::Dist(Connection->GetConnectorLocation(), Point) : Radius + 1.0;
				if (Distance <= Radius && PlainMate(Connection))
				{
					Joints.Emplace(Distance, Connection);
				}
			}
		}
		Joints.Sort([](const TPair<double, UFGRailroadTrackConnectionComponent*>& A, const TPair<double, UFGRailroadTrackConnectionComponent*>& B) { return A.Key < B.Key; });
		TArray<FString> Tried;
		for (const TPair<double, UFGRailroadTrackConnectionComponent*>& Joint : Joints)
		{
			if (!PlainMate(Joint.Value))
			{
				continue;
			}
			ASTBuildableDepotSignal* Signal = SpawnDepotSignal(World, Joint.Value);
			if (!Signal)
			{
				ST_LOG(Warning, TEXT("SmartTrains.PlaceDepotSignal: the game didn't spawn the signal"));
				return;
			}
			const FSTDepotSiding Siding = STDepots::Check(Signal);
			if (Siding.Problem.IsEmpty())
			{
				ST_LOG(Log, TEXT("SmartTrains.PlaceDepotSignal: built at %s, %.0f m from the point, guarding %d and observing %d connections: %s"),
					*Signal->GetActorLocation().ToCompactString(), Joint.Key / 100.0, Signal->GetGuardedConnections().Num(), Signal->GetObservedConnections().Num(),
					*STDepots::Describe(Siding));
				return;
			}
			Tried.Add(FString::Printf(TEXT("%.0f m away: %s"), Joint.Key / 100.0, *Siding.Problem));
			Signal->Destroy();
		}
		ST_LOG(Warning, TEXT("SmartTrains.PlaceDepotSignal: no usable spot within %.0f m of %s (%d joint sides tried): %s"), Radius / 100.0,
			*Point.ToCompactString(), Tried.Num(), *FString::Join(Tried, TEXT("; ")));
	}

	FAutoConsoleCommandWithWorldAndArgs GPlaceDepotSignalCommand(TEXT("SmartTrains.PlaceDepotSignal"),
		TEXT("X Y Z [radius m] | auto <count> [min length m]: builds depot signals that make usable parking spots, for test saves."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&RunPlaceDepotSignalCommand));
}

#undef LOCTEXT_NAMESPACE
