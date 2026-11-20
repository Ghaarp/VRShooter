#pragma once

#include "Settings/LevelEditorPlaySettings.h"

class FScopedPIESettings
{
public:
	FScopedPIESettings(EPlayNetMode Mode, int32 ClientCount, TOptional<bool> LaunchSeparateServer = {})
	{
		auto* Settings = GetMutableDefault<ULevelEditorPlaySettings>();
		Settings->GetPlayNetMode(PreviousMode);
		Settings->GetRunUnderOneProcess(bPreviousSingleProcess);
		Settings->GetPlayNumberOfClients(PreviousClientCount);
		Settings->SetPlayNetMode(Mode);
		Settings->SetRunUnderOneProcess(true);
		Settings->SetPlayNumberOfClients(ClientCount);
		if (LaunchSeparateServer.IsSet())
		{
			PreviousSeparateServer = Settings->bLaunchSeparateServer;
			Settings->bLaunchSeparateServer = LaunchSeparateServer.GetValue();
		}
	}

	~FScopedPIESettings()
	{
		auto* Settings = GetMutableDefault<ULevelEditorPlaySettings>();
		Settings->SetPlayNetMode(PreviousMode);
		Settings->SetRunUnderOneProcess(bPreviousSingleProcess);
		Settings->SetPlayNumberOfClients(PreviousClientCount);
		if (PreviousSeparateServer.IsSet())
			Settings->bLaunchSeparateServer = PreviousSeparateServer.GetValue();
	}

	FScopedPIESettings(const FScopedPIESettings&) = delete;
	FScopedPIESettings& operator=(const FScopedPIESettings&) = delete;

private:
	EPlayNetMode PreviousMode;
	bool bPreviousSingleProcess;
	int32 PreviousClientCount;
	TOptional<bool> PreviousSeparateServer;
};
