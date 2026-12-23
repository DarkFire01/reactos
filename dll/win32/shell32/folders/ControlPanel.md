# Control Panel in the ReactOS shell

## Reference and scope

I checked the Windows 7 SP1 x86 Shell32 and ExplorerFrame images, both version 6.1.7601.24468, under `Reference/WddmReference/Reference/win7`. Line numbers below refer to the adjacent `.c` listings. The measurements describe that build. The public interfaces and registration formats are the compatibility targets. No Windows resource or implementation is needed by the ReactOS build.

## Following a user action

1. Home, a category and All Control Panel Items are shell destinations. The Home parsing name is `::{26EE0668-A00A-44D7-9371-BEB064C98683}`. Append a backslash and a decimal category ID for a category. Zero selects All Items. The old `{21EC2020-3AEA-1069-A2DD-08002B30309D}` folder remains important for classic enumeration. Shell32 lines 134345, 134984 to 135062 and 247658 to 247669 show binding and parsing.
2. The preferred landing view and the size of icons in All Items are independent. Safe mode forces the classic view. If present, the Explorer policy `ForceClassicControlPanel` overrides the user preference in either direction. Otherwise `HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\ControlPanel\StartupPage` selects Home at 0 or when absent, and All Items at 1. `AllItemsIconView` selects large at 0 and small at 1. Navigating into a category is distinct from choosing a new default. See Shell32 lines 247303 to 247320, 498844 to 498879, 605041 to 605051 and 605286 to 605337, and [GetCurrentView](https://learn.microsoft.com/en-us/windows/win32/api/shobjidl_core/nf-shobjidl_core-iopencontrolpanel-getcurrentview).
3. A canonical name identifies an item independently of its translated caption. A page belongs to the item. The shell resolves the registration, applies restrictions, chooses the primary category for the path and routes the request. Keep the owner or browser site when available. See Shell32 lines 221641 to 221736 and 247160 to 247653, [Open](https://learn.microsoft.com/en-us/windows/win32/api/shobjidl_core/nf-shobjidl_core-iopencontrolpanel-open), [GetPath](https://learn.microsoft.com/en-us/windows/win32/api/shobjidl_core/nf-shobjidl_core-iopencontrolpanel-getpath) and [control.exe](https://learn.microsoft.com/en-us/windows/win32/shell/executing-control-panel-items).
4. Home uses a short list of links. Opening a category shows the applets and their related actions. All Items sorts applets by localized name. Searching also finds individual actions by keywords. Shell32 lines 194925 to 195050, 220275, 248820 to 248939, 249380 to 249745 and 255588 to 255613 separate these responsibilities. The frame supplies navigation and search. Shell32 UI resources 17, 18, 23 and 24 describe the navigation and content areas. ExplorerFrame UI resource 40960 supplies frame styling.

## Home layout

The [Windows 7 walkthrough](https://download.microsoft.com/download/9/a/3/9a36304d-cb64-427e-a184-4ed1bb556712/win7_sbs_earlycontent_ch1.pdf#page=36) shows two columns in reading order. These are candidate link counts from resource 20, before filtering.

| Left column | Candidates | Right column | Candidates |
| :--- | ---: | :--- | ---: |
| 5 System and Security | 6 | 9 User Accounts and Family Safety | 3 |
| 3 Network and Internet | 3 | 1 Appearance and Personalization | 4 |
| 2 Hardware and Sound | 4 | 6 Clock, Language, and Region | 3 |
| 8 Programs | 3 | 7 Ease of Access | 2 |

The [category rules](https://learn.microsoft.com/en-us/windows/win32/shell/assigning-control-panel-categories) map old IDs 4, 10 and 11 to 2, 5 and 0. An unclassified item remains reachable in All Items. Category 9 has a shorter title on domain members. Membership can be plural. For example, the reference places Display under both Appearance and Hardware.

## What extensions need

* An [executable or namespace item](https://learn.microsoft.com/en-us/windows/win32/shell/how-to-register-an-executable-control-panel-item-registration-) has an Explorer ControlPanel NameSpace entry and a class registration. The class supplies the localized name, icon, open verb, `System.ApplicationName`, comma separated `System.ControlPanel.Category` and optional `System.Software.TasksFileUrl`.
* A [DLL applet](https://learn.microsoft.com/en-us/windows/win32/shell/how-to-register-dll-control-panel-item-registration-) can be discovered in System32 or through the Control Panel Cpls keys. Extended Properties associate metadata with the module path. One file can enumerate multiple entries. Keep the applet index distinct from the property page. The [CPL protocol](https://learn.microsoft.com/en-us/windows/win32/shell/message-processing) includes initialization, enumeration, inquiry, optional parameters, default invocation and cleanup. Keep the existing loader and property sheet extensions.
* [Task links](https://learn.microsoft.com/en-us/windows/win32/shell/creating-searchable-task-links) can be stored in a file or a module resource. Shell32 lines 250012 to 250198 associate the source with an application GUID. Resolve task references within that catalog, expand localized strings, check availability, and distinguish named targets with optional pages from commands. A shield indicates a privileged action. Discovering a task must never run its command.
* There is a fast path and a slower pass for discovery in Shell32 lines 248359, 248712, 251704, 254163 and 255023. A production cache must invalidate on install, removal, language or policy changes. Keep slow or broken providers off the UI thread and avoid retaining stale icons or PIDLs.

### Counts from the local reference

I parsed the XML resources as trees and compared IDs case insensitively. Resource 20 has 28 Home references across eight categories. All 28 resolve in resource 21. Resource 21 contains 53 application records and 345 direct task definitions. Of those, 182 use commands and 163 use named targets, including 81 with explicit pages. The data includes 44 elevation markers and 1,540 keyword elements. These counts describe definitions, not the visible results on any particular machine.

Combining the Home and category lists yields 149 distinct referenced IDs. Of those, 147 match definitions within the pair. Two need a source outside this match or should be skipped. The other 198 definitions have no direct link in either list. Searching just the visible labels would miss much of the catalog.

## Launcher and window ownership

The [command line entry point](https://learn.microsoft.com/en-us/windows/win32/shell/executing-control-panel-items) is `control.exe`. A caller already in the shell can request a destination through COM. In the Windows 7 listings, Explorer lines 22365 to 22372 request User Accounts, lines 62976 to 62983 request Notification Area Icons, and ExplorerFrame lines 155548 to 155555 request Sync Center. Shell32 lines 247438 to 247580 resolve the target and invoke the shell. A namespace view can remain within the browser. A separate executable or a traditional property sheet can have its own lifetime.

## ReactOS starting point

The amd64 LiveCD contains 21 System32 CPL files. `main.cpl` contains Mouse and Keyboard. Network Connections already has a namespace folder, and `console.dll` registers via Cpls. `CControlPanelFolder.cpp` enumerates those two provider types. Its original registry reader used a character count as a byte count. Five shell class registrations already carry the older numeric category property. The original `control.exe` parsed a page argument that `IOpenControlPanel::Open` discarded. The original view always reported classic. Explorer's Computer tile, Start delegate, tray and account badge take different paths to that interface.

[Personalization and Display](https://learn.microsoft.com/en-us/windows/win32/shell/controlpanel-canonical-names) are separate destinations. Windows 7 exposes `Microsoft.Personalization` with `pageWallpaper` and `pageColorization`, and `Microsoft.Display` with `Settings`. Shell32 line 247589 has an alternate wallpaper route for systems lacking the full experience. DWM being off alone does not establish that condition. The local reference set lacks the two page implementations. Shell32 lines 183494 and 215819 also describe desktop slideshow settings.

## First implementation

* `PanelCatalog.cpp` holds category definitions, policy and initial view selection, canonical names, registration lookup and page routing. `control.exe` goes through the same COM class as shell callers. The default folder can still open through the old path if the new class is unavailable.
* `CControlPanelFolder.cpp` provides the Home namespace, numeric child folders, bindings and the classic provider enumerator. `PanelView.cpp` implements the native shell view with keyboard focus, scrolling, category links and icon views. ExplorerFrame owns the travel buttons, address field and live text filter. The view uses stock ReactOS icons and system colors in high contrast mode.
* `PanelTasks.cpp` reads a local file or data resource using XmlLite with DTD processing prohibited. The initial subset supports matching application IDs, task IDs, category references, names, repeated keywords and named Control Panel destinations with optional pages. The source is limited to 1 MiB and 512 task definitions per item. The application definition must precede its category references. Unsupported task types are omitted.
* Remaining work includes slow provider isolation and caching, command tasks, elevation, conditions, category specific title overrides, domain variants, more localized resources, and the remaining applet pages.

## Desktop settings

The two desktop context menu commands, the category links and `control.exe /name` open the same Explorer destinations. The shell view owns a child page for each destination and the frame handles search and navigation history. Existing callers can still open `desk.cpl` directly. Advanced settings, sounds and the screen saver use the existing property sheets.

* Personalization reads installed visual styles and user [theme files](https://learn.microsoft.com/en-us/windows/win32/controls/themesfileformat-overview) under `%LOCALAPPDATA%\ReactOS\Themes`. Orbit Basic and Glass share the visual style. Composition determines which variant is active. Save theme records style, composition, tint, wallpaper position and the selected pictures. The sound scheme and screen saver remain independent. A read only profile can use volatile session storage after confirmation.
* Desktop Background accepts up to 64 local BMP or JPEG pictures. JPEG conversion requires a writable profile. The Explorer tray owns the slideshow timer. It checks the current wallpaper before changing pictures so choosing a different background elsewhere stops playback.
* Window Color previews tint while DWM is running. Leaving the page without saving restores the previous tint. Basic keeps its solid frames.
* Screen Resolution reads display devices and the modes reported by the driver. It uses [ChangeDisplaySettingsExW](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-changedisplaysettingsexw) to test, temporarily switch and verify the requested modes. Choosing Keep changes saves the settings. Revert, Escape and the 15 second timeout restore the previous arrangement. The driver must support the requested orientation, refresh rate and display topology.

## System

Windows 7 Shell32 lines 600606 to 600621 open `Microsoft.System` from Computer Properties using the current browser site. Line 354929 checks the Computer Properties policy. Windows 7 Explorer line 62284 routes Win+Pause through `control.exe system`.

The ReactOS shell resolves System under category 5. The overview uses the ReactOS build identity, the hardware description registry, memory status and workstation join information. Installed memory requires a valid firmware total. Copy system information places the displayed values on the clipboard. The named settings links use the existing System Properties dialogs in `sysdm.cpl`.

### System regression checks

1. Open System from Computer Properties, the Explorer command bar, Win+Pause, `control system` and `control /name Microsoft.System`. Check Back and Forward in the same Explorer window.
2. Verify the computer name and group against System Properties. Check the memory label with and without a firmware total. Copy the values into Notepad.
3. Open Device Manager and the advanced dialogs. Cancel without changing settings. Check `control /name Microsoft.System /page Advanced` and the legacy commands `control sysdm.cpl`, `control sysdm.cpl,,3` and `control sysdm.cpl,,-1`.
4. Resize the window below sidebar width and check the links at the bottom. Verify both Orbit Basic and Orbit Glass.

## Power Options

Windows 7 Shell32 line 35506 identifies the Power Options class. The [Control Panel page names](https://learn.microsoft.com/en-us/windows/win32/shell/controlpanel-canonical-names#power-options) are `pagePlanSettings` and `pageGlobalSettings`. ReactOS also accepts `CreatePlan`. A specific plan's GUID travels in its folder ID so editing an inactive plan leaves the current plan alone.

Power Options reads and updates the schemes exposed by PowrProf. Changing a radio button activates a plan immediately. The editor stages its changes until Save. Button actions apply across the listed plans. Timers only affect the selected plan. The classic `powercfg.cpl` uses the older numbered schemes and remains available separately.

### Power regression checks

1. From System, open Power Options, expand the extra plans, and activate a plan. Check the active selection in a second window.
2. Edit an inactive plan. Cancel a change, reopen it, then save a different time. Reopen the page and check both the saved time and the active plan.
3. Create a copy with a unique name, switch back to the original, and delete only the test copy. Verify that deletion needs confirmation.
4. Open both named pages with `control /name Microsoft.PowerOptions /page` followed by the page name. Check which controls are offered for the reported battery, lid and sleep capabilities.

## User Accounts

The Start menu picture requests [Microsoft.UserAccounts](https://learn.microsoft.com/en-us/windows/win32/shell/controlpanel-canonical-names#user-accounts). The Windows 7 Explorer listing shows this at lines 22365 to 22372. The Shell32 listing identifies the account folder at line 35504, uses the local account service at lines 708636 and 708715 and notifies the shell of a profile change at line 489670. The layout and the four subpage names below are ReactOS choices.

Category 9, the account picture and `control userpasswords` open the same page. The shell resolves `usrmgr.cpl` for policy checks. The applet still owns account creation, group membership, profile settings and the advanced list. Its parameterized entry points accept `Create` and `User:` followed by a local sign-in name. Explorer passes the parameter directly to the applet.

The personal pages compare the process user SID to the local account SID. A system session or an unmatched identity can preview pictures. Only the signed-in local user can commit personal changes from these pages. The name editor changes the full name and keeps the sign-in name and profile directory. The picture picker stores a square bitmap in the account property store. Choosing the default picture removes the override.

### User Accounts regression checks

On a disposable installation open `control /name Microsoft.UserAccounts` through Run and compare it with the Start menu picture. Repeat with `/page ManageAccounts`, `/page ChangePicture`, `/page ChangeName` and `/page ChangePassword`. Check Back, Forward, keyboard focus, a narrow window and a maximized window in Basic and Glass.

* Change the picture and display name. Open Start immediately and again after signing back in. Confirm the profile entry still opens the same folder.
* Check a disabled account and cancel its properties. Open the new user dialog, cancel, and verify the list. Check that a new local account appears after creation.
* With a standard account check the available actions and cancellation. Try an empty new password and ensure no change occurs. With the default picture policy enabled, verify the picker cannot save.
* On the LiveCD, verify that the account list includes the built-in users and contains no empty list notice. Preview a picture and confirm that no save button appears for SYSTEM.

## Network and Sharing Center

Windows 7 Shell32 lines 658170 to 658186 open the center through the Control Panel site. Line 35518 identifies its class. The [canonical item name](https://learn.microsoft.com/en-us/windows/win32/shell/controlpanel-canonical-names#network-and-sharing-center) and category 3 resolve to the Explorer page. The ReactOS subpages use the names `SetUp` and `Diagnose`. Network Connections keeps its original class and shell folder. Its Control Panel path, `ncpa.cpl` and `control netconnections` open the adapter view.

The page reads the interface table, address configuration and wireless association on a worker. The map uses the reported link and default gateway. It sends no traffic to an Internet test site. The diagnostic page reports local configuration problems and leaves Internet reachability unverified. Connection properties use the protocol pages supplied by NetShell.

NetShell enumerates present network devices by NetCfgInstanceId, including adapters without an active IP interface. Its connection manager supplies the identity used for rename, properties, disable and enable. The tray and both views use the same connection methods. A disconnected cable alone does not disable the adapter.

### Network regression checks

1. Open `control.exe /name Microsoft.NetworkAndSharingCenter`, the Network and Internet category and the network notification icon menu. Verify the title, Back and Forward, and the search term `adapter`.
2. Boot with no adapter, then with a virtual Ethernet adapter. Compare the name, address and gateway with `ipconfig /all`. Disconnect the virtual cable and wait for the next refresh. Reconnect it and check the active row and status dialog.
3. On a disposable guest, open Change adapter settings. Rename the connection, open its properties and cancel. Disable that adapter and verify it is still listed. Enable it again and check its address and the tray. Verify the same pair of operations through the original Network Connections folder.
4. On a system with a wireless adapter, open Connect to a network. Check that the selected adapter and network match the wireless flyout, then open the center from the flyout.
5. Keep Network Connections open. Disable the test adapter in that window, then enable it from the tray. Choose Diagnose from the tray menu while DHCP is running. Verify that both windows show the assigned address without a manual refresh.
6. From Diagnostics, go to Control Panel Home, Network and Internet, then Set up a new connection or network. Close that window. The original window should still respond. Open a second copy with `ncpa.cpl` and compare the two adapter icons.

## Adding a searchable task

In a disposable user profile, save this example as a local XML file. Under `HKCU\Software\Microsoft\Windows\CurrentVersion\Control Panel\Extended Properties\System.Software.TasksFileUrl`, add a string value named for the full path of `sysdm.cpl`. Set its data to the full path of the XML file. Use the actual System32 path for the running guest. Leave any existing registration intact by testing in a fresh profile.

```xml
<?xml version="1.0" encoding="UTF-8"?>
<applications xmlns="http://schemas.microsoft.com/windows/cpltasks/v1"
              xmlns:sh="http://schemas.microsoft.com/windows/tasks/v1">
  <application id="{BB06C0E4-D293-4f75-8A90-CB05B6477EEE}">
    <sh:task id="{1D6810EA-A674-4AEB-A44E-8975E03AD6FD}">
      <sh:name>Open display settings</sh:name>
      <sh:keywords>projector;multiscreen</sh:keywords>
      <sh:controlpanel name="Microsoft.Display" page="Settings" />
    </sh:task>
    <category id="5">
      <sh:task idref="{1D6810EA-A674-4AEB-A44E-8975E03AD6FD}" />
    </category>
  </application>
</applications>
```

The application ID selects System as the provider. The category references the task by ID. Its target opens the Settings page of Display. In the amd64 live guest, this appeared under System and Security and a search for `projector` returned the task.

## Regression checks

Use a disposable profile. Open Control Panel from Start, from the Computer toolbar and with `control.exe`. Navigate from Appearance to System, then use Back and Forward. In All Items switch between icon sizes, close, and reopen. Verify that returning to Category also changes the next landing page. The classic folder should still list unclassified items and both applets in `main.cpl`.

For page routing, try `control.exe /name Microsoft.Personalization /page pageColorization` and `control.exe /name Microsoft.Display /page Settings`. Cancel each page. Check the display map and the gaps between the buttons on first paint and after resizing. On a disposable guest, change resolution and let the countdown expire. Compare the mode and wallpaper with the initial desktop. Repeat and keep the change. Select two wallpapers at a ten second interval, close the page and verify the desktop changes twice. Save a theme and reopen it from a fresh window.

Search for wallpaper from the Explorer field. Test an external task by registering `System.Software.TasksFileUrl` for the system applet with its matching application ID. Give it a unique keyword and a target of Display with page Settings. Verify that the keyword finds the task, that the link opens the requested page and that the link disappears after removing the registration and refreshing. Keep the test XML off distribution media.
