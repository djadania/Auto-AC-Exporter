@echo off
rem Installs the exporter: the plugin into Automation, the in-game apps into Assetto Corsa,
rem and acTweaker with a Start menu shortcut. See install.ps1 beside this for the details.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install.ps1" %*
