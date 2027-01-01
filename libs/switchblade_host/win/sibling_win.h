// Shared Win32 predicate identifying a detached top-level Blood UI standard window owned by this
// process (such as the floating Scratchpad), distinct from the launcher panel itself and from
// auxiliary tool/popup/dialog windows (preview, tray, OCR, modal prompts).
#pragma once

#include <windows.h>
#include <stdbool.h>
#include <wchar.h>

static inline bool sb_win_is_detached_sibling(HWND hwnd, HWND panel_hwnd) {
    if (!hwnd || hwnd == panel_hwnd) return false;
    DWORD pid = 0u;
    (void)GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0u || pid != GetCurrentProcessId()) return false;
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if ((style & WS_POPUP) != 0 || (style & WS_CHILD) != 0) return false;
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((ex & WS_EX_TOOLWINDOW) != 0) return false;
    wchar_t cls[64];
    cls[0] = 0;
    if (GetClassNameW(hwnd, cls, (int)(sizeof(cls) / sizeof(cls[0]))) <= 0) return false;
    return _wcsicmp(cls, L"BloodUiWindowClass") == 0;
}
