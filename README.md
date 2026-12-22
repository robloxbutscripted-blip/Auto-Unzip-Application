# AutoUnzipper

Lightweight Windows background utility written in pure Win32 C++ that watches your Downloads folder and automatically extracts .zip, .jar, and .jz archives as soon as they finish downloading.

## Features
- Ultra-Lightweight native Win32 C++ (~1 MB RAM, zero external DLLs)
- Instant directory watching via FindFirstChangeNotificationW
- Dark mode UI and system tray notifications
- Built-in auto-updater

## Build
Open the x64 Native Tools Command Prompt for VS and run:
                                                                                                                                                                                                                                ```cmd rc /nologo app.rc cl /O1 /GS- /EHsc /MT AutoUnzipper.cpp app.res kernel32.lib user32.lib gdi32.lib advapi32.lib shell32.lib ole32.lib dwmapi.lib winhttp.lib /Fe:AutoUnzipper.exe /link /SUBSYSTEM:WINDOWS ```
