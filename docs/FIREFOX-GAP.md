# Firefox 2.0.0.20: what it actually asks for

Measured, not estimated. The binary was fetched and its import tables parsed; every number
below comes from the file.

## Provenance

- Installer: `https://archive.mozilla.org/pub/firefox/releases/2.0.0.20/win32/en-US/Firefox%20Setup%202.0.0.20.exe`,
  6,048,152 bytes, md5 `be504a7c00f29b5feb332a51f7d68f69`.
- Extracted with `7z x`; the program is `nonlocalized/firefox.exe`, 7,678,568 bytes, timestamp 1229537808
  (17 Dec 2008), PE32 i386, 4 sections, image base 0x10000000.
- No relocations (`.reloc` is empty), no delay-load imports, no TLS directory. That is the one
  piece of good news: the image can be loaded at its stated base and never has to be fixed up,
  and nothing calls back through a TLS callback before `main`.

Nothing of it is shipped in the tree or the image; it is a build-time target and a measurement.

## What it imports

`firefox.exe` itself imports **2203 functions from 20 DLLs** (2,181 by name, 22 by ordinal).

The Windows side of that is 520 functions:

| DLL | imported | already in `kernel/core/win32.c` |
| --- | --- | --- |
| KERNEL32.dll | 93 | 1 |
| USER32.dll | 143 | 14 |
| GDI32.dll | 91 | 4 |
| MSVCRT.dll | 114 | 0 |
| ADVAPI32.dll | 14 | 0 |
| SHELL32.dll | 12 | 0 |
| ole32.dll | 18 | 0 |
| OLEAUT32.dll | 22 | 0 |
| comdlg32.dll | 6 | 0 |
| WINSPOOL.DRV | 4 | 0 |
| VERSION.dll | 3 | 0 |

**454 of 520 are missing.** The 19 that existed when this was measured were the ones the
notepad-class programs needed; the Win32 port step has since bound 47 more of the 501 - the heap
and string group, the file handles, the sync and identity group, the A/W conversion pair, and the
paths, environment and version group - so 66 of the 520 are bound
and each of them is reached by a real PE program in `tests/test_exe.c`. The count below is the
measurement as taken and has not been re-derived per DLL.

The other 1,683 imports are Firefox's own libraries, which are also PE files and have to load
and run as well:

| Firefox library | imports from firefox.exe |
| --- | --- |
| xpcom_core.dll | 894 |
| nss3.dll | 259 |
| js3250.dll | 236 |
| nspr4.dll | 136 |
| smime3.dll | 69 |
| plc4.dll | 25 |
| xpcom_compat.dll | 24 |
| ssl3.dll | 23 |
| plds4.dll | 17 |

Each of those libraries imports more Windows APIs of its own (threads, sockets, the registry,
time, locale), so 520 is a floor for the Win32 surface, not a total.

## What the missing functions actually are

Grouped by what they would need behind them:

- **Files and memory**: CreateFileW, CreateFileA, ReadFile, WriteFile, SetFilePointer
- **Threads and sync**: WaitForSingleObject, EnterCriticalSection, InterlockedIncrement, TlsAlloc, Sleep
- **Registry**: RegCloseKey
- **COM**: CoInitialize, CoCreateInstance
- **Windows and GDI**: CreateWindowExW, GetMessageW, DispatchMessageW, BeginPaint, BitBlt, SelectObject
- **C runtime**: malloc, free, fopen, _initterm, __CxxFrameHandler, _purecall
- **Sockets and net**: not imported by firefox.exe directly

## The honest size of it

- The loader has to map a 7.3 MB image; the current PE path is written for notepad-class
  programs and refuses anything past 128 KiB.
- 501 Windows functions, most of them needing a real object behind them: a handle table,
  a heap per process, threads with a scheduler, file mappings, the registry as a real store.
- Then the nine Firefox DLLs, XPCOM component registration, and a JS engine that has to
  actually run.
- A browser on a kernel that has never run a threaded Win32 program is not a week of work.
  The honest shape is: every one of those 501 functions is small, and the thing that makes it
  a long job is that they are useless individually - nothing shows a window until most of
  them exist together.

## The list

Every missing name, by DLL. Ordinals are MSVCRT exports by number and need the matching
import library or a hand-written table.

### KERNEL32.dll (92 missing)

