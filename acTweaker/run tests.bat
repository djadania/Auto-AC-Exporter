@echo off
rem Check acTweaker without opening it: both headless suites, plus the window built
rem against the real car library and thrown away. Nothing here touches an installed car.
rem
rem Always pauses, because the result is the whole point of running it.
cd /d "%~dp0"

python run_tests.py
echo.
pause
