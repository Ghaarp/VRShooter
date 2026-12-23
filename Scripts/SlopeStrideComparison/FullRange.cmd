@echo off
setlocal
if not defined UE_ENGINE_DIR set "UE_ENGINE_DIR=F:\UE\UE_5.7\Engine"
"%UE_ENGINE_DIR%\Binaries\ThirdParty\Python3\Win64\python.exe" -B -X utf8 "%~dp0full_server.py" --open
if errorlevel 1 pause
