@echo off
setlocal
if not defined UE_ENGINE_DIR set "UE_ENGINE_DIR=F:\UE\UE_5.7\Engine"
set "EDITOR=%UE_ENGINE_DIR%\Binaries\Win64\UnrealEditor.exe"
for %%P in ("%~dp0..\..") do set "ROOT=%%~fP"
for %%F in ("%EDITOR%" "%ROOT%\VRShooter.uproject" "%ROOT%\Binaries\Win64\UnrealEditor-VRShooter.dll" "%~dp0LiveGait.ini") do (
    if not exist "%%~fF" (
        echo Missing "%%~fF"
        echo Check UE_ENGINE_DIR and build VRShooterEditor Win64 Development.
        pause
        exit /b 1
    )
)
start "" "%EDITOR%" "%ROOT%\VRShooter.uproject" /Engine/Maps/Entry?game=/Script/Engine.GameModeBase -game -windowed -ResX=1600 -ResY=900 -NoHMD -NoSteam -NoSound -NoSplash -NoWrite -NoLiveCoding -ExecCmds="t.MaxFPS 90,vr.LiveGait"
if errorlevel 1 (
    echo Failed to launch Unreal Editor.
    pause
    exit /b 1
)
