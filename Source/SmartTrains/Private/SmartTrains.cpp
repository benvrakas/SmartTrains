#include "SmartTrains.h"

DEFINE_LOG_CATEGORY(LogSmartTrains);

void FSmartTrainsModule::StartupModule()
{
	STLog::Start();
	UE_LOG(LogSmartTrains, Display, TEXT("SmartTrains module starting"));
}

void FSmartTrainsModule::ShutdownModule()
{
	STLog::Stop();
}

IMPLEMENT_MODULE(FSmartTrainsModule, SmartTrains)
