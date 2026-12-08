@echo off
rem Serves this folder on http://127.0.0.1:8765 and opens it in the default browser.
cd /d "%~dp0"
start "" http://127.0.0.1:8765/
python -m http.server 8765 --bind 127.0.0.1
