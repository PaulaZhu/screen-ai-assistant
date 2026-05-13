@echo off
setlocal

echo This script will reinstall Tesseract-OCR with Development files.
echo.
echo Please select "Development files" when prompted during installation.
echo.
pause

if exist "%TEMP%\tesseract-setup.exe" (
    echo Using cached installer...
) else (
    echo Downloading Tesseract installer...
    powershell -Command "Invoke-WebRequest -Uri 'https://digi.bib.uni-mannheim.de/tesseract/tesseract-ocr-w64-setup-5.5.0.20241111.exe' -OutFile '%TEMP%\tesseract-setup.exe'"
)

echo.
echo Starting Tesseract installer...
echo IMPORTANT: When installer asks for components, CHECK "Development files"!
echo.
%TEMP%\tesseract-setup.exe

echo.
echo After installation completes, run build.bat again.
pause

endlocal
