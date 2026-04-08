#define UNICODE
#define _UNICODE

#include <windows.h>

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE prev_instance, PWSTR cmd_line, int show_cmd);

int WINAPI WinMain(HINSTANCE instance, HINSTANCE prev_instance, LPSTR cmd_line, int show_cmd) {
    (void)cmd_line;
    return wWinMain(instance, prev_instance, GetCommandLineW(), show_cmd);
}
