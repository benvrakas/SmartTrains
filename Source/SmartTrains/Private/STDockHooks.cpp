#include "STDockHooks.h"
#include "Buildables/FGBuildableRailroadStation.h"
#include "Patching/NativeHookManager.h"
#include "SmartTrains.h"
#include "STPerf.h"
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
		ST_PERF_SCOPE(DockHook);
		if (!bDocked || !Self || !Locomotive || !Self->HasAuthority())
		{
			return;
		}
		if (ASTSubsystem* Subsystem = ASTSubsystem::Get(Self))
		{
			Subsystem->NoteDockStarted(Locomotive->GetTrain(), Self->GetStationIdentifier());
		}
	});
	// A dock over, before the train drives on: at its consumer SmartTrains may keep it standing.
	SUBSCRIBE_METHOD_AFTER(AFGTrain::OnDockingComplete, [](AFGTrain* Self)
	{
		ST_PERF_SCOPE(DockHook);
		if (!Self || !Self->HasAuthority())
		{
			return;
		}
		if (ASTSubsystem* Subsystem = ASTSubsystem::Get(Self))
		{
			Subsystem->NoteDockingComplete(Self);
		}
	});
	UE_LOG(LogSmartTrains, Log, TEXT("Dock hooks installed"));
#endif
}
