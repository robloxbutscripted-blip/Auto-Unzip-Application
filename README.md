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

---

### Step 4: Publish `AutoUnzipper.exe` as a Release
1. On the right-hand sidebar of your repository page, click **Releases** -> **Create a new release**.
2. Click **Choose a tag**, type **`v1.0.0`**, and click **Create new tag: v1.0.0 on publish**.
3. Type **`AutoUnzipper v1.0.0`** in the **Release title** box.
4. Drag and drop your compiled **`AutoUnzipper.exe`** into the **Attach binaries** box near the bottom.
5. Click the green **Publish release** button.

<FollowUp>
  
Once you finish uploading and publishing, let me know if you want to test the **Update button** inside `AutoUnzipper.exe` or need help formatting your **Discord release post** with the new GitHub link!
</FollowUp>
Try without personalization
