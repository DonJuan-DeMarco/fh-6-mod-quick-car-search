@echo off
rem Builds dist\FH6QuickSearch\FH6QuickSearch.exe (needs Python 3.10+ from python.org)
python -m pip install --upgrade pyinstaller -r requirements.txt || exit /b 1
python -m PyInstaller --noconfirm --windowed --name FH6QuickSearch --collect-submodules winrt run.pyw || exit /b 1
xcopy /E /I /Y data dist\FH6QuickSearch\data >nul
copy /Y config.example.json dist\FH6QuickSearch\ >nul
echo.
echo Done: dist\FH6QuickSearch\FH6QuickSearch.exe
