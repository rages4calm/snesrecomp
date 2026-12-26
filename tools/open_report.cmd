@echo off
setlocal
rem Drop a problem report (.zip) on this file to see it in the game.
rem The game's program is asked for once and remembered.
if "%~1"=="" echo Drop a report zip on this file.& pause & exit /b 1
set "KEEP=%LOCALAPPDATA%\snesrecomp-open-report.txt"
set "GAME="
if not "%~2"=="" echo One report at a time: only the first file is opened.
python "%~dp0open_report.py" "%~1" || (pause & exit /b 1)
echo.
if exist "%KEEP%" set /p GAME=<"%KEEP%"
if defined GAME set "GAME=%GAME:"=%"
if defined GAME echo Game: "%GAME%"
set "NEW="
set /p "NEW=Enter to use it, or drop another game's .exe here: "
if defined NEW set "GAME=%NEW:"=%"
if not defined GAME exit /b 1
>"%KEEP%" echo "%GAME%"
python "%~dp0open_report.py" "%~1" --game "%GAME%"
if not "%errorlevel%"=="0" pause
