@echo off
cd /d "%~dp0"
if not exist examhall.exe (
  echo Build the program first using build.cmd.
  pause
  exit /b 1
)
start "" http://localhost:8080
examhall.exe
pause
