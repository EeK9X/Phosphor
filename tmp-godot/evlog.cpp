#include <windows.h>
#include <cstdio>
FILE* f; DWORD t0;
void Say(const char* what, HWND w) {
    DWORD pid = 0; GetWindowThreadProcessId(w, &pid); RECT r{}; GetWindowRect(w, &r); char c[80] = {}; GetClassNameA(w, c, 79);
    fprintf(f, "%5lu %s pid %lu hwnd %p '%s' visible %d iconic %d size %ldx%ld owner %d ex %08lx\n", GetTickCount() - t0, what, pid, (void*)w, c, IsWindowVisible(w), IsIconic(w), r.right - r.left, r.bottom - r.top, GetWindow(w, GW_OWNER) != nullptr, GetWindowLongA(w, GWL_EXSTYLE));
    fflush(f);
}
void CALLBACK On(HWINEVENTHOOK, DWORD e, HWND w, LONG o, LONG, DWORD, DWORD) { if (o == OBJID_WINDOW && w && (e == EVENT_SYSTEM_FOREGROUND || !GetAncestor(w, GA_PARENT) || GetAncestor(w, GA_ROOT) == w)) Say(e == EVENT_SYSTEM_FOREGROUND ? "FOREGROUND" : e == EVENT_OBJECT_SHOW ? "show" : "create", w); }
int main(int argc, char** argv) {
    f = fopen(argv[1], "w"); t0 = GetTickCount();
    SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, 0, On, 0, 0, WINEVENT_OUTOFCONTEXT);
    SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_SHOW, 0, On, 0, 0, WINEVENT_OUTOFCONTEXT);
    HWND last = nullptr; SetTimer(nullptr, 1, 500, nullptr); MSG m;
    while (GetMessageA(&m, 0, 0, 0)) { if (m.message == WM_TIMER) { HWND w = GetForegroundWindow(); if (w != last) { last = w; Say("poll-foreground", w); } } DispatchMessageA(&m); }
}
