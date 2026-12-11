#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"

DECLARE_LOG_CATEGORY_EXTERN(LogSmartTrains, Log, All);

// SmartTrains' own log (Docs/Architecture.md, "Logging"): every line goes to Saved/Logs/SmartTrains/SmartTrains.log,
// written by a worker thread and rolled at 64 MB (4 files). Display, Warning and Error lines also go to FactoryGame.log,
// on one line each. A line whose level is off (Verbose without Detailed log) isn't formatted at all, and a line repeated
// within a few seconds is counted instead of written again.
namespace STLog
{
	inline bool IsOn(ELogVerbosity::Type Verbosity)
	{
		return !LogSmartTrains.IsSuppressed(Verbosity);
	}

	SMARTTRAINS_API void Write(ELogVerbosity::Type Verbosity, FString&& Line);

	// Starts and stops the file writer (module start-up and shut-down).
	void Start();
	void Stop();
}

// UE_LOG for SmartTrains' category, through STLog.
#define ST_LOG(Verbosity, Format, ...) \
	do \
	{ \
		if (STLog::IsOn(ELogVerbosity::Verbosity)) \
		{ \
			STLog::Write(ELogVerbosity::Verbosity, FString::Printf(Format, ##__VA_ARGS__)); \
		} \
	} while (0)

// Module entry point for SmartTrains.
class FSmartTrainsModule : public IModuleInterface
{
public:
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;
};