AllocConsole, CloseHandle, CompareStringA, CompareStringW, CreateEventA, CreateFileA, CreateFileW,
CreateMutexA, CreateProcessA, DeleteCriticalSection, DeleteFileA, DeleteFileW, EnterCriticalSection,
ExpandEnvironmentStringsA, ExpandEnvironmentStringsW, FileTimeToSystemTime, FlushFileBuffers,
FormatMessageA, FreeLibrary, GetACP, GetCommandLineA, GetCurrentDirectoryA, GetCurrentProcessId,
GetCurrentThreadId, GetDateFormatA, GetDateFormatW, GetDriveTypeA, GetEnvironmentVariableA,
GetFileAttributesA, GetFileAttributesW, GetFileSize, GetFullPathNameA, GetFullPathNameW,
GetLastError, GetLocaleInfoA, GetModuleFileNameA, GetModuleHandleA, GetProcAddress, GetProcessHeap,
GetProfileStringA, GetShortPathNameA, GetStartupInfoA, GetStdHandle, GetSystemDefaultLCID,
GetSystemTime, GetSystemTimeAsFileTime, GetTempPathA, GetTempPathW, GetTimeFormatA, GetTimeFormatW,
GetUserDefaultLCID, GetVersionExA, GetWindowsDirectoryA, GlobalAlloc, GlobalFree, GlobalLock,
GlobalSize, GlobalUnlock, HeapAlloc, HeapFree, InitializeCriticalSection, InterlockedDecrement,
InterlockedIncrement, IsDBCSLeadByteEx, LCMapStringA, LCMapStringW, LeaveCriticalSection,
LoadLibraryA, LocalFree, LockFile, LockFileEx, MultiByteToWideChar, OpenProcess, OpenSemaphoreA,
ReadFile, ReleaseMutex, ReleaseSemaphore, SetCurrentDirectoryA, SetEndOfFile, SetErrorMode,
SetEvent, SetFilePointer, SetLastError, TlsAlloc, TlsGetValue, TlsSetValue, UnlockFile,
WaitForMultipleObjects, WaitForSingleObject, WideCharToMultiByte, WriteFile, lstrlenW

### USER32.dll (129 missing)

ActivateKeyboardLayout, BeginDeferWindowPos, CallNextHookEx, CallWindowProcA, CallWindowProcW,
ClientToScreen, CloseClipboard, CreateCaret, CreateDialogIndirectParamA, CreateIconIndirect,
CreateWindowExA, DdeAccessData, DdeCmpStringHandles, DdeCreateDataHandle, DdeCreateStringHandleA,
DdeFreeStringHandle, DdeInitializeA, DdeNameService, DdeQueryStringA, DdeUnaccessData,
DdeUninitialize, DefWindowProcA, DeferWindowPos, DestroyCaret, DestroyIcon, DestroyWindow,
DispatchMessageA, DrawEdge, DrawFocusRect, DrawFrameControl, EnableWindow, EndDeferWindowPos,
EnumChildWindows, EnumThreadWindows, EnumWindows, FindWindowA, FlashWindow, FrameRect,
GetCaretBlinkTime, GetClassLongA, GetClassNameA, GetClassNameW, GetClipboardData, GetDC,
GetDesktopWindow, GetDialogBaseUnits, GetDlgItem, GetDoubleClickTime, GetFocus, GetForegroundWindow,
GetIconInfo, GetKeyState, GetKeyboardLayout, GetKeyboardLayoutList, GetKeyboardLayoutNameA, GetMenu,
GetMessageA, GetMessagePos, GetMessageTime, GetParent, GetPropA, GetQueueStatus, GetSysColor,
GetSysColorBrush, GetSystemMetrics, GetTopWindow, GetUpdateRect, GetWindow, GetWindowLongA,
GetWindowLongW, GetWindowPlacement, GetWindowRect, GetWindowThreadProcessId, InflateRect,
InvalidateRgn, InvertRect, IsClipboardFormatAvailable, IsIconic, IsRectEmpty, IsWindow,
IsWindowEnabled, IsWindowVisible, KillTimer, LoadCursorA, LoadIconA, LoadImageA, LoadImageW,
MapVirtualKeyA, MessageBeep, OpenClipboard, PeekMessageA, PeekMessageW, PtInRect, RedrawWindow,
RegisterClassA, RegisterClassW, RegisterClipboardFormatA, RegisterWindowMessageA, ReleaseCapture,
ReleaseDC, RemovePropA, ScreenToClient, ScrollWindowEx, SendMessageA, SendMessageW, SetCapture,
SetCaretPos, SetClassLongA, SetCursor, SetFocus, SetForegroundWindow, SetParent, SetPropA, SetRect,
SetSysColors, SetTimer, SetWindowLongA, SetWindowLongW, SetWindowPos, SetWindowRgn, SetWindowTextA,
SetWindowsHookExA, SystemParametersInfoA, UnhookWindowsHookEx, UnregisterClassA, UnregisterClassW,
ValidateRect, WaitMessage, WindowFromPoint

### GDI32.dll (87 missing)

