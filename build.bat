@echo off
setlocal

set "PROJECT_DIR=%~dp0."
set "BUILD_DIR=%~dp0build"

if not exist "%BUILD_DIR%" mkdir "%BUILD_DIR%"

if "%1"=="" (
    set "TESSERACT_DIR=C:\Tesseract-OCR"
) else (
    set "TESSERACT_DIR=%~1"
)

echo Tesseract directory: %TESSERACT_DIR%

cmake -B "%BUILD_DIR%" -S "%PROJECT_DIR%" -DTESSERACT_DIR="%TESSERACT_DIR%"
if %ERRORLEVEL% neq 0 (
    echo [ERROR] CMake configuration failed.
    exit /b 1
)

cmake --build "%BUILD_DIR%" --config Release
if %ERRORLEVEL% neq 0 (
    echo [ERROR] Build failed.
    exit /b 1
)

echo.
echo [SUCCESS] Build complete!
echo Executable: %BUILD_DIR%\Release\screen-ai-assistant.exe

endlocal
