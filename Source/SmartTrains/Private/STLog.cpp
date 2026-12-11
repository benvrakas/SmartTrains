#include "SmartTrains.h"
#include <atomic>
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/Runnable.h"
#include "HAL/RunnableThread.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"

namespace
{
	// The file is rolled at this size, keeping this many files in all (SmartTrains.log, .1 ... .3). [bytes]
	constexpr int64 RollBytes = 64ll * 1024 * 1024;
	constexpr int32 KeptFiles = 4;
	// A line equal to the one before within this long is counted, not written. [s]
	constexpr double RepeatSeconds = 5.0;
	// The writer wakes at least this often to write what has queued up. [s]
	constexpr float WriteSeconds = 0.25f;

	FString SmartTrainsLogPath(int32 Index)
	{
		const FString Folder = FPaths::ProjectLogDir() / TEXT("SmartTrains");
		return Index == 0 ? Folder / TEXT("SmartTrains.log") : Folder / FString::Printf(TEXT("SmartTrains.%d.log"), Index);
	}

	class FWriter : public FRunnable
	{
	public:
		FWriter()
		{
			Wake = FPlatformProcess::GetSynchEventFromPool(false);
			Thread = FRunnableThread::Create(this, TEXT("SmartTrainsLog"), 0, TPri_BelowNormal);
		}

		virtual ~FWriter() override
		{
			bStop = true;
			Wake->Trigger();
			if (Thread)
			{
				Thread->WaitForCompletion();
				delete Thread;
			}
			FPlatformProcess::ReturnSynchEventToPool(Wake);
		}

		void Push(FString&& Text)
		{
			FScopeLock Lock(&Guard);
			Queue.Add(MoveTemp(Text));
		}

		virtual uint32 Run() override
		{
			while (true)
			{
				Wake->Wait(FTimespan::FromSeconds(WriteSeconds));
				TArray<FString> Lines;
				{
					FScopeLock Lock(&Guard);
					Swap(Lines, Queue);
				}
				WriteLines(Lines);
				if (bStop)
				{
					// Lines queued while stopping.
					FScopeLock Lock(&Guard);
					WriteLines(Queue);
					Queue.Reset();
					break;
				}
			}
			delete File;
			File = nullptr;
			return 0;
		}

	private:
		void WriteLines(const TArray<FString>& Lines)
		{
			if (Lines.Num() == 0)
			{
				return;
			}
			if (!File)
			{
				IFileManager::Get().MakeDirectory(*FPaths::GetPath(SmartTrainsLogPath(0)), true);
				File = IFileManager::Get().CreateFileWriter(*SmartTrainsLogPath(0), FILEWRITE_Append | FILEWRITE_AllowRead);
				if (!File)
				{
					return;
				}
			}
			for (const FString& Line : Lines)
			{
				const FTCHARToUTF8 Utf8(*Line);
				File->Serialize(const_cast<ANSICHAR*>(Utf8.Get()), Utf8.Length());
				File->Serialize(const_cast<ANSICHAR*>("\n"), 1);
			}
			File->Flush();
			if (File->TotalSize() >= RollBytes)
			{
				delete File;
				File = nullptr;
				IFileManager& Files = IFileManager::Get();
				Files.Delete(*SmartTrainsLogPath(KeptFiles - 1), false, true, true);
				for (int32 Index = KeptFiles - 2; Index >= 0; --Index)
				{
					Files.Move(*SmartTrainsLogPath(Index + 1), *SmartTrainsLogPath(Index), true, true, false, true);
				}
			}
		}

		FCriticalSection Guard;
		TArray<FString> Queue;
		FEvent* Wake = nullptr;
		FRunnableThread* Thread = nullptr;
		FArchive* File = nullptr;
		std::atomic<bool> bStop{false};
	};

	FWriter* GWriter = nullptr;
	FCriticalSection GRepeatGuard;
	FString GLast;
	int32 GLastRepeats = 0;
	double GLastAt = 0.0;

	// "[2026.12.11-08.31.55:042][ 10]LogSmartTrains: Verbose: ...", as FactoryGame.log writes it, so the log tools read both.
	FString Stamp(ELogVerbosity::Type Verbosity, const FString& Line)
	{
		const FDateTime Now = FDateTime::UtcNow();
		const TCHAR* Level = Verbosity == ELogVerbosity::Log ? TEXT("") : ToString(Verbosity);
		return FString::Printf(TEXT("[%s:%03d][%3llu]LogSmartTrains: %s%s%s"), *Now.ToString(TEXT("%Y.%m.%d-%H.%M.%S")), Now.GetMillisecond(), GFrameCounter % 1000, Level,
			*Level ? TEXT(": ") : TEXT(""), *Line);
	}
}

void STLog::Write(ELogVerbosity::Type Verbosity, FString&& Line)
{
	// Display, Warning and Error lines in FactoryGame.log too, on one line.
	if (Verbosity <= ELogVerbosity::Display)
	{
		const FString OneLine = Line.Replace(TEXT("\n"), TEXT(" | "));
		switch (Verbosity)
		{
		case ELogVerbosity::Fatal:
		case ELogVerbosity::Error: UE_LOG(LogSmartTrains, Error, TEXT("%s"), *OneLine); break;
		case ELogVerbosity::Warning: UE_LOG(LogSmartTrains, Warning, TEXT("%s"), *OneLine); break;
		default: UE_LOG(LogSmartTrains, Display, TEXT("%s"), *OneLine); break;
		}
	}
	if (!GWriter)
	{
		// Before start-up or after shut-down: FactoryGame.log only.
		if (Verbosity > ELogVerbosity::Display)
		{
			UE_LOG(LogSmartTrains, Log, TEXT("%s"), *Line);
		}
		return;
	}
	TArray<FString> Out;
	{
		FScopeLock Lock(&GRepeatGuard);
		const double Time = FPlatformTime::Seconds();
		if (Line == GLast && Time - GLastAt < RepeatSeconds)
		{
			++GLastRepeats;
			GLastAt = Time;
			return;
		}
		if (GLastRepeats > 0)
		{
			Out.Add(Stamp(ELogVerbosity::Log, FString::Printf(TEXT("(the line above repeated %d more times)"), GLastRepeats)));
		}
		GLastRepeats = 0;
		GLastAt = Time;
		GLast = Line;
		Out.Add(Stamp(Verbosity, Line));
	}
	for (FString& Each : Out)
	{
		GWriter->Push(MoveTemp(Each));
	}
}

void STLog::Start()
{
	if (GWriter)
	{
		return;
	}
	GWriter = new FWriter();
	UE_LOG(LogSmartTrains, Display, TEXT("SmartTrains writes its log to %s (warnings and errors also here)"),
		*FPaths::ConvertRelativePathToFull(SmartTrainsLogPath(0)));
}

void STLog::Stop()
{
	FWriter* Writer = GWriter;
	GWriter = nullptr;
	delete Writer;
}
