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

[Personalization and Display](https://learn.microsoft.com/en-us/windows/win32/shell/controlpanel-canonical-names) are separate destinations. Windows 7 exposes `Microsoft.Personalization` with `pageWallpaper` and `pageColorization`, and `Microsoft.Display` with `Settings`. Shell32 line 247589 has an alternate wallpaper route for systems lacking the full experience. DWM being off alone does not establish that condition. The local reference set lacks the two page implementations. ReactOS can initially dispatch to the named Desktop, Appearance and Settings pages in `dll/cpl/desk/desk.c` while retaining the existing replacement hooks. Full galleries, monitor arrangement and mode confirmation are separate work.

## First implementation

* `PanelCatalog.cpp` holds category definitions, policy and initial view selection, canonical names, registration lookup and page routing. `control.exe` goes through the same COM class as shell callers. The default folder can still open through the old path if the new class is unavailable.
* `CControlPanelFolder.cpp` provides the Home namespace, numeric child folders, bindings and the classic provider enumerator. `PanelView.cpp` implements the native shell view with keyboard focus, scrolling, category links and icon views. ExplorerFrame owns the travel buttons, address field and live text filter. The view uses stock ReactOS icons and system colors in high contrast mode.
* `PanelTasks.cpp` reads a local file or data resource using XmlLite with DTD processing prohibited. The initial subset supports matching application IDs, task IDs, category references, names, repeated keywords and named Control Panel destinations with optional pages. The source is limited to 1 MiB and 512 task definitions per item. The application definition must precede its category references. Unsupported task types are omitted.
* Remaining work includes slow provider isolation and caching, command tasks, elevation, conditions, category specific title overrides, domain variants, more localized resources, and complete applet pages. The existing Display property sheet still provides both Display and Personalization content. This is a shell foundation with 16 built in links, not the complete Windows catalog.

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

For page routing, try `control.exe /name Microsoft.Personalization /page pageColorization` and `control.exe /name Microsoft.Display /page Settings`. Cancel each dialog. Search for wallpaper from the Explorer field. Test an external task by registering `System.Software.TasksFileUrl` for the system applet with its matching application ID. Give it a unique keyword and a target of Display with page Settings. Verify that the keyword finds the task, that the link opens the requested page and that the link disappears after removing the registration and refreshing. Keep the test XML off distribution media.
