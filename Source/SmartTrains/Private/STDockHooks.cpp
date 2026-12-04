#include "STDockHooks.h"
#include "Buildables/FGBuildableRailroadStation.h"
#include "Patching/NativeHookManager.h"
#include "SmartTrains.h"
#include "STSubsystem.h"
#include "FGLocomotive.h"
#include "FGTrain.h"

void STDockHooks::Install()
{
#if WITH_EDITOR
	UE_LOG(LogSmartTrains, Log, TEXT("Editor build: dock hook not installed"));
#else
	static bool bInstalled = false;
	if (bInstalled)
	{
		return;
	}
	bInstalled = true;

	SUBSCRIBE_METHOD_AFTER(AFGBuildableRailroadStation::StartDocking, [](const bool& bDocked, AFGBuildableRailroadStation* Self, AFGLocomotive* Locomotive, float Offset)
	{
		if (!bDocked || !Self || !Locomotive || !Self->HasAuthority())
		{
			return;
		}
		if (ASTSubsystem* Subsystem = ASTSubsystem::Get(Self))
		{
			Subsystem->NoteDockStarted(Locomotive->GetTrain(), Self->GetStationIdentifier());
		}
	});
	// Docking done, before the train drives on: SmartTrains may keep it at its consumer (waiting for supply).
	SUBSCRIBE_METHOD_AFTER(AFGTrain::OnDockingComplete, [](AFGTrain* Self)
	{
		if (!Self || !Self->HasAuthority())
		{
			return;
		}
		if (ASTSubsystem* Subsystem = ASTSubsystem::Get(Self))
		{
			Subsystem->NoteDockingComplete(Self);
		}
	});
	UE_LOG(LogSmartTrains, Log, TEXT("Dock hook installed"));
#endif
}
