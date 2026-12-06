@echo off
rem Double-click, or: tools\run.bat -Data D:\SWBF3\DATA   (see tools\run.ps1)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0run.ps1" %*
if errorlevel 1 pause
