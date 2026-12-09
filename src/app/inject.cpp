#include "inject.h"

#include <cwchar>

namespace phosphor {

DWORD LoadModuleInto(DWORD pid, const std::wstring& path) {
    HANDLE process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
                                     PROCESS_VM_WRITE | PROCESS_VM_READ | SYNCHRONIZE,
                                 FALSE, pid);
    if (!process) return GetLastError();
    DWORD result = 0;
    const SIZE_T bytes = (path.size() + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(process, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) {
        result = GetLastError();
    } else if (!WriteProcessMemory(process, remote, path.c_str(), bytes, nullptr)) {
        result = GetLastError();
    } else {
        // kernel32 sits at the same address in every process of a session, so our LoadLibraryW is the game's too.
        auto start = (LPTHREAD_START_ROUTINE)(void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW");
        HANDLE thread = CreateRemoteThread(process, nullptr, 0, start, remote, 0, nullptr);
        if (!thread) {
            result = GetLastError();
        } else {
            // The module's DllMain only starts a thread, so this returns quickly unless the game holds its loader lock.
            if (WaitForSingleObject(thread, 10000) == WAIT_OBJECT_0) {
                DWORD code = 0;
                GetExitCodeThread(thread, &code);
                if (code == 0) result = ERROR_MOD_NOT_FOUND;   // LoadLibraryW returned null
            } else {
                result = WAIT_TIMEOUT;
                remote = nullptr;   // still in use by the remote thread: leave it
            }
            CloseHandle(thread);
        }
    }
    if (remote) VirtualFreeEx(process, remote, 0, MEM_RELEASE);
    CloseHandle(process);
    return result;
}

namespace {

struct Job {
    DWORD pid;
    std::wstring path;
    std::wstring helper;   // 32-bit games: phosphor_load32.exe does the loading
    HWND notify;
};

// A 64-bit process can't call a 32-bit game's LoadLibraryW directly (its kernel32 is a different one), so a small
// 32-bit helper loads the module the same way and reports the result as its exit code.
DWORD LoadThroughHelper(const Job& job) {
    std::wstring cmd = L"\"" + job.helper + L"\" " + std::to_wstring(job.pid) + L" \"" + job.path + L"\"";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(job.helper.c_str(), &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return GetLastError();
    DWORD code = WAIT_TIMEOUT;
    if (WaitForSingleObject(pi.hProcess, 15000) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

DWORD WINAPI Worker(LPVOID p) {
    Job* job = static_cast<Job*>(p);
    const DWORD result = job->helper.empty() ? LoadModuleInto(job->pid, job->path) : LoadThroughHelper(*job);
    PostMessageW(job->notify, kMsgDxLoaded, (WPARAM)job->pid, (LPARAM)result);
    delete job;
    return 0;
}

}  // namespace

bool LoadDxModuleAsync(DWORD pid, const std::wstring& dllPath, const std::wstring& helper, HWND notify) {
    auto* job = new Job{pid, dllPath, helper, notify};
    HANDLE t = CreateThread(nullptr, 0, Worker, job, 0, nullptr);
    if (!t) {
        delete job;
        return false;
    }
    CloseHandle(t);
    return true;
}

std::wstring DxLoadError(DWORD code) {
    switch (code) {
    case ERROR_ACCESS_DENIED: return L"Windows blocked it. Try running Phosphor as administrator";
    case ERROR_MOD_NOT_FOUND: return L"the game refused the filter. Restart the game and try again";
    case WAIT_TIMEOUT: return L"the game didn't respond. Restart the game and try again";
    default: {
        wchar_t buf[96];
        std::swprintf(buf, 96, L"error %lu. Restart the game and try again", (unsigned long)code);
        return buf;
    }
    }
}

}  // namespace phosphor