AbortDoc, Arc, BitBlt, CombineRgn, CreateBitmap, CreateCompatibleBitmap, CreateCompatibleDC,
CreateDCA, CreateDIBSection, CreateDIBitmap, CreateFontIndirectA, CreateFontIndirectW,
CreateHalftonePalette, CreatePatternBrush, CreatePen, CreateRectRgn, DeleteDC, Ellipse, EndDoc,
EndPage, EnumFontFamiliesA, EnumFontFamiliesExA, EqualRgn, ExcludeClipRect, ExtCreateRegion,
ExtSelectClipRgn, ExtTextOutA, ExtTextOutW, GdiFlush, GetCharacterPlacementW, GetClipBox,
GetClipRgn, GetDIBits, GetDeviceCaps, GetFontData, GetGlyphOutlineA, GetGlyphOutlineW, GetObjectA,
GetOutlineTextMetricsA, GetRegionData, GetRgnBox, GetStockObject, GetTextAlign, GetTextCharset,
GetTextCharsetInfo, GetTextExtentPoint32A, GetTextExtentPoint32W, GetTextExtentPointA,
GetTextExtentPointW, GetTextFaceA, GetTextMetricsA, IntersectClipRect, LineDDA, LineTo,
ModifyWorldTransform, MoveToEx, OffsetRgn, Pie, Polygon, Polyline, RealizePalette, RectInRegion,
RestoreDC, SaveDC, SelectClipRgn, SelectObject, SelectPalette, SetArcDirection, SetBkMode,
SetBrushOrgEx, SetDIBits, SetDIBitsToDevice, SetGraphicsMode, SetMapMode, SetPixel, SetPolyFillMode,
SetROP2, SetRectRgn, SetStretchBltMode, SetTextAlign, SetWorldTransform, StartDocA, StartPage,
StretchBlt, StretchDIBits, UnrealizeObject, UpdateColors

### MSVCRT.dll (114 missing)

??2@YAPAXI@Z, ??3@YAXPAX@Z, _XcptFilter, __CxxFrameHandler, __dllonexit, __getmainargs,
__mb_cur_max, __p___argc, __p___argv, __p__commode, __p__fmode, __set_app_type, __setusermatherr,
_acmdln, _adjust_fdiv, _chdir, _controlfp, _errno, _except_handler3, _exit, _fdopen, _fileno, _ftol,
_fullpath, _get_osfhandle, _getcwd, _getpid, _initterm, _iob, _isctype, _onexit, _open_osfhandle,
_pctype, _purecall, _setjmp3, _snprintf, _strcmpi, _strdup, _strnicmp, _wcsnicmp, abort, abs, acos,
atan2, atof, atoi, atol, calloc, ceil, cos, exit, fabs, fclose, fflush, fgets, floor, fmod, fopen,
fprintf, fputs, fread, free, fseek, ftell, fwrite, getenv, isalnum, isalpha, isdigit, isspace,
localtime, log, log10, longjmp, malloc, memchr, memcmp, memcpy, memmove, memset, mktime, pow,
printf, qsort, rand, realloc, setbuf, sin, sprintf, sqrt, srand, sscanf, strcat, strchr, strcmp,
strcpy, strcspn, strerror, strlen, strncmp, strncpy, strrchr, strstr, strtok, strtoul, tan, time,
tolower, toupper, towlower, wcscmp, wcscpy, wcslen, wcsncpy

### ADVAPI32.dll (14 missing)

GetUserNameA, OpenProcessToken, OpenSCManagerA, OpenServiceA, QueryServiceStatus, RegCloseKey,
RegCreateKeyA, RegCreateKeyExA, RegDeleteKeyA, RegDeleteValueA, RegEnumKeyExA, RegOpenKeyExA,
RegQueryValueExA, RegSetValueExA

### SHELL32.dll (12 missing)

DragQueryFileA, DragQueryFileW, SHAddToRecentDocs, SHBrowseForFolderA, SHChangeNotify,
SHGetDesktopFolder, SHGetFileInfoA, SHGetMalloc, SHGetPathFromIDListA, SHGetSpecialFolderLocation,
ShellExecuteA, ShellExecuteExA

### ole32.dll (18 missing)

CLSIDFromProgID, CLSIDFromString, CoCreateInstance, CoInitialize, CoLockObjectExternal,
CoTaskMemFree, CoUninitialize, DoDragDrop, OleFlushClipboard, OleGetClipboard, OleInitialize,
OleQueryLinkFromData, OleSetClipboard, OleUninitialize, RegisterDragDrop, ReleaseStgMedium,
RevokeDragDrop, StringFromCLSID

### OLEAUT32.dll (22 missing)

#10, #12, #149, #150, #17, #19, #2, #20, #200, #201, #202, #23, #24, #25, #39, #4, #411, #6, #7,
#77, #8, #9

### comdlg32.dll (6 missing)

CommDlgExtendedError, GetOpenFileNameA, GetOpenFileNameW, GetSaveFileNameA, GetSaveFileNameW,
PrintDlgA

### WINSPOOL.DRV (4 missing)

ClosePrinter, DocumentPropertiesA, EnumPrintersA, OpenPrinterA

### VERSION.dll (3 missing)

GetFileVersionInfoA, GetFileVersionInfoSizeA, VerQueryValueA

