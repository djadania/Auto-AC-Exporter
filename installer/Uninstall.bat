@echo off
rem Removes what Install.bat put in place. Exported cars are never touched.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install.ps1" -Uninstall %*
