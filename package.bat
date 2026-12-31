@echo off
rem Builds Rads and puts the exe plus a shareable zip on your Desktop.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\package.ps1"
