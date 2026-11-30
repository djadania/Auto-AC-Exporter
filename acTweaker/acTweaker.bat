@echo off
rem Open acTweaker. Double-click this, or run it from anywhere - it moves to its own
rem folder first, so the tool finds carlibrary.py and enginesound.py beside it.
rem
rem The console stays open ONLY if something goes wrong, so a crash leaves its traceback
rem on screen instead of vanishing with the window.
cd /d "%~dp0"

rem The py launcher first: python.org installs it even when python.exe is not on PATH.
where py >nul 2>nul
if errorlevel 1 (
    python actweaker.py
) else (
    py -3 actweaker.py
)
if errorlevel 1 (
    echo.
    echo acTweaker exited with an error - the traceback is above.
    pause
)
