@echo off
echo Menjalankan Server Website Pemantauan Pintar RAILSAFE-EH...
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0server\server.ps1" -Port 8080
pause
