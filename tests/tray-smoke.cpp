// Run in an isolated Windows profile with an interactive desktop.
#include <windows.h>
#include <cstdio>
#include <string>
#include "../src/resource.h"

static HANDLE app;
static void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    std::fflush(stdout);
    if (!ok) {
        if (app) TerminateProcess(app, 1);
        ExitProcess(1);
    }
}
static HWND window(const wchar_t* type, const wchar_t* name = nullptr) {
    for (int n=0; n<80; ++n) {
        HWND found = FindWindowW(type, name);
        if (found && IsWindowVisible(found)) return found;
        Sleep(50);
    }
    return nullptr;
}
static HMENU popup() {
    const auto w = window(L"#32768");
    check(w != nullptr, "popup visible");
    Sleep(180);
    return reinterpret_cast<HMENU>(SendMessageW(w, 0x01E1, 0, 0));
}
static void point(HMENU menu, int position, bool click = false) {
    RECT r{};
    check(GetMenuItemRect(nullptr,menu,position,&r), "menu geometry");
    SetCursorPos((r.left+r.right)/2, (r.top+r.bottom)/2);
    Sleep(100);
    if (click) {
        mouse_event(MOUSEEVENTF_RIGHTDOWN,0,0,0,0);
        mouse_event(MOUSEEVENTF_RIGHTUP,0,0,0,0);
        Sleep(400);
    } else Sleep(600);
}
static void confirm(const wchar_t* title) {
    auto menu = popup();
    wchar_t text[256]{};
    GetMenuStringW(menu,0,text,256,MF_BYPOSITION);
    std::printf("context length %d items %d\n", int(wcslen(text)),GetMenuItemCount(menu));
    check(std::wstring(text)==title, "localized context action");
    point(menu,0);
    mouse_event(MOUSEEVENTF_LEFTDOWN,0,0,0,0);
    mouse_event(MOUSEEVENTF_LEFTUP,0,0,0,0);
    Sleep(350);
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 2 && argc != 3) return 1;
    const bool uk = argc == 3;
    std::wstring folder = std::wstring(_wgetenv(L"LOCALAPPDATA")) + L"\\Kadr";
    CreateDirectoryW(folder.c_str(),nullptr);
    auto ini = folder + L"\\settings.ini";
    check(GetFileAttributesW(ini.c_str()) == INVALID_FILE_ATTRIBUTES,"clean settings");
    auto f = _wfopen(ini.c_str(), L"wb");
    check(f != nullptr,"create profile");
    fputs("[Kadr]\r\n", f);
    fputs(uk ? "Language=1\r\nTrayCommand4=Lens\r\nTrayCommand5=OpenImage\r\nTrayCommand6=Compare\r\n" :
               "Language=2\r\n", f);
    fputs("Onboarded=1\r\nUpdateCheck=0\r\nSave=0\r\nCopy=1\r\n", f);
    fclose(f);
    STARTUPINFOW si{};
    si.cb=sizeof(si);
    PROCESS_INFORMATION proc{};
    check(CreateProcessW(argv[1],nullptr,nullptr,nullptr,FALSE,0,nullptr,nullptr,&si,&proc),"launch Vyriz");
    app=proc.hProcess;
    WaitForInputIdle(app,5000);
    Sleep(500);
    HWND tray=FindWindowW(L"Kadr.Tray",nullptr);
    check(tray != nullptr,"tray window");
    const auto show = [&] {
        SetCursorPos(80,120);
        PostMessageW(tray,WM_APP+1,0,WM_RBUTTONUP);
        return popup();
    };
    auto menu=show();
    const int offset = uk ? 3 : 0;
    check(GetMenuItemCount(menu)==10+offset,"compact top level");
    auto shape=CreateRectRgn(0,0,0,0);
    check(GetWindowRgn(window(L"#32768"),shape)>0 && !PtInRegion(shape,0,0),"rounded tray");
    DeleteObject(shape);
    point(menu,5+offset);
    auto tools=GetSubMenu(menu,5+offset);
    check(GetMenuItemCount(tools)==5,"five tool groups");
    point(tools,4);
    auto maintenance=GetSubMenu(tools,4);
    wchar_t label[256]{};
    GetMenuStringW(maintenance,1,label,256,MF_BYPOSITION);
    check(std::wstring(label)==(uk ? L"Print Screen для вікон адміністратора…" : L"Print Screen для окон администратора…"),"localized helper label");
    point(maintenance,0,true);
    if (uk) {
        auto replace = popup();
        check(GetMenuItemCount(replace)==7,"replacement list for all six pins");
        point(replace,4);
        mouse_event(MOUSEEVENTF_LEFTDOWN,0,0,0,0);
        mouse_event(MOUSEEVENTF_LEFTUP,0,0,0,0);
        Sleep(350);
    } else confirm(L"Добавить в быстрый доступ");
    menu=show();
    check(GetMenuItemID(menu,3)==44,"status pinned");
    point(menu,3,true);
    confirm(uk ? L"Вилучити зі швидкого доступу" : L"Убрать из быстрого доступа");
    menu=show();
    check(GetMenuItemCount(menu)==(uk ? 12 : 10),"removed from quick access");
    point(menu,uk ? 10 : 8);
    mouse_event(MOUSEEVENTF_LEFTDOWN,0,0,0,0);
    mouse_event(MOUSEEVENTF_LEFTUP,0,0,0,0);
    auto settings=window(L"#32770",uk ? L"Налаштування · Vyriz 4.19.0" : L"Настройки · Vyriz 4.19.0");
    check(settings != nullptr,"opened settings");
    check(settings && IsWindowVisible(GetDlgItem(settings,IDC_RUN_ADMIN)),"administrator setting visible");
    GetDlgItemTextW(settings,IDC_RUN_ADMIN,label,256);
    check(std::wstring(label).find(uk ? L"від імені адміністратора" : L"от администратора") != std::wstring::npos,"translated administrator setting");
    SendDlgItemMessageW(settings,IDC_RUN_ADMIN,BM_SETCHECK,BST_CHECKED,0);
    SendMessageW(settings,WM_COMMAND,IDOK,0);
    check(GetPrivateProfileIntW(L"Kadr",L"RunAsAdmin",0,ini.c_str())==1,"save opt-in");
    SendDlgItemMessageW(settings,IDC_RUN_ADMIN,BM_SETCHECK,BST_UNCHECKED,0);
    SendMessageW(settings,WM_COMMAND,IDOK,0);
    check(GetPrivateProfileIntW(L"Kadr",L"RunAsAdmin",1,ini.c_str())==0,"save opt-out");
    PostMessageW(tray,WM_CLOSE,0,0);
    check(WaitForSingleObject(app,3000)==WAIT_OBJECT_0,"exit");
    DeleteFileW(ini.c_str());
    return 0;
}
